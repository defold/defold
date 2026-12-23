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
            [cljfx.fx.region :as fx.region]
            [cljfx.fx.svg-path :as fx.svg-path]
            [cljfx.fx.text-field :as fx.text-field]
            [cljfx.fx.toggle-button :as fx.toggle-button]
            [cljfx.fx.tree-item :as fx.tree-item]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.editor-extensions.graph :as ext-graph]
            [editor.error-reporting :as error-reporting]
            [editor.fxui :as fxui]
            [editor.fxui.tree-view :as fxui.tree-view]
            [editor.handler :as handler]
            [editor.icons :as icons]
            [editor.keymap :as keymap]
            [editor.localization :as localization]
            [editor.menu-items :as menu-items]
            [editor.outline :as outline]
            [editor.properties :as properties]
            [editor.resource :as resource]
            [editor.scene-visibility :as scene-visibility]
            [editor.types :as types]
            [editor.ui :as ui]
            [internal.util :as util]
            [util.coll :as coll]
            [util.defonce :as defonce]
            [util.eduction :as e]
            [util.fn :as fn])
  (:import [editor.outline OutlineEntry]
           [javafx.collections ListChangeListener]
           [javafx.event Event]
           [javafx.scene Node]
           [javafx.scene.control TreeCell TreeItem TreeView]
           [javafx.scene.input Clipboard ContextMenuEvent DataFormat DragEvent KeyCode KeyCodeCombination KeyEvent MouseButton MouseEvent TransferMode]))

(set! *warn-on-reflection* true)

(def ^:private ^:dynamic *paste-into-parent* nil)

;; A "sprite" inside "go" in a collection might look like this.
;;
;;   JavaFX TreeItem
;;     value = OutlineViewRow
;;       item = OutlineData
;;         {:node-id 3
;;          :node-outline-key "sprite"
;;          ...}
;;       item-id-path = [1 2 3]
;;       node-outline-key-path = [1 "go" "sprite"]
;;       hideable = true
;;       hidden = false
;;       ...
;;     children = [...]
(defonce/record OutlineViewRow [item
                                item-id-path
                                node-outline-key-path
                                parent-reference
                                child-error
                                child-overridden
                                hideable
                                hidden-parent
                                hidden])

;; Keep the parent chain out of row equality. The parent item holds all
;; siblings, which would otherwise be compared again for every row.
(defn tree-item-entry
  "Reconstruct an OutlineEntry from a displayed row and its current ancestors."
  ^OutlineEntry [^TreeItem tree-item]
  (let [^OutlineViewRow row (.getValue tree-item)]
    (outline/->OutlineEntry
      (.-item row)
      (some-> tree-item .getParent tree-item-entry)
      (.-item-id-path row)
      (.-node-outline-key-path row))))

(defn- outline-label [{:keys [label link outline-reference? outline-show-link?]}]
  (if (and link (or outline-reference? outline-show-link?))
    (localization/join " - " [label (resource/proj-path link)])
    label))

(defn- search-item-text [row _evaluation-context]
  (outline-label (:item row)))

(defn- search-property-name [key]
  (string/replace (name key) \- \_))

