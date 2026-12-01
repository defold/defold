;; Copyright 2020-2026 The Defold Foundation
;; Copyright 2014-2020 King
;; Copyright 2009-2014 Ragnar Svensson, Christian Murray
;; Licensed under the Defold License version 1.0 (the "License"); you may not use
;; this file except in compliance with the License.
;;
;; You may obtain a copy of the License, together with FAQs at
;; https://www.defold.com/license
;;
;; Unless required by applicable law or agreed to in writing, software distributed
;; under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
;; CONDITIONS OF ANY KIND, either express or implied. See the License for the
;; specific language governing permissions and limitations under the License.

(ns editor.outline-view
  (:require [cljfx.api :as fx]
            [cljfx.composite :as fx.composite]
            [cljfx.ext.multiple-selection-model :as fx.ext.multiple-selection-model]
            [cljfx.fx.region :as fx.region]
            [cljfx.fx.tree-item :as fx.tree-item]
            [cljfx.fx.tree-view :as fx.tree-view]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.error-reporting :as error-reporting]
            [editor.handler :as handler]
            [editor.icons :as icons]
            [editor.keymap :as keymap]
            [editor.localization :as localization]
            [editor.menu-items :as menu-items]
            [editor.outline :as outline]
            [editor.resource :as resource]
            [editor.scene-visibility :as scene-visibility]
            [editor.types :as types]
            [editor.ui :as ui]
            [internal.util :as util]
            [util.coll :as coll]
            [util.defonce :as defonce]
            [util.eduction :as e])
  (:import [com.defold.control ExtendedTreeView TreeCell]
           [editor.outline OutlineEntry]
           [java.awt Toolkit]
           [javafx.collections ListChangeListener]
           [javafx.geometry Orientation]
           [javafx.scene Node]
           [javafx.scene.control Label ScrollBar TextField ToggleButton TreeItem TreeView]
           [javafx.scene.image ImageView]
           [javafx.scene.input Clipboard ContextMenuEvent DataFormat DragEvent KeyCode KeyCodeCombination KeyEvent MouseButton MouseEvent TransferMode]
           [javafx.scene.layout AnchorPane HBox Priority]
           [javafx.util Callback]))

(set! *warn-on-reflection* true)

(def ^:private ^:dynamic *paste-into-parent* nil)

;; A "sprite" inside "go" in a collection might look like this.
;;
;;   JavaFX TreeItem
;;     value = OutlineViewRow
;;       entry = OutlineEntry
;;         item = OutlineData
;;           {:node-id 3
;;            :node-outline-key "sprite"
;;            ...}
;;         parent = the OutlineEntry for "go"
;;         item-id-path = [1 2 3]
;;         node-outline-key-path = [1 "go" "sprite"]
;;       hideable = true
;;       hidden = false
;;       ...
;;     children = [...]
(defonce/record OutlineViewRow [^OutlineEntry entry
                                parent-reference
                                child-error
                                child-overridden
                                hideable
                                hidden-parent
                                hidden])

(definline ^:private row-entry
  ^OutlineEntry [^OutlineViewRow row]
  `(.-entry ~(with-meta row {:tag `OutlineViewRow})))

(defn- tree-item-entry
  ^OutlineEntry [^TreeItem tree-item]
  (-> tree-item .getValue row-entry))

