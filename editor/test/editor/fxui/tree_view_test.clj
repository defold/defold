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

(ns editor.fxui.tree-view-test
  (:require [cljfx.api :as fx]
            [cljfx.fx.tree-item :as fx.tree-item]
            [cljfx.plorer :as plorer]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.fxui.tree-view :as tree-view]
            [editor.outline-view :as outline-view]
            [editor.ui :as ui]
            [integration.test-util :as test-util]
            [support.test-support :refer [with-clean-system]])
  (:import [com.defold.control ExtendedTreeView ExtendedTreeViewSkin LazyTreeItem]
           [java.util List]
           [javafx.application Platform]
           [javafx.collections SetChangeListener]
           [javafx.css PseudoClass]
           [javafx.scene Node Scene]
           [javafx.scene.control ScrollToEvent SelectionMode TextField TreeCell TreeItem TreeItem$TreeModificationEvent TreeView]
           [javafx.scene.input MouseButton MouseEvent]))

(set! *warn-on-reflection* true)

(def ^:private simple-root
  {:fx/type fx.tree-item/lifecycle
   :expanded true
   :children [{:fx/type fx.tree-item/lifecycle :value "alpha"}
              {:fx/type fx.tree-item/lifecycle :value "beta"}]})

(defn- open-search! [^TreeView tree]
  (ui/run-now
    (.snapshot (Scene. tree 400 200) nil)
    (test-util/handler-run :edit.find [(ui/context tree)] {})))