(defn- search-property-fields [localization-state [key property]]
  (when (keyword? key)
    (let [value (first (properties/values property))
          edit-type-id (properties/property-edit-type-id property)
          field (search-property-name key)]
      (cond
        (= :choicebox edit-type-id)
        (let [option
              (coll/first-where #(= value (first %)) (get-in property [:edit-type :options]))]
          [[field {:value (if option (localization-state (second option)) (str value))
                   :label (properties/label property)}]])

        (or (string? value) (boolean? value) (number? value))
        [[field {:value value :label (properties/label property)}]]

        (and (sequential? value)
             (contains? #{types/Vec2 types/Vec3 types/Vec4} edit-type-id))
        (let [label (properties/label property)
              component-labels (get-in property [:edit-type :labels])]
          (mapv
            (fn [index axis component]
              (let [component-label (get component-labels index)

                    component-label
                    (if (string/blank? component-label) axis component-label)]
                [(str field "." (string/lower-case axis))
                 {:value component :label (localization/join " " [label component-label])}]))
            (range 4)
            ["X" "Y" "Z" "W"]
            value))))))

(def ^:private type-label (localization/message "outline.search.type"))
(def ^:private has-label (localization/message "outline.search.has"))

(defn- script-type-name [project node-id property evaluation-context]
  (when-let [getter (ext-graph/ext-value-getter node-id property project evaluation-context)]
    (let [value (getter)]
      (when (or (string? value) (keyword? value))
        (name value)))))

(defn- type-field [type-name label display-value]
  {:label label
   :value (if (and (string? display-value) (not= type-name display-value))
            #{type-name display-value}
            type-name)})

(defn- search-item-fields [project localization-state row evaluation-context]
  (let [{:keys [node-id properties]} (:item row)

        node-properties
        (or properties (g/maybe-node-value node-id :_properties evaluation-context))

        visible-properties
        (some-> node-properties vector properties/coalesce :properties)

        fields
        (coll/into-> visible-properties {}
          ;; Coalesced :errors includes diagnostics on otherwise usable values.
          (remove (fn [[key _]] (g/error? (get-in node-properties [:properties key :value]))))
          (mapcat (partial search-property-fields localization-state)))

        script-type (script-type-name project node-id "type" evaluation-context)
        {display-type :value display-label :label} (get fields "type")

        ;; On embedded collision objects, "type" names the component and
        ;; "collision_type" names the physics setting shown as Type.
        collision-type
        (when display-type
          (script-type-name project node-id "collision_type" evaluation-context))

        type-display-value
        (when (or (nil? collision-type) (= collision-type script-type))
          display-type)

        property-names
        (cond-> (coll/into-> (coll/keys visible-properties) #{}
                  (filter keyword?)
                  (map search-property-name))
          script-type (conj "type")
          collision-type (conj "collision_type"))]
    (cond-> fields
      script-type (assoc "type" (type-field script-type type-label type-display-value))
      collision-type (assoc "collision_type" (type-field collision-type display-label display-type))
      (coll/not-empty property-names) (assoc "has" {:value property-names :label has-label}))))

(defn- auto-expand [selected-node-id->node-id-paths]
  (->> selected-node-id->node-id-paths
       (e/mapcat val)
       (e/mapcat #(e/take-while coll/not-empty (iterate pop (pop %))))
       (reduce
         (fn [acc node-id-path]
           (assoc! acc node-id-path true))
         (transient {}))
       persistent!))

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
                                     (-> value .-item :outline-error?)))
                               children)

                    child-overridden
                    (coll/any? (fn [{:keys [^OutlineViewRow value]}]
                                 (or (.-child-overridden value)
                                     (-> value .-item :outline-overridden?)))
                               children)

                    hideable
                    (contains? outline-name-paths (subvec node-outline-key-path 1))

                    hidden-parent
                    (scene-visibility/hidden-outline-key-path? hidden-node-outline-key-paths node-outline-key-path)

                    hidden
                    (contains? hidden-node-outline-key-paths node-outline-key-path)]
                {:value (->OutlineViewRow item
                                          (outline/entry-item-id-path entry)
                                          node-outline-key-path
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

            default-selection
            (util/group-into {} #{} outline/entry-selection-id outline/entry-item-id-path default-selected-entries)

            full-expanded
            (coll/into-> [outline] {}
              (coll/tree-xf :children :children)
              (map #(coll/pair (-> % :value :item-id-path) false)))

            default-expanded
            (coll/merge
              full-expanded
              (-> default-selection
                  auto-expand
                  (assoc (-> outline :value :item-id-path) true)))]
        {:outline outline
         :default-selected-node-id->node-id-paths default-selection
         :default-node-id-path->expanded default-expanded}))))

;; Iff every entry has the same parent, return that parent, else nil
(defn- shared-parent-entry
  ^OutlineEntry [entries]
  (when-let [parent (some-> (first entries) outline/entry-parent)]
    (let [parent-path (outline/entry-item-id-path parent)]
      (when (coll/every?
              (fn [entry]
                (let [entry-parent (outline/entry-parent entry)]
                  (= parent-path (some-> entry-parent outline/entry-item-id-path))))
              entries)
        parent))))

(defn- set-paste-parent! [root-entries]
  (alter-var-root
    #'*paste-into-parent*
    (constantly
      (when-let [parent (shared-parent-entry root-entries)]
        {:parent-path (outline/entry-item-id-path parent)
         :selection-paths (coll/into-> root-entries #{}
                            (map outline/entry-item-id-path))}))))

(defn- update-selection! [app-view swap-state active-resource-node tree-items]
  ;; `tree-items` is a new selection. This means that, due to a JavaFX bug, some
  ;; tree items may be nil!
  (set-paste-parent! nil)
  (let [paths
        (coll/into-> tree-items []
          (filter some?)
          (map #(-> ^TreeItem % .getValue :item-id-path)))]
    ;; TODO - handle selection order
    (swap-state update :active-node-id->selected-node-id->node-id-paths
                assoc active-resource-node
                (util/group-into {} #{} peek identity paths))
    (app-view/select! app-view (coll/into-> paths []
                                 (keep peek)
                                 (distinct)))))

(defn- outline->tree-item [{:keys [value children]} node-id-path->expanded swap-state active-resource-node]
  (let [item-id-path (:item-id-path value)]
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
          ;; A Text tab has no expansion map. Preserve the selected occurrences
          ;; for the same resource's Scene tab.
          :active-node-id->selected-node-id->node-id-paths
          (cond-> selected-paths-by-resource
            default-expanded (assoc active-resource-node selected-paths))

          :selection selection
          :editing-node-id (when (= active-resource-node (:active-resource-node old)) (:editing-node-id old))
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

(ui/defc ^:private rename-editor
  {:compose [{:fx/type fx/ext-recreate-on-key-changed :key (:node-id props)}
             {:fx/type fx/ext-state
              :initial-state (g/node-value (:node-id props) :id)
              :key :draft
              :swap-key :swap-draft}
             {:fx/type fxui/ext-focused-by-default}]}
  [{:keys [node-id swap-state draft swap-draft]}]
  (let [close!
        (fn close-rename! []
          ;; Enter and Escape also trigger blur when the tree regains focus.
          (swap-draft fn/constantly-nil)
          (swap-state update :editing-node-id
                      (fn clear-editing-node [editing-node-id]
                        (when-not (= node-id editing-node-id) editing-node-id))))

        commit!
        (fn commit-rename! []
          (when-let [text (swap-draft)]
            (when (and (coll/not-empty text) (not= text (g/node-value node-id :id)))
              (g/set-property! node-id :id text))
            (close!)))]
    {:fx/type fx.text-field/lifecycle
     :id "outline-rename"
     :text draft
     :min-width 100
     :pref-width 180
     :on-text-changed (fn edit-name [text] (swap-draft (constantly text)))
     :on-focused-changed (fn commit-on-blur [focused] (when-not focused (commit!)))
     ;; We want to commit the rename on Enter, while editing.
     :on-action (fn commit-on-enter [^Event event]
                  (commit!)
                  (.requestFocus (ui/closest-node-of-type TreeView (.getSource event))))
     :on-key-pressed (fn cancel-on-escape [^KeyEvent event]
                       (when (= KeyCode/ESCAPE (.getCode event))
                         (close!)
                         (.requestFocus (ui/closest-node-of-type TreeView (.getSource event)))
                         (.consume event)))}))

(defn- get-selected-node-id
  [^TreeView tree-view]
  (let [selection-model (.getSelectionModel tree-view)
        selected-items (.getSelectedItems selection-model)]
    (when-let [^TreeItem selected-item (first selected-items)]
      (-> selected-item .getValue :item :node-id))))

(handler/defhandler :edit.find :outline
  (run [find!] (find!)))

(defn- click-handler! [swap-state ^MouseEvent event]
  (when (and (= MouseButton/PRIMARY (.getButton event))
             (= 2 (.getClickCount event))
             (ui/closest-node-with-style "tree-view-title" (.getTarget event)))
    (swap-state assoc :editing-node-id nil)
    (ui/run-command (.getSource event) :file.open-selected {} false (fn [] (.consume event)))))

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
  (run [tree-view swap-outline-state]
    (swap-outline-state assoc :editing-node-id (get-selected-node-id tree-view))))

(def ^:private eye-open-path (ui/load-svg-path-content "scene/images/eye_open.svg"))
(def ^:private eye-closed-path (ui/load-svg-path-content "scene/images/eye_closed.svg"))

(defn- describe-tree-cell [on-mouse-pressed on-drag-entered editing-node-id swap-state ^OutlineViewRow row]
  (let [{:keys [node-id icon color outline-error? outline-overridden? outline-reference?] :as item}
        (.-item row)

        hidden (.-hidden row)]
    (cond->
      {:text (outline-label item)
       :graphic-text-gap 5
       :style-class (cond-> ["cell" "indexed-cell" "tree-cell"]
                      (.-parent-reference row) (conj "parent-reference")
                      outline-reference? (conj "reference")
                      outline-error? (conj "error")
                      outline-overridden? (conj "overridden")
                      (.-child-error row) (conj "child-error")
                      (.-child-overridden row) (conj "child-overridden")
                      (.-hideable row) (conj "hideable")
                      (.-hidden-parent row) (conj "hidden-parent")
                      hidden (conj "scene-visibility-hidden"))
       :style (if-let [[r g b a] color]
                (format "-fx-text-fill: rgba(%d, %d, %d, %f);"
                        (int (* 255 r)) (int (* 255 g)) (int (* 255 b)) (double a))
                "")
       fxui/prop-filter-mouse-pressed on-mouse-pressed
       :on-drag-entered on-drag-entered
       :on-drag-exited drag-exited
       :graphic {:fx/type ui/image-icon
                 :path (if outline-error? "icons/32/Icons_E_02_error.png" icon)
                 :size 16}
       :accessory {:fx/type fx.toggle-button/lifecycle
                   :style-class ["toggle-button" "visibility-toggle"]
                   :on-mouse-clicked (fn/partial toggle-visibility! (.-node-outline-key-path row))
                   :graphic {:fx/type fx.svg-path/lifecycle
                             :content (if hidden eye-closed-path eye-open-path)}}}
      (= editing-node-id node-id)
      (assoc :editor {:fx/type rename-editor :node-id node-id :swap-state swap-state}))))

(defonce/record SelectionProvider [outline-view tree-view]
  handler/SelectionProvider
  (selection [_this evaluation-context]
    (g/node-value outline-view :selected-entries evaluation-context))
  (succeeding-selection [_this _evaluation-context]
    (let [roots (ui/selection-root-items tree-view (comp peek :item-id-path))]
      [(tree-item-entry (ui/succeeding-selection-item tree-view roots))]))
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
  [app-view ^KeyEvent event]
  (let [keymap (g/node-value app-view :keymap)
        rename-shortcuts (keymap/shortcuts keymap :edit.rename)]
    (condp = (.getCode event)
      KeyCode/ENTER
      (do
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
                    (map :item-id-path)))))]
        (.addListener selected-items listener)
        #(.removeListener selected-items listener)))
    fx.lifecycle/scalar))

(defn- outline-command-context [outline-view swap-state tree-view]
  (handler/->context :outline
                     {:outline-view outline-view
                      :swap-outline-state swap-state}
                     (->SelectionProvider outline-view tree-view)
                     {}
                     {Long (comp :node-id outline/entry-item)
                      resource/Resource (comp :link outline/entry-item)}))

(def ^:private prop-selected-item-id-paths
  (fx/make-prop
    (fx.mutator/setter
      (fn set-selected-item-id-paths [^TreeView tree-view [new-selected-item-id-paths _root]]
        (let [selection-model (.getSelectionModel tree-view)

              old-selected-item-id-paths
              (coll/into-> (.getSelectedItems selection-model) #{}
                (filter some?)
                (map #(-> ^TreeItem % .getValue :item-id-path)))]
          (when-not (= old-selected-item-id-paths new-selected-item-id-paths)
            (let [rows
                  (fxui.tree-view/matching-rows
                    tree-view
                    (fn [^TreeItem item]
                      (contains? new-selected-item-id-paths (:item-id-path (.getValue item)))))]
              (fxui.tree-view/select-rows! tree-view rows 0)
              (when (coll/not-empty rows)
                (ui/scroll-tree-view-to-encompass-selection! tree-view)))))))
    fx.lifecycle/scalar))

(defn- outline-tree-control
  [{:keys [project outline-view app-view localization-state active-resource-node state swap-state decorated-outline]}]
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
    {:fx/type fxui/ext-with-extra-props
     ;; Apply selection after the root and selection mode.
     ;; Restore selection after the tree has installed its selection listeners.
     ;; Reapply selection when the root changes, including after reordering.
     :props {prop-selected-item-id-paths (coll/pair selected-item-id-paths root)}
     :desc {:fx/type fxui.tree-view/view
            :localization-state localization-state
            :id "outline"
            :pref-width 269
            :pref-height 326
            :root root
            :selection-mode :multiple
            :on-selected-items-changed #(update-selection! app-view swap-state active-resource-node %)
            prop-outline-selection-paths outline-view
            :context (fn/partial outline-command-context outline-view swap-state)
            :cell-factory {:describe (fn/partial describe-tree-cell
                                                 (fn/partial click-handler! swap-state)
                                                 (fn/partial drag-entered project outline-view)
                                                 (:editing-node-id state)
                                                 swap-state)}
            :search {:item-text search-item-text
                     :item-fields (fn/partial search-item-fields project localization-state)}
            :filter-key-pressed (fn/partial key-pressed-handler! app-view)
            fxui/prop-filter-drag-over (fn filter-drag-over [^DragEvent event]
                                         (ui/handle-tree-view-scroll-on-drag! (.getSource event) event))
            :on-drag-detected (fn on-drag-detected [^MouseEvent event]
                                (drag-detected project outline-view event)
                                (swap-state assoc :editing-node-id nil))
            :on-drag-over #(drag-over project outline-view %)
            :on-drag-dropped #(error-reporting/catch-all! (drag-dropped project app-view outline-view %))
            :on-context-menu-requested (fn on-context-menu-requested [^ContextMenuEvent event]
                                         (ui/show-context-menu! ::outline-menu event)
                                         (swap-state assoc :editing-node-id nil))}}))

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
                 (if (:entry-tree props)
                   {active-resource-node default-node-id-path->expanded}
                   {})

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

(g/defnk produce-outline-info
  [selection selection-candidates entry-tree hidden-node-outline-key-paths outline-name-paths
   active-resource-node open-resource-nodes
   :as outline-info]
  (-> outline-info
      (dissoc :selection-candidates)
      (assoc :default-selected-entries (outline/selection-entries selection-candidates selection #{}))))

(ui/defc ^:private outline-pane-view
  {:compose [{:fx/type fxui/ext-graph-value
              :endpoint (g/endpoint (:outline-view props) :outline-info)
              :key :outline-info}]}
  [{:keys [outline-info] :as props}]
  (when outline-info
    (-> props
        (dissoc :outline-info)
        (coll/merge outline-info)
        (assoc :fx/type outline-tree-view))))

(defn pane-definition [outline-view props]
  {:id :outline
   :title outline-message
   :location :right-top
   :content (constantly (assoc props :fx/type outline-pane-view :outline-view outline-view))})

(g/defnode OutlineView
  (property tree-selection-paths g/Any (default #{}))

  (input active-outline g/Any :substitute nil)
  (input active-resource-node g/NodeID)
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

  (output outline-info g/Any :cached produce-outline-info))

(defn make-outline-view []
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (g/make-node OutlineView)))))