(defn- auto-expand [selected-node-id->node-id-paths]
  (->> selected-node-id->node-id-paths
       (e/mapcat val)
       (e/mapcat #(e/take-while coll/not-empty (iterate pop (pop %))))
       (reduce
         (fn [acc node-id-path]
           (assoc! acc node-id-path true))
         (transient {}))
       persistent!))

(defn- selected-paths-by-id [entries]
  (util/group-into {} #{} outline/entry-selection-id outline/entry-item-id-path entries))

(defn decorate-outline [entry-tree hidden-node-outline-key-paths outline-name-paths localization-state default-selected-entries]
  (if-not entry-tree
    {:default-selected-node-id->node-id-paths {}
     :default-node-id-path->expanded {}}
    (letfn [(tree-item-label [outline-tree-item]
              (-> outline-tree-item outline/tree-item-entry outline/entry-item :label))

            (make-row [outline-tree-item parent-reference]
              (let [entry (outline/tree-item-entry outline-tree-item)
                    item (outline/entry-item entry)

                    node-outline-key-path
                    (outline/entry-node-outline-key-path entry)

                    child-parent-reference
                    (or parent-reference (:outline-reference? item))

                    children
                    (mapv #(make-row % child-parent-reference)
                          (localization/sort-if-annotated-by
                            localization-state
                            tree-item-label
                            (:children item)
                            (outline/tree-item-children outline-tree-item)))

                    child-error
                    (coll/any? (fn [{:keys [^OutlineViewRow value]}]
                                 (or (.-child-error value)
                                     (-> value row-entry outline/entry-item :outline-error?)))
                               children)

                    child-overridden
                    (coll/any? (fn [{:keys [^OutlineViewRow value]}]
                                 (or (.-child-overridden value)
                                     (-> value row-entry outline/entry-item :outline-overridden?)))
                               children)

                    hideable
                    (contains? outline-name-paths (subvec node-outline-key-path 1))

                    hidden-parent
                    (scene-visibility/hidden-outline-key-path? hidden-node-outline-key-paths node-outline-key-path)

                    hidden
                    (contains? hidden-node-outline-key-paths node-outline-key-path)]
                {:value (->OutlineViewRow entry
                                          parent-reference
                                          child-error
                                          child-overridden
                                          hideable
                                          hidden-parent
                                          hidden)
                 :children children}))]
      (let [outline
            (make-row
              entry-tree
              (-> entry-tree outline/tree-item-entry outline/entry-item :outline-reference?))

            default-selection (selected-paths-by-id default-selected-entries)

            full-expanded
            (coll/into-> [outline] {}
              (coll/tree-xf :children :children)
              (map #(coll/pair (-> % :value row-entry outline/entry-item-id-path) false)))

            default-expanded
            (coll/merge
              full-expanded
              (-> default-selection
                  auto-expand
                  (assoc (-> outline :value row-entry outline/entry-item-id-path) true)))]
        {:outline outline
         :default-selected-node-id->node-id-paths default-selection
         :default-node-id-path->expanded default-expanded}))))

;; Iff every entry has the same parent, return that parent, else nil
(defn- shared-parent-entry
  ^OutlineEntry [entries]
  (when-let [parent (some-> (first entries) outline/entry-parent)]
    (let [parent-path (outline/entry-item-id-path parent)]
      (when (coll/every? (fn [entry]
                           (let [entry-parent (outline/entry-parent entry)]
                             (= parent-path (some-> entry-parent outline/entry-item-id-path))))
                         entries)
        parent))))

(defn- set-paste-parent! [root-entries]
  (alter-var-root #'*paste-into-parent*
                  (constantly
                    (when-let [parent (shared-parent-entry root-entries)]
                      {:parent-path (outline/entry-item-id-path parent)
                       :selection-paths (coll/into-> root-entries #{}
                                          (map outline/entry-item-id-path))}))))

(defn- update-selection! [app-view swap-state active-resource-node tree-items]
  ;; `tree-items` is a new selection. This means that, due to a JavaFX bug, some
  ;; tree items may be nil!
  (set-paste-parent! nil)
  (let [entries
        (coll/into-> tree-items []
          (filter some?)
          (map tree-item-entry))]
    ;; TODO - handle selection order
    (swap-state update :active-node-id->selected-node-id->node-id-paths
                assoc active-resource-node
                (selected-paths-by-id entries))
    (app-view/select! app-view (coll/into-> entries []
                                 (keep outline/entry-selection-id)
                                 (distinct)))))

(defn- outline->tree-item [{:keys [value children]} node-id-path->expanded swap-state active-resource-node]
  (let [item-id-path (-> value row-entry outline/entry-item-id-path)]
    {:fx/type fx.tree-item/lifecycle
     :value value
     :expanded (node-id-path->expanded item-id-path)
     :on-expanded-changed #(swap-state update :active-node-id->node-id-path->expanded
                                       update active-resource-node
                                       assoc item-id-path %)
     :children (mapv #(outline->tree-item % node-id-path->expanded swap-state active-resource-node) children)}))

(defn- reset-tree-view-state [old {:keys [active-resource-node selection open-resource-nodes active-node-id->selected-node-id->node-id-paths active-node-id->node-id-path->expanded]}]
  (let [selected-paths-by-resource
        (select-keys (:active-node-id->selected-node-id->node-id-paths old) open-resource-nodes)

        remembered-paths
        (get selected-paths-by-resource active-resource-node)

        default-paths
        (get active-node-id->selected-node-id->node-id-paths active-resource-node)

        default-expanded
        (get active-node-id->node-id-path->expanded active-resource-node)

        selected-paths
        (coll/into-> default-paths {}
          (map (fn [[selection-id fallback-paths]]
                 (let [preferred-paths
                       (coll/into-> (get remembered-paths selection-id) #{}
                         (filter #(contains? default-expanded %)))]
                   (coll/pair selection-id (or (coll/not-empty preferred-paths) fallback-paths))))))

        ret
        (assoc old
          :active-node-id->selected-node-id->node-id-paths (assoc selected-paths-by-resource active-resource-node selected-paths)
          :selection selection
          :active-resource-node active-resource-node
          :open-resource-nodes open-resource-nodes)

        ret
        (update ret :active-node-id->node-id-path->expanded
                (fn [old-active-node-id->node-id-path->expanded]
                  (let [old-active-node-id->node-id-path->expanded
                        (select-keys old-active-node-id->node-id-path->expanded open-resource-nodes)

                        auto-expanded (auto-expand selected-paths)]
                    (coll/merge-with
                      (fn [old-node-id-path->expanded new-node-id-path->expanded]
                        (persistent!
                          (reduce-kv
                            (fn [acc new-node-id-path _]
                              (assoc! acc new-node-id-path (boolean (or (old-node-id-path->expanded new-node-id-path)
                                                                        (auto-expanded new-node-id-path)))))
                            (transient old-node-id-path->expanded)
                            new-node-id-path->expanded)))
                      old-active-node-id->node-id-path->expanded
                      active-node-id->node-id-path->expanded))))]
    ret))

(handler/register-menu! ::outline-menu
  [menu-items/open-selected
   menu-items/open-as
   menu-items/separator
   {:label (localization/message "command.edit.copy-resource-path")
    :command :edit.copy-resource-path}
   {:label (localization/message "command.edit.copy-absolute-path")
    :command :edit.copy-absolute-path}
   {:label (localization/message "command.edit.copy-require-path")
    :command :edit.copy-require-path}
   menu-items/separator
   {:label (localization/message "command.file.show-in-assets")
    :icon "icons/32/Icons_S_14_linkarrow.png"
    :command :file.show-in-assets}
   {:label (localization/message "command.file.show-in-desktop")
    :icon "icons/32/Icons_S_14_linkarrow.png"
    :command :file.show-in-desktop}
   {:label (localization/message "command.file.show-references")
    :command :file.show-references}
   {:label (localization/message "command.file.show-dependencies")
    :command :file.show-dependencies}
   menu-items/separator
   menu-items/show-overrides
   menu-items/pull-up-overrides
   menu-items/push-down-overrides
   menu-items/separator
   {:label (localization/message "command.edit.add-embedded-component")
    :icon "icons/32/Icons_M_07_plus.png"
    :command :edit.add-embedded-component
    :expand true}
   {:label (localization/message "command.edit.add-referenced-component")
    :icon "icons/32/Icons_M_07_plus.png"
    :command :edit.add-referenced-component}
   {:label (localization/message "command.edit.add-secondary-embedded-component")
    :icon "icons/32/Icons_M_07_plus.png"
    :command :edit.add-secondary-embedded-component}
   {:label (localization/message "command.edit.add-secondary-referenced-component")
    :icon "icons/32/Icons_M_07_plus.png"
    :command :edit.add-secondary-referenced-component}
   menu-items/separator
   {:label (localization/message "command.edit.cut")
    :command :edit.cut}
   {:label (localization/message "command.edit.copy")
    :command :edit.copy}
   {:label (localization/message "command.edit.paste")
    :command :edit.paste}
   {:label (localization/message "command.edit.delete")
    :icon "icons/32/Icons_M_06_trash.png"
    :command :edit.delete}
   menu-items/separator
   {:label (localization/message "command.edit.rename")
    :command :edit.rename}
   menu-items/separator
   {:label (localization/message "command.edit.reorder-up")
    :command :edit.reorder-up}
   {:label (localization/message "command.edit.reorder-down")
    :command :edit.reorder-down}
   menu-items/separator
   {:label (localization/message "command.scene.visibility.toggle-selection")
    :command :scene.visibility.toggle-selection}
   {:label (localization/message "command.scene.visibility.hide-unselected")
    :command :scene.visibility.hide-unselected}
   {:label (localization/message "command.scene.visibility.show-last-hidden")
    :command :scene.visibility.show-last-hidden}
   {:label (localization/message "command.scene.visibility.show-all")
    :command :scene.visibility.show-all}
   (menu-items/separator-with-id ::context-menu-end)])

(defn- outline-active? [outline-view evaluation-context]
  (some? (g/node-value outline-view :active-outline evaluation-context)))

(handler/defhandler :edit.delete :workbench
  (active? [selection evaluation-context] (handler/selection->node-ids selection evaluation-context))
  (enabled? [selection outline-view evaluation-context]
    (and (outline-active? outline-view evaluation-context)
         (< 0 (count selection))
         (when-let [entries (coll/not-empty (g/node-value outline-view :selected-root-entries evaluation-context))]
           (outline/delete? entries))))
  (run [app-view selection selection-provider outline-view]
    (g/let-ec [basis (:basis evaluation-context)
               old-selected-node-ids (handler/selection->node-ids selection evaluation-context)

               deleted-node-ids
               (coll/into-> old-selected-node-ids []
                 (map #(g/override-root basis %))
                 (distinct))

               new-selected-node-ids
               (-> (handler/succeeding-selection selection-provider evaluation-context)
                   (handler/selection->node-ids evaluation-context))]
      (g/transact
        (concat
          (g/operation-label (localization/message "operation.delete"))
          (map g/delete-node deleted-node-ids)
          (when (seq new-selected-node-ids)
            (app-view/select app-view new-selected-node-ids)))))))

(def data-format-fn (fn []
                      (let [json "application/json"]
                        (or (DataFormat/lookupMimeType json)
                            (DataFormat. (into-array String [json]))))))

(handler/defhandler :edit.copy :workbench
  (active? [selection evaluation-context] (handler/selection->node-ids selection evaluation-context))
  (enabled? [selection outline-view evaluation-context]
    (and (outline-active? outline-view evaluation-context)
         (< 0 (count selection))
         (coll/not-empty (g/node-value outline-view :selected-root-entries evaluation-context))
         (coll/not-any? outline/entry-selection?
                        (g/node-value outline-view :selection evaluation-context))))
  (run [outline-view project]
    (let [root-entries (g/node-value outline-view :selected-root-entries)
          cb (Clipboard/getSystemClipboard)
          data (outline/copy project root-entries)]
      (set-paste-parent! root-entries)
      (.setContent cb {(data-format-fn) data}))))

(defn- paste-target-entry [entries]
  (let [single-parent (shared-parent-entry entries)]
    (or (when (and single-parent
                   (= (:parent-path *paste-into-parent*) (outline/entry-item-id-path single-parent))
                   (= (:selection-paths *paste-into-parent*)
                      (coll/into-> entries #{} (map outline/entry-item-id-path))))
          single-parent)
        (get entries 0))))

(handler/defhandler :edit.paste :workbench
  (active? [selection evaluation-context] (handler/selection->node-ids selection evaluation-context))
  (enabled? [project selection outline-view evaluation-context]
    (and (outline-active? outline-view evaluation-context)
         (let [cb (Clipboard/getSystemClipboard)

               target-entry
               (paste-target-entry (g/node-value outline-view :selected-root-entries evaluation-context))

               data-format (data-format-fn)]
           (and target-entry
                (.hasContent cb data-format)
                (outline/paste? project target-entry (.getContent cb data-format))))))
  (run [project outline-view app-view]
    (let [target-entry
          (paste-target-entry (g/node-value outline-view :selected-root-entries))

          cb (Clipboard/getSystemClipboard)
          data-format (data-format-fn)]
      (outline/paste! project target-entry (.getContent cb data-format) (partial app-view/select app-view))
      (set-paste-parent! (g/node-value outline-view :selected-root-entries)))))

(handler/defhandler :edit.cut :workbench
  (active? [selection evaluation-context] (handler/selection->node-ids selection evaluation-context))
  (enabled? [selection outline-view evaluation-context]
    (and (outline-active? outline-view evaluation-context)
         (let [entries
               (g/node-value outline-view :selected-root-entries evaluation-context)]
           (and (< 0 (count entries))
                (outline/cut? entries)))))
  (run [app-view selection-provider outline-view project]
    (g/let-ec [entries
               (g/node-value outline-view :selected-root-entries evaluation-context)

               cb (Clipboard/getSystemClipboard)
               data-format (data-format-fn)

               next-selection
               (-> (handler/succeeding-selection selection-provider evaluation-context)
                   (handler/selection->node-ids evaluation-context))]
      (.setContent cb
                   {data-format (outline/cut! project entries
                                              (when next-selection
                                                (app-view/select app-view next-selection)))}))))

(defn- drag-detected [project outline-view ^MouseEvent e]
  (let [entries (g/node-value outline-view :selected-root-entries)]
    (when (and (coll/not-empty entries) (outline/drag? entries))
      (let [db
            (.startDragAndDrop ^Node (.getSource e)
                               (into-array TransferMode TransferMode/COPY_OR_MOVE))

            data (outline/copy project entries)]
        (when-let [icon (and (= 1 (count entries))
                             (-> (entries 0) outline/entry-item :icon))]
          (.setDragView db (icons/get-image icon 16) 0 16))
        (.setContent db {(data-format-fn) data})
        (.consume e)))))

(defn- find-tree-cell-ancestor [^Node node]
  (when node
    (if (instance? TreeCell node)
      node
      (recur (.getParent node)))))

(defn- drag-source-entries [outline-view internal-drag]
  (if internal-drag
    (g/node-value outline-view :selected-root-entries)
    []))

(defn- drag-over [project outline-view ^DragEvent e]
  (when-let [^TreeCell cell (find-tree-cell-ancestor (.getTarget e))]
    (let [db (.getDragboard e)]
      (when (and (not (.isEmpty cell))
                 (.hasContent db (data-format-fn)))
        (let [internal-drag (ui/drag-internal? e)]
          (when (outline/drop? project
                               (drag-source-entries outline-view internal-drag)
                               (-> cell .getTreeItem tree-item-entry)
                               (.getContent db (data-format-fn)))
            (let [mode (if internal-drag TransferMode/MOVE TransferMode/COPY)]
              (.acceptTransferModes e (into-array TransferMode [mode])))
            (.consume e)))))))

(defn- drag-dropped [project app-view outline-view ^DragEvent e]
  (when-let [^TreeCell cell (find-tree-cell-ancestor (.getTarget e))]
    (when-not (.isEmpty cell)
      (let [db (.getDragboard e)]
        (when (outline/drop! project
                             (drag-source-entries outline-view (ui/drag-internal? e))
                             (-> cell .getTreeItem tree-item-entry)
                             (.getContent db (data-format-fn))
                             (partial app-view/select app-view))
          (.setDropCompleted e true)
          (.consume e))))))

(defn- drag-entered [project outline-view ^DragEvent e]
  (let [^TreeCell cell (find-tree-cell-ancestor (.getTarget e))
        db (.getDragboard e)]
    (when (and cell
               (not (.isEmpty cell))
               (.hasContent db (data-format-fn)))
      (when (outline/drop? project
                           (drag-source-entries outline-view (ui/drag-internal? e))
                           (-> cell .getTreeItem tree-item-entry)
                           (.getContent db (data-format-fn)))
        (ui/add-style! cell "drop-target"))

      (let [future
            (ui/->future
              0.5
              (fn expand-drop-target! []
                (-> cell (.getTreeItem) (.setExpanded true))
                (ui/user-data! cell :future-expand nil)))]
        (ui/user-data! cell :future-expand future)))))

(defn- drag-exited [^DragEvent e]
  (when-let [cell (find-tree-cell-ancestor (.getTarget e))]
    (ui/remove-style! cell "drop-target")
    (when-let [future (ui/user-data cell :future-expand)]
      (ui/cancel future)
      (ui/user-data! cell :future-expand nil))))

(defn- toggle-visibility! [node-outline-key-path ^MouseEvent event]
  (ui/run-command (.getSource event) :private/hide-toggle {:node-outline-key-path node-outline-key-path}))

(defn add-scroll-listeners!
  [visibility-button ^TreeView tree-view]
  (when-let [^ScrollBar scrollbar (coll/first-where #(= (.getOrientation ^ScrollBar %) Orientation/HORIZONTAL)
                                                    (.lookupAll tree-view ".scroll-bar"))]
    (ui/observe (.valueProperty scrollbar) (fn [_ _ new-v] (AnchorPane/setRightAnchor visibility-button (- (.getMax scrollbar) new-v))))
    (ui/observe (.maxProperty scrollbar) (fn [_ _ new-v] (AnchorPane/setRightAnchor visibility-button (- new-v (.getValue scrollbar)))))
    (ui/observe (.visibleProperty scrollbar) (fn [_ _ visible?] (if visible?
                                                                  (AnchorPane/setRightAnchor visibility-button (.getMax scrollbar))
                                                                  (AnchorPane/setRightAnchor visibility-button 0.0))))))

(defn- set-editing-id!
  [^TreeView tree-view node-id]
  (let [editing-id (ui/user-data tree-view ::editing-id)]
    (when (not= editing-id node-id)
      (doto tree-view
        (ui/user-data! ::editing-id node-id)
        (.refresh)
        (.requestFocus)))))

(defn- activate-editing!
  [^Label label ^TextField text-field]
  (when-let [node-id (ui/user-data text-field ::node-id)]
    (when-let [id (g/maybe-node-value node-id :id)]
      (.setVisible label false)
      (doto text-field
        (.setText id)
        (.setVisible true)
        (.requestFocus)
        (.selectAll)))))

(defn- deactivate-editing!
  [^Label label ^TextField text-field]
  (.setVisible text-field false)
  (.setVisible label true))

(defn- commit-edit!
  [^TreeView tree-view ^TextField text-field]
  (let [new-text (.getText text-field)
        node-id (ui/user-data text-field ::node-id)]
    (when (coll/not-empty new-text)
      (g/set-property! node-id :id new-text))
    (set-editing-id! tree-view nil)))

(defn- get-selected-node-id
  [^TreeView tree-view]
  (let [selection-model (.getSelectionModel tree-view)
        selected-items (.getSelectedItems selection-model)]
    (when-let [^TreeItem selected-item (first selected-items)]
      (-> selected-item tree-item-entry outline/entry-item :node-id))))

(defn- cancel-rename!
  [^TreeView tree-view]
  (when (ui/user-data tree-view ::editing-id)
    (set-editing-id! tree-view nil)))

(defn- click-handler!
  [^TreeView tree-view ^Label text-label ^MouseEvent event]
  (let [current-click-time (System/currentTimeMillis)
        last-click-time (or (ui/user-data text-label ::last-click-time) 0)
        time-diff (- current-click-time last-click-time)

        db-click-threshold
        (or (-> (Toolkit/getDefaultToolkit)
                (.getDesktopProperty "awt.multiClickInterval"))
            500)]
    (when (= MouseButton/PRIMARY (.getButton event))
      (ui/user-data! text-label ::last-click-time current-click-time)
      (cond
        (< time-diff db-click-threshold)
        (do
          (cancel-rename! tree-view)
          (ui/run-command (.getSource event) :file.open-selected {} false (fn [] (.consume event))))

        :else nil))))

(defn- editable-id?
  [node-id]
  (let [node (g/node-by-id node-id)]
    (and (g/maybe-node-value node-id :id)
         (g/with-auto-evaluation-context evaluation-context
           (and (not (g/node-property-dynamic node :id :read-only? false evaluation-context))
                (g/node-property-dynamic node :id :visible true evaluation-context))))))

(handler/defhandler :edit.rename :outline
  (active? [selection tree-view]
    (and (= 1 (count selection))
         (when-let [node-id (get-selected-node-id tree-view)]
           (editable-id? node-id))))
  (enabled? [outline-view evaluation-context]
    (outline-active? outline-view evaluation-context))
  (run [tree-view]
    (set-editing-id! tree-view (get-selected-node-id tree-view))))

(def eye-open-path (ui/load-svg-path "scene/images/eye_open.svg"))
(def eye-closed-path (ui/load-svg-path "scene/images/eye_closed.svg"))

(defn make-tree-cell
  [^TreeView tree-view drag-entered-handler drag-exited-handler localization]
  (let [eye-icon-open (icons/make-svg-icon-graphic eye-open-path)
        eye-icon-closed (icons/make-svg-icon-graphic eye-closed-path)
        image-view-icon (ImageView.)

        visibility-button
        (doto (ToggleButton.)
          (ui/add-style! "visibility-toggle")
          (AnchorPane/setRightAnchor 0.0))

        text-label (Label.)
        text-field (TextField.)
        update-fn (fn [_] (commit-edit! tree-view text-field))

        text-field
        (doto text-field
          (.setVisible false)
          (AnchorPane/setLeftAnchor 0.0)
          (AnchorPane/setRightAnchor 0.0)
          (ui/on-action! update-fn)
          (ui/on-cancel! identity)
          (ui/auto-commit! update-fn)
          (ui/on-focus! (fn [got-focus] (when-not got-focus
                                          (set-editing-id! tree-view nil)))))

        _ (.addEventFilter text-label MouseEvent/MOUSE_PRESSED (ui/event-handler e (click-handler! tree-view text-label e)))

        label-pane
        (doto (AnchorPane. (ui/node-array [text-label text-field]))
          (ui/add-style! "anchor-pane")
          (HBox/setHgrow Priority/ALWAYS))

        h-box
        (doto (HBox. 5 (ui/node-array [image-view-icon label-pane]))
          (ui/add-style! "h-box")
          (AnchorPane/setRightAnchor 0.0)
          (AnchorPane/setLeftAnchor 0.0))

        pane
        (doto (AnchorPane. (ui/node-array [h-box visibility-button]))
          (ui/add-style! "anchor-pane"))

        _ (add-scroll-listeners! visibility-button tree-view)

        cell
        (proxy [TreeCell] []
          (updateItem [row empty]
            (let [this ^TreeCell this]
              (proxy-super updateItem row empty)
              (ui/update-tree-cell-style! this)
              (if empty
                (do
                  (proxy-super setText nil)
                  (proxy-super setGraphic nil)
                  (proxy-super setContextMenu nil)
                  (proxy-super setStyle nil))
                (let [^OutlineViewRow row row
                      entry (row-entry row)

                      node-outline-key-path
                      (outline/entry-node-outline-key-path entry)

                      {:keys [node-id label icon link color outline-error?
                              outline-overridden? outline-reference? outline-show-link?]}
                      (outline/entry-item entry)

                      icon
                      (if outline-error? "icons/32/Icons_E_02_error.png" icon)

                      show-link
                      (and (some? link)
                           (or outline-reference? outline-show-link?))

                      message
                      (if-not show-link
                        label
                        (localization/join " - " [label (resource/resource->proj-path link)]))

                      hidden (.-hidden row)

                      visibility-icon
                      (if hidden eye-icon-closed eye-icon-open)

                      editing (= node-id (ui/user-data tree-view ::editing-id))]
                  (.setImage image-view-icon (icons/get-image icon))
                  (localization/localize! text-label localization message)
                  (ui/user-data! text-field ::node-id node-id)
                  (ui/user-data! text-label ::node-id node-id)
                  (doto visibility-button
                    (.setGraphic visibility-icon)
                    (ui/on-click! (partial toggle-visibility! node-outline-key-path)))
                  (proxy-super setGraphic pane)
                  (.setStyle text-label
                             (when-let [[r g b a] color]
                               (format "-fx-text-fill: rgba(%d, %d, %d %d);" (int (* 255 r)) (int (* 255 g)) (int (* 255 b)) (int (* 255 a)))))
                  (if (.-parent-reference row)
                    (ui/add-style! this "parent-reference")
                    (ui/remove-style! this "parent-reference"))
                  (if outline-reference?
                    (ui/add-style! this "reference")
                    (ui/remove-style! this "reference"))
                  (if outline-error?
                    (ui/add-style! this "error")
                    (ui/remove-style! this "error"))
                  (if outline-overridden?
                    (ui/add-style! this "overridden")
                    (ui/remove-style! this "overridden"))
                  (if (.-child-error row)
                    (ui/add-style! this "child-error")
                    (ui/remove-style! this "child-error"))
                  (if (.-child-overridden row)
                    (ui/add-style! this "child-overridden")
                    (ui/remove-style! this "child-overridden"))
                  (if (.-hideable row)
                    (ui/add-style! this "hideable")
                    (ui/remove-style! this "hideable"))
                  (if (.-hidden-parent row)
                    (ui/add-style! this "hidden-parent")
                    (ui/remove-style! this "hidden-parent"))
                  (if hidden
                    (ui/add-style! this "scene-visibility-hidden")
                    (ui/remove-style! this "scene-visibility-hidden"))
                  (if editing
                    (activate-editing! text-label text-field)
                    (deactivate-editing! text-label text-field)))))))]
    (doto cell
      (.setOnDragEntered drag-entered-handler)
      (.setOnDragExited drag-exited-handler))))

(defonce/record SelectionProvider [outline-view tree-view]
  handler/SelectionProvider
  (selection [_this evaluation-context]
    (g/node-value outline-view :selected-entries evaluation-context))
  (succeeding-selection [_this _evaluation-context]
    (mapv row-entry
          (ui/succeeding-selection tree-view
                                   (ui/selection-root-items tree-view (comp outline/entry-selection-id row-entry)))))
  (alt-selection [this evaluation-context]
    (let [entries (handler/selection this evaluation-context)]
      (if-not (coll/any? (comp :alt-outline outline/entry-item) entries)
        []
        ;; Alternate command targets have no ancestry in the active outline.
        (mapv (fn [entry]
                (let [item (outline/entry-item entry)]
                  (outline/make-outline-entry nil (or (:alt-outline item) item))))
              entries)))))

(defn key-pressed-handler!
  [app-view ^TreeView tree-view ^KeyEvent event]
  (let [keymap (g/node-value app-view :keymap)
        rename-shortcuts (keymap/shortcuts keymap :edit.rename)
        editing-id (ui/user-data tree-view ::editing-id)]
    (condp = (.getCode event)
      KeyCode/ENTER
      ;; We want to commit the rename on Enter, while editing.
      (when-not editing-id
        (.consume event)
        (ui/run-command (.getSource event) :file.open-selected))

      ;; The key-down `F2` event is consumed by javafx, even though the
      ;; built-in editing that uses it is set to false, so
      ;; `:edit.rename :outline` handler will not work for `F2`. Since the
      ;; shortcut is customizable, we need to check if it exists.
      KeyCode/F2
      (when (coll/any? #(= "F2" (.toString ^KeyCodeCombination %)) rename-shortcuts)
        (.consume event)
        (ui/run-command (.getSource event) :edit.rename))

      nil)))

(def ^:private prop-outline-selection-paths
  (fx/make-binding-prop
    (fn bind-outline-selection-paths [^TreeView tree-view outline-view]
      (let [selected-items (.getSelectedItems (.getSelectionModel tree-view))

            ;; Command targets follow selection changes made during rendering.
            ^ListChangeListener listener
            (fn record-selection-paths [_change]
              (g/transact
                {:undoable false}
                (g/set-property outline-view :tree-selection-paths
                  (coll/into-> (ui/selection tree-view) #{}
                    (map #(-> % row-entry outline/entry-item-id-path))))))]
        (.addListener selected-items listener)
        #(.removeListener selected-items listener)))
    fx.lifecycle/scalar))

(def ^:private prop-outline-command-context
  (fx/make-prop
    (fx.mutator/setter
      (fn set-outline-command-context [^TreeView tree-view outline-view]
        (ui/context! tree-view :outline
                     {:outline-view outline-view :tree-view tree-view}
                     (->SelectionProvider outline-view tree-view)
                     {}
                     {Long (comp :node-id outline/entry-item)
                      resource/Resource (comp :link outline/entry-item)})))
    fx.lifecycle/scalar))

(def ^:private prop-outline-cell-factory
  (fx/make-prop
    (fx.mutator/setter
      (fn set-outline-cell-factory [^TreeView tree-view [project outline-view localization]]
        (let [drag-entered-handler
              (ui/event-handler event (drag-entered project outline-view event))

              drag-exited-handler (ui/event-handler event (drag-exited event))]
          (.setCellFactory
            tree-view
            (reify Callback
              (call [_ tree-view]
                (make-tree-cell tree-view drag-entered-handler drag-exited-handler localization)))))))
    fx.lifecycle/scalar))

(def ^:private prop-on-selected-items-changed
  (fx.ext.multiple-selection-model/on-selected-items-changed-prop TreeView/.getSelectionModel))

(def ^:private prop-filter-key-pressed
  (fx/make-prop
    (fx.mutator/adder-remover
      #(.addEventFilter ^TreeView %1 KeyEvent/KEY_PRESSED %2)
      #(.removeEventFilter ^TreeView %1 KeyEvent/KEY_PRESSED %2))
    fx.lifecycle/event-handler))

(def ^:private prop-filter-mouse-pressed
  (fx/make-prop
    (fx.mutator/adder-remover
      #(.addEventFilter ^TreeView %1 MouseEvent/MOUSE_PRESSED %2)
      #(.removeEventFilter ^TreeView %1 MouseEvent/MOUSE_PRESSED %2))
    fx.lifecycle/event-handler))

(def ^:private prop-filter-drag-over
  (fx/make-prop
    (fx.mutator/adder-remover
      #(.addEventFilter ^TreeView %1 DragEvent/DRAG_OVER %2)
      #(.removeEventFilter ^TreeView %1 DragEvent/DRAG_OVER %2))
    fx.lifecycle/event-handler))

(def ^:private prop-selected-item-id-paths
  (fx/make-prop
    (fx.mutator/setter
      (fn set-selected-item-id-paths [^TreeView tree-view [new-selected-item-id-paths _root]]
        (let [selection-model (.getSelectionModel tree-view)

              old-selected-item-id-paths
              (coll/into-> (.getSelectedItems selection-model) #{}
                (filter some?)
                (map #(-> % tree-item-entry outline/entry-item-id-path)))]
          (when-not (= old-selected-item-id-paths new-selected-item-id-paths)
            (let [new-selected-indices
                  (coll/into-> (range (.getExpandedItemCount tree-view)) []
                    (filter (fn [index]
                              (let [item-id-path
                                    (-> tree-view
                                        (.getTreeItem index)
                                        tree-item-entry
                                        outline/entry-item-id-path)]
                                (contains? new-selected-item-id-paths item-id-path)))))]
              (.clearSelection selection-model)
              (when-not (coll/empty? new-selected-indices)
                (let [first-index (new-selected-indices 0)]
                  (.selectIndices selection-model
                                  (peek new-selected-indices)
                                  (into-array Integer/TYPE (pop new-selected-indices)))
                  ;; A retained tree can have a skin while it is offscreen.
                  (if (and (.getScene tree-view) (.getSkin tree-view))
                    (ui/scroll-tree-view-to-encompass-selection! tree-view)
                    ;; scrollTo waits for the skin. An index past the last row
                    ;; puts the scrollbar at the bottom before the first layout.
                    (let [item-count (.getExpandedItemCount tree-view)]
                      (.scrollTo tree-view (if (= first-index (dec item-count)) item-count first-index))))
                  (ui/run-later (.focus (.getFocusModel tree-view) first-index)))))))))
    fx.lifecycle/scalar))

(def ^:private extended-tree-view
  (fx.composite/describe
    ExtendedTreeView
    :ctor []
    :props fx.tree-view/props
    ;; Apply selection after the root and selection mode.
    :prop-order {prop-selected-item-id-paths 1}))

(defn- outline-tree-control
  [{:keys [project outline-view app-view localization active-resource-node state swap-state decorated-outline]}]
  (let [{:keys [active-node-id->selected-node-id->node-id-paths active-node-id->node-id-path->expanded]}
        state

        selected-item-id-paths
        (coll/into-> (get active-node-id->selected-node-id->node-id-paths active-resource-node) #{}
          (mapcat val))

        root
        (when-let [outline (:outline decorated-outline)]
          {:fx/type fx/ext-recreate-on-key-changed
           :key active-resource-node
           :desc (outline->tree-item outline
                                     (get active-node-id->node-id-path->expanded active-resource-node)
                                     swap-state
                                     active-resource-node)})]
    {:fx/type extended-tree-view
     :id "outline"
     :pref-width 269
     :pref-height 326
     :root root
     :selection-mode :multiple
     ;; Reapply selection when the root changes, including after reordering.
     prop-selected-item-id-paths (coll/pair selected-item-id-paths root)
     prop-on-selected-items-changed #(update-selection! app-view swap-state active-resource-node %)
     prop-outline-selection-paths outline-view
     prop-outline-command-context outline-view
     prop-outline-cell-factory [project outline-view localization]
     prop-filter-key-pressed (fn filter-key-pressed [^KeyEvent event]
                               (ui/custom-tree-view-key-pressed! event)
                               (key-pressed-handler! app-view (.getSource event) event))
     prop-filter-mouse-pressed ui/custom-tree-view-mouse-pressed!
     prop-filter-drag-over (fn filter-drag-over [^DragEvent event]
                             (ui/handle-tree-view-scroll-on-drag! (.getSource event) event))
     :on-drag-detected (fn on-drag-detected [^MouseEvent event]
                         (drag-detected project outline-view event)
                         (cancel-rename! (.getSource event)))
     :on-drag-over #(drag-over project outline-view %)
     :on-drag-dropped #(error-reporting/catch-all! (drag-dropped project app-view outline-view %))
     :on-context-menu-requested (fn on-context-menu-requested [^ContextMenuEvent event]
                                  (ui/show-context-menu! ::outline-menu event)
                                  (cancel-rename! (.getSource event)))}))

(ui/defc outline-tree-view
  {:compose [{:fx/type fx/ext-watcher
              :ref (:localization props)
              :key :localization-state}
             {:fx/type ui/ext-memo
              :fn decorate-outline
              :args [(:entry-tree props)
                     (:hidden-node-outline-key-paths props)
                     (:outline-name-paths props)
                     (:localization-state props)
                     (:default-selected-entries props)]
              :key :decorated-outline}
             {:fx/type fx/ext-state
              :reset reset-tree-view-state
              :initial-state
              (let [{:keys [active-resource-node selection open-resource-nodes decorated-outline]}
                    props

                    {:keys [default-selected-node-id->node-id-paths default-node-id-path->expanded]}
                    decorated-outline]
                {:active-node-id->selected-node-id->node-id-paths
                 {active-resource-node default-selected-node-id->node-id-paths}

                 :active-node-id->node-id-path->expanded
                 {active-resource-node default-node-id-path->expanded}

                 :active-resource-node active-resource-node
                 :selection (set selection)
                 :open-resource-nodes (set open-resource-nodes)})}
             {:fx/type fx/ext-let-refs
              :refs {:outline-tree (assoc props :fx/type outline-tree-control)}}]}
  [{:keys [active-resource-node entry-tree]}]
  (cond
    entry-tree
    {:fx/type fx/ext-get-ref :ref :outline-tree}

    ;; Keep the empty Outline visible to hold the right pane open and avoid
    ;; changing the editor layout when the last resource closes.
    (nil? active-resource-node)
    {:fx/type fx.region/lifecycle}))

(def ^:private outline-message (localization/message "pane.outline"))

(g/defnk produce-pane-content-desc
  [_node-id project selection selection-candidates entry-tree hidden-node-outline-key-paths outline-name-paths
   localization app-view active-resource-node open-resource-nodes
   :as props]
  (let [default-selected-entries
        (outline/selection-entries selection-candidates selection #{})]
    (-> props
        (dissoc :_node-id :selection-candidates)
        (assoc :fx/type outline-tree-view
               :outline-view _node-id
               :default-selected-entries default-selected-entries))))

(defn pane-definition [outline-view]
  {:id :outline
   :title outline-message
   :location :right-top
   :content (fn describe-outline [{:keys [evaluation-context]}]
              (g/maybe-node-value outline-view :pane-content-desc evaluation-context))})

(g/defnode OutlineView
  (property project g/NodeID)
  (property localization g/Any)
  (property tree-selection-paths g/Any (default #{}))

  (input app-view g/NodeID)
  (input active-outline g/Any :substitute nil)
  (input active-resource-node g/NodeID :substitute nil)
  (input open-resource-nodes g/Any :substitute [])
  (input selection g/Any :substitute [])
  (input hidden-node-outline-key-paths types/NodeOutlineKeyPaths)
  (input outline-name-paths scene-visibility/OutlineNamePaths)

  (output entry-tree g/Any :cached
          (g/fnk [active-outline]
            (when active-outline
              (outline/make-entry-tree active-outline))))

  (output selection-candidates g/Any :cached
          (g/fnk [entry-tree selection]
            (outline/selection-candidates entry-tree selection)))

  (output selected-entries g/Any :cached
          (g/fnk [selection-candidates selection tree-selection-paths]
            (outline/selection-entries selection-candidates selection tree-selection-paths)))

  (output selected-root-entries g/Any :cached
          (g/fnk [selected-entries]
            (outline/selection-roots selected-entries)))

  (output pane-content-desc g/Any :cached produce-pane-content-desc))

(defn make-outline-view [project app-view localization]
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (g/make-nodes [outline-view [OutlineView :project project :localization localization]]
          (g/connect app-view :_node-id outline-view :app-view))))))