(defmacro ^:private with-search
  "Mounts a tree with search open and binds tree for the body."
  [root search & body]
  `(with-clean-system
     (let [desc#
           {:fx/type tree-view/view
            :localization-state @test-util/localization
            :show-root false
            :root ~root
            :search (assoc ~search :item-text (fn item-text# [item# _#] item#))}

           component# (ui/run-now (fx/create-component desc#))
           ~'^TreeView tree (fx/instance component#)]
       (try
         (open-search! ~'tree)
         ~@body
         (finally
           (ui/run-now (fx/delete-component component#)))))))

(defn- await-preview! [^TreeView tree trigger!]
  (let [matched (promise)
        preview (PseudoClass/getPseudoClass "tree-find-preview")

        listener
        (reify SetChangeListener
          (onChanged [_ change]
            (when (= preview (.getElementAdded change))
              (deliver matched true))))]
    (try
      (ui/run-now
        (.addListener (.getPseudoClassStates tree) listener)
        (trigger!))
      (is (deref matched 5000 false))
      (finally
        (ui/run-now (.removeListener (.getPseudoClassStates tree) listener))))))

(defn- search! [tree query]
  (await-preview!
    tree
    (fn enter-query []
      (let [^TextField field (plorer/one tree ".tree-find-query")]
        (.setText field query)
        (.end field)))))

(defmacro ^:private with-matched-tree
  "Runs the body on the FX thread with tree and its focused search field."
  [root search query & body]
  `(with-search ~root ~search
     (search! ~'tree ~query)
     (ui/run-now
       (let [~'^TextField field (plorer/one ~'tree ".tree-find-query")]
         (.requestFocus ~'field)
         ~@body))))

;; Pressing the search counter must keep the query focused, and dragging
;; the counter must not start a drag of the tree selection.
(deftest search-counter-mouse-events-test
  (with-matched-tree simple-root {} "alpha"
    (let [^Node counter (plorer/one tree ".tree-find-footer")
          dragged (atom false)

          fire!
          (fn fire! [event-type]
            (.fireEvent counter
                        (MouseEvent. event-type
                                     0.0 0.0 0.0 0.0 MouseButton/PRIMARY 1
                                     false false false false
                                     true false false false false true nil)))]
      (.setOnDragDetected tree (ui/event-handler _ (reset! dragged true)))
      (fire! MouseEvent/MOUSE_PRESSED)
      (is (identical? field (.getFocusOwner (.getScene tree))))
      (fire! MouseEvent/DRAG_DETECTED)
      (is (false? @dragged)))))

;; Replacing the root must update matches without selecting the whole query
;; and overwriting it on the next keystroke.
(deftest refresh-preserves-search-input-test
  (doseq [action [:accept :edit]]
    (with-search simple-root {}
      (search! tree "beta")
      (await-preview!
        tree
        (fn replace-root []
          (let [^TextField field (plorer/one tree ".tree-find-query")
                root (TreeItem.)]
            (.requestFocus field)
            (.selectRange field 3 1)
            (doseq [label ["alpha" "gamma" "beta"]]
              (.add (.getChildren root) (TreeItem. label)))
            (.setExpanded root true)
            (.setRoot tree root))))
      (ui/run-now
        (let [^TextField field (plorer/one tree ".tree-find-query")]
          (is (identical? field (.getFocusOwner (.getScene tree))))
          (is (= "beta" (.getText field)))
          (is (= 3 (.getAnchor field)))
          (is (= 1 (.getCaretPosition field)))
          (case action
            :accept
            (do
              (plorer/key-tap! (.getScene tree) :enter)
              (is (= ["beta"] (ui/selection tree))))

            :edit
            (do
              (.replaceSelection field "o")
              (is (= "boa" (.getText field))))))))))

;; A tree refresh must not reopen dismissed suggestions and make Enter
;; complete a qualifier instead of selecting the match.
(deftest refresh-preserves-dismissed-completions-test
  (with-search
    simple-root
    {:item-fields (fn item-fields [item _] {"id" {:value item}})}
    (search! tree "id:beta ")
    (await-preview!
      tree
      (fn dismiss-and-refresh []
        (let [^TextField field (plorer/one tree ".tree-find-query")]
          (.requestFocus field)
          (.positionCaret field 1)
          (plorer/key-tap! (.getScene tree) :escape)
          (.setValue (.getTreeItem tree 0) "other"))))
    (ui/run-now
      (plorer/key-tap! (.getScene tree) :enter)
      (is (= ["beta"] (ui/selection tree))))))

;; A refresh in the same render as Down must discard the pending preview
;; before it follows a child index that no longer exists.
(deftest refresh-during-search-navigation-test
  (let [children (atom (:children simple-root))]
    (with-search
      {:fx/type fx/ext-watcher
       :ref children
       :key :children
       :desc (dissoc simple-root :children)}
      {}
      (search! tree "a")
      (await-preview!
        tree
        (fn remove-second-match []
          (.requestFocus ^TextField (plorer/one tree ".tree-find-query"))
          (plorer/key-tap! (.getScene tree) :down)
          (reset! children [{:fx/type fx.tree-item/lifecycle :value "gamma"}])))
      (ui/run-now
        (plorer/key-tap! (.getScene tree) :enter)
        (is (= ["gamma"] (ui/selection tree)))))))

;; Refining a filter after scrolling away must reveal the first match again
;; even when the same item still matches first.
(deftest refine-filter-reveals-first-match-test
  (let [children
        (mapv (fn child [i] {:fx/type fx.tree-item/lifecycle :value (str i)}) (range 50))]
    (with-search
      (assoc simple-root :children children)
      {:item-fields (fn item-fields [item _] {"id" {:value item}})}
      (search! tree "-id:49 ")
      (let [scrolled (promise)]
        (ui/run-now
          (.scrollTo tree (int 38))
          (.snapshot (.getScene tree) nil)
          (let [^ExtendedTreeViewSkin skin (.getSkin tree)
                flow (.getVirtualFlowInstance skin)]
            (is (pos? (.getIndex (.getFirstVisibleCell flow)))))
          (.addEventHandler tree (ScrollToEvent/scrollToTopIndex)
                            (ui/event-handler event
                              (deliver scrolled (.getScrollTarget ^ScrollToEvent event))))
          (.appendText ^TextField (plorer/one tree ".tree-find-query") "-id:48 "))
        (is (= 0 (deref scrolled 5000 nil)))))))

;; After scrolling away from a preview, Enter and Shift+Enter must bring
;; the current match back into view even if the search closes before rendering.
(deftest accept-reveals-current-match-test
  (let [children
        (mapv (fn child [i]
                {:fx/type fx.tree-item/lifecycle
                 :value (str (if (#{0 25 50} i) "match" "item") i)})
              (range 51))]
    (doseq [all [false true]]
      (with-matched-tree
        (assoc simple-root :children children)
        {}
        "match"
        (let [scene (.getScene tree)
              ^ExtendedTreeViewSkin skin (.getSkin tree)
              flow (.getVirtualFlowInstance skin)]
          (.setSelectionMode (.getSelectionModel tree) SelectionMode/MULTIPLE)
          (.scrollTo tree (int 38))
          (.snapshot scene nil)
          (is (< 25 (.getIndex (.getFirstVisibleCell flow))))
          (plorer/key-tap! scene :down)
          (if all
            (plorer/key-chord! scene [:shift :enter])
            (plorer/key-tap! scene :enter))
          (.snapshot scene nil)
          (is (= 25 (.getFocusedIndex (.getFocusModel tree))))
          (is (<= (.getIndex (.getFirstVisibleCell flow)) 25 (.getIndex (.getLastVisibleCell flow)))))))))

;; Searching values off the FX thread must reveal a nested match without
;; creating TreeItems in an unrelated collapsed branch.
(deftest lazy-tree-search-test
  (let [children
        {"root" ["folder" "other"]
         "folder" ["beta"]
         "other" ["ignored"]}

        realized (atom #{})
        visited (atom #{})

        children-changed
        (ui/event-handler event
          (let [item (.getTreeItem ^TreeItem$TreeModificationEvent event)]
            (swap! realized conj (.getValue item))))]
    (with-matched-tree
      {:fx/type fx/ext-instance-factory
       :create (fn create-root []
                 (doto (LazyTreeItem. "root" children nil)
                   (.setExpanded true)
                   (.addEventHandler (TreeItem/childrenModificationEvent) children-changed)))}
      {:item-children (fn item-children [item]
                        (swap! visited conj [item (Platform/isFxApplicationThread)])
                        (children item))}
      "beta"
      (is (contains? @visited ["ignored" false]))
      (is (contains? @realized "folder"))
      (is (not (contains? @realized "other")))
      (plorer/key-tap! (.getScene field) :enter)
      (is (= ["beta"] (ui/selection tree))))))

;; Previewing a match inside nested lazy folders must leave the selected
;; item below those folders selected and focused, even after Escape.
(deftest preview-preserves-selection-test
  (let [children
        {"root" ["folder" "other-folder" "selected" "last"]
         "folder" ["nested" "other"]
         "nested" ["first" "second"]}]
    (with-search
      {:fx/type fx/ext-instance-factory
       :create (fn create-root []
                 (doto (LazyTreeItem. "root" children nil)
                   (.setExpanded true)
                   (.addEventFilter (TreeItem/childrenModificationEvent) ui/ignore-event-filter)))}
      {:item-children children}
      (ui/run-now
        (doto (.getSelectionModel tree)
          (.setSelectionMode SelectionMode/MULTIPLE)
          (.clearAndSelect 2)))
      (search! tree "second")
      (ui/run-now
        (.snapshot (.getScene tree) nil)
        (let [^TreeCell preview (.lookup tree ".tree-cell:tree-find-current")]
          (is (= "second" (.getItem preview))))
        (is (= ["selected"] (ui/selection tree)))
        (is (= 6 (.getFocusedIndex (.getFocusModel tree))))
        (plorer/key-tap! (.getScene tree) :escape))
      (ui/run-now
        (is (nil? (.lookup tree ".tree-cell:tree-find-current")))
        (is (= ["selected"] (ui/selection tree)))
        (is (= 6 (.getFocusedIndex (.getFocusModel tree))))
        (plorer/key-tap! (.getScene tree) :down)
        (is (= ["last"] (ui/selection tree)))))))

;; Shift+Enter must keep focus on the current match after revealing other
;; matches in collapsed folders above the old selection.
(deftest accept-all-preserves-current-match-test
  (let [children
        {"root" ["alpha" "beta" "selected" "last"]
         "alpha" ["match-one"]
         "beta" ["match-two"]}]
    (with-search
      {:fx/type fx/ext-instance-factory
       :create (fn create-root []
                 (doto (LazyTreeItem. "root" children nil)
                   (.setExpanded true)))}
      {:item-children children}
      (ui/run-now
        (doto (.getSelectionModel tree)
          (.setSelectionMode SelectionMode/MULTIPLE)
          (.clearAndSelect 2)))
      (search! tree "match")
      (ui/run-now
        (.requestFocus ^TextField (plorer/one tree ".tree-find-query"))
        (plorer/key-chord! (.getScene tree) [:shift :enter]))
      (ui/run-now
        (is (= ["match-one" "match-two"] (ui/selection tree)))
        (is (= 1 (.getFocusedIndex (.getFocusModel tree))))
        (plorer/key-tap! (.getScene tree) :down)
        (is (= ["beta"] (ui/selection tree)))))))

;; Right must expand the current match after Shift+Enter, even when it is
;; neither the first nor the last selected folder.
(deftest accept-all-expands-current-match-test
  (let [folders
        (mapv (fn folder [name]
                {:fx/type fx.tree-item/lifecycle
                 :value name
                 :children [{:fx/type fx.tree-item/lifecycle :value "child"}]})
              ["folder-a" "folder-b" "folder-c"])]
    (with-matched-tree
      (assoc simple-root :children folders)
      {}
      "folder"
      (let [scene (.getScene tree)
            selection-model (.getSelectionModel tree)
            current (.getTreeItem tree 1)]
        (.setSelectionMode selection-model SelectionMode/MULTIPLE)
        (plorer/key-tap! scene :down)
        (plorer/key-chord! scene [:shift :enter])
        (is (= ["folder-a" "folder-b" "folder-c"] (ui/selection tree)))
        (is (identical? current (.getSelectedItem selection-model)))
        (is (identical? current (.getFocusedItem (.getFocusModel tree))))
        (plorer/key-tap! scene :right)
        (is (.isExpanded current))))))

;; Outline can expand a branch before applying a new selection in the same
;; render. A deferred focus shift must not override that selection.
(deftest selection-after-expansion-test
  (with-search
    (assoc-in simple-root [:children 0 :children]
              [{:fx/type fx.tree-item/lifecycle :value "child"}])
    {}
    (ui/run-now
      (let [folder (.getTreeItem tree 0)]
        (.clearAndSelect (.getSelectionModel tree) 1)
        (.setExpanded folder true)
        (tree-view/select-rows! tree [1] 0)))
    (ui/run-now
      (is (= ["child"] (ui/selection tree)))
      (is (= 1 (.getFocusedIndex (.getFocusModel tree)))))))

;; Focus must follow the last row immediately on expansion. Checking the
;; new index against the old item count would clear focus (JDK-8125840).
(deftest last-row-focus-after-expansion-test
  (doseq [show-root [true false]
          selected [true false]]
    (testing (str "show-root=" show-root ", selected=" selected)
      (ui/run-now
        (let [tree (ExtendedTreeView.)
              root (TreeItem. "root")
              folder (TreeItem. "folder")
              item (TreeItem. "last")
              model (.getFocusModel tree)]
          (.add (.getChildren folder) (TreeItem. "child"))
          (.addAll (.getChildren root) (List/of folder item))
          (.setExpanded root true)
          (.setShowRoot tree show-root)
          (.setRoot tree root)
          (let [last-row (dec (.getExpandedItemCount tree))]
            (if selected
              (.clearAndSelect (.getSelectionModel tree) last-row)
              (.focus model last-row))
            (.setExpanded folder true)
            (is (= (inc last-row) (.getFocusedIndex model)))
            (is (identical? item (.getFocusedItem model)))))))))

;; Outline replaces the children of an expanded group and selects the
;; preceding sibling on deletion. Down must start from that sibling.
(deftest selection-after-child-removal-test
  (let [^TreeView tree
        (ui/run-now
          (let [tree (ExtendedTreeView.)
                root (TreeItem. "root")
                group (TreeItem. "group")
                sibling (TreeItem. "sibling")]
            (.addAll (.getChildren group) (List/of sibling (TreeItem. "removed")))
            (.addAll (.getChildren root) (List/of group (TreeItem. "next") (TreeItem. "last")))
            (.setExpanded group true)
            (.setExpanded root true)
            (.setRoot tree root)
            (.snapshot (Scene. tree 400 200) nil)
            (.requestFocus tree)
            (.clearAndSelect (.getSelectionModel tree) 3)
            (.setAll (.getChildren group) (List/of sibling))
            (tree-view/select-rows! tree [2] 0)
            tree))]
    (ui/run-now
      (is (= ["sibling"] (ui/selection tree)))
      (is (= 2 (.getFocusedIndex (.getFocusModel tree))))
      (plorer/key-tap! (.getScene tree) :down)
      (is (= ["next"] (ui/selection tree))))))

;; Keyboard focus can move independently of selection. Inserting a row
;; and collapsing its parent must keep focus on the same visible item.
(deftest independent-focus-test
  (with-search simple-root {}
    (ui/run-now
      (let [folder (.getTreeItem tree 0)
            item (.getTreeItem tree 1)
            model (.getFocusModel tree)]
        (.clearAndSelect (.getSelectionModel tree) 0)
        (.focus model 1)
        (.setExpanded folder true)
        (.add (.getChildren folder) (TreeItem. "child"))
        (is (= 2 (.getFocusedIndex model)))
        (is (identical? item (.getFocusedItem model)))
        (.setExpanded folder false)
        (is (= 1 (.getFocusedIndex model)))
        (is (identical? item (.getFocusedItem model)))
        (is (= ["alpha"] (ui/selection tree)))))))

;; Accepting an already selected match must still invoke the handler once
;; and return focus to the tree so Structure can navigate to the symbol again.
(deftest accept-selected-match-test
  (let [accepted (atom [])]
    (with-matched-tree
      simple-root
      {:on-reselect (fn on-reselect [item] (swap! accepted conj item))}
      "beta"
      (.clearAndSelect (.getSelectionModel tree) 1)
      (.focus (.getFocusModel tree) 0)
      (plorer/key-tap! (.getScene field) :enter)
      (is (= ["beta"] @accepted))
      (is (= 1 (.getFocusedIndex (.getFocusModel tree))))
      (is (identical? tree (.getFocusOwner (.getScene tree)))))))

;; Outline searches use editor script types and visible property names, even
;; when a text node has empty content and an unrelated id.
(deftest outline-type-and-property-search-test
  (test-util/with-loaded-project
    (let [gui (test-util/resource-node project "/gui/simple.gui")
          gui-outline (g/node-value gui :node-outline)
          text-node (get-in gui-outline [:children 0 :children 1 :node-id])]
      (g/set-property! text-node :id "caption")
      (g/set-property! text-node :text "")
      (doseq [[path query expected]
              [["/gui/simple.gui" "type:gui-node-type-text has:text " "caption"]
               ["/gui/simple.gui" "has:position -has:Text " "box"]
               ["/logic/one_embedded.go" "type:collisionobject collision_type:collision-object-type-kinematic " "co"]]]
        (testing query
          (let [root (test-util/resource-node project path)
                view (outline-view/make-outline-view)

                _
                (g/transact [(g/connect root :node-outline view :active-outline)
                             (g/connect root :_node-id view :active-resource-node)])

                desc
                (assoc (g/node-value view :outline-info)
                  :fx/type outline-view/outline-tree-view
                  :project project
                  :app-view app-view
                  :outline-view view
                  :localization test-util/localization
                  :open-resource-nodes [root])

                component (ui/run-now (fx/create-component desc))
                ^TreeView tree (fx/instance component)]
            (try
              (open-search! tree)
              (search! tree query)
              (ui/run-now
                (plorer/key-chord! (.getScene tree) [:shift :enter])
                (is (= [expected] (mapv (comp :label :item) (ui/selection tree)))))
              (finally
                (ui/run-now (fx/delete-component component))))))))))

;; Qualifiers differing only in case must keep separate values and completions.
;; Values still match across case variants, including I in a Turkish locale.
(deftest qualifier-case-test
  (with-matched-tree
    simple-root
    {:item-fields (fn item-fields [item _]
                    (when (= "beta" item)
                      {"kind" {:value "FILE"}
                       "KIND" {:value "OTHER"}}))}
    "kind:file KIND:other"
    (doseq [[prefix completion] [["kind:" "kind:FILE "] ["KIND:" "KIND:OTHER "]]]
      (.setText field prefix)
      (.end field)
      (plorer/key-tap! (.getScene tree) :tab)
      (is (= completion (.getText field))))
    (.setText field "kind:file KIND:other")
    (.end field)
    (plorer/key-tap! (.getScene tree) :enter)
    (is (= ["beta"] (ui/selection tree)))))

;; Completion and match acceptance must see preceding keystrokes even when
;; editing back to a finished query before cljfx renders the intermediate state.
(deftest search-between-renders-test
  (with-matched-tree
    simple-root
    {:item-fields (fn item-fields [item _] {"id" {:value item}})}
    "id:beta "
    (let [scene (.getScene tree)]
      (.setText field "id:")
      (.end field)
      (doseq [key [:down :down :enter]]
        (plorer/key-tap! scene key))
      (is (= "id:beta " (.getText field)))
      (plorer/key-tap! scene :enter)
      (is (= ["beta"] (ui/selection tree))))))

;; Page keys move by one popup page from the highlighted suggestion and
;; stop at the first and last suggestions.
(deftest page-through-completions-test
  (with-matched-tree
    (assoc simple-root :children
           (mapv (fn child [id] {:fx/type fx.tree-item/lifecycle :value (str id)}) (range 100 125)))
    {:item-fields (fn item-fields [item _] {"id" {:value item}})}
    "id:100 "
    (doseq [[keys expected] [[[:page-down] "id:110 "]
                             [[:page-down :page-down :page-up] "id:110 "]
                             [[:page-down :page-down :page-down] "id:124 "]
                             [[:down :down :page-up :down] "id:101 "]]]
      (.setText field "id:")
      (.end field)
      (doseq [key keys]
        (plorer/key-tap! (.getScene tree) key))
      (plorer/key-tap! (.getScene tree) :enter)
      (is (= expected (.getText field))))))

;; Shift+Up and Shift+Down must select query text without changing the match.
(deftest shift-arrow-selects-query-text-test
  (with-matched-tree
    (assoc-in simple-root [:children 1 :value] "alpine")
    {}
    "alp"
    (let [scene (.getScene field)]
      (.applyCss field)
      (.positionCaret field 1)
      (plorer/key-chord! scene [:shift :up])
      (is (= "a" (.getSelectedText field)))
      (.positionCaret field 1)
      (plorer/key-chord! scene [:shift :down])
      (is (= "lp" (.getSelectedText field)))
      (plorer/key-tap! scene :enter)
      (is (= ["alpha"] (ui/selection tree))))))

;; Ctrl+Tab must leave the query untouched even when a completion is available.
(deftest modified-tab-skips-completion-test
  (with-matched-tree
    simple-root
    {:item-fields (fn item-fields [item _] {"ext" {:value item}})}
    "ext:beta "
    (.setText field "et")
    (.end field)
    (plorer/key-chord! (.getScene tree) [:control :tab])
    (is (= "et" (.getText field)))
    (.clear field)))

;; Completing a qualifier name must leave its value and subsequent terms intact.
(deftest qualifier-name-completion-test
  (with-matched-tree
    simple-root
    {:item-fields (fn item-fields [item _] {"ext" {:value item}})}
    "ext:beta "
    (doseq [[query caret expected expected-caret]
            [["et:script" 2 "ext:script" 4]
             ["-et:\"a b\" beta" 3 "-ext:\"a b\" beta" 5]]]
      (.setText field query)
      (.positionCaret field caret)
      (plorer/key-tap! (.getScene tree) :tab)
      (is (= expected (.getText field)))
      (is (= expected-caret (.getCaretPosition field)))
      (plorer/key-tap! (.getScene tree) :escape))))

;; Quoted completions must preserve control characters and distinguish
;; escaped backslashes from line breaks in the single-line search field.
(deftest multiline-completion-test
  (let [query "text:\"one\\r\\ntwo\\t\\\"three\\\"\\\\n\" "]
    (with-matched-tree
      simple-root
      {:item-fields (fn item-fields [item _]
                      (when (= "beta" item)
                        {"text" {:value "one\r\ntwo\t\"three\"\\n"}}))}
      query
      (.setText field "text:")
      (.end field)
      (plorer/key-tap! (.getScene tree) :tab)
      (is (= query (.getText field)))
      (plorer/key-tap! (.getScene tree) :enter)
      (is (= ["beta"] (ui/selection tree))))))
