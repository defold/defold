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

(ns integration.outline-test
  (:require [cljfx.api :as fx]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.camera :as camera]
            [editor.collection :as collection]
            [editor.game-object :as game-object]
            [editor.gl.pass :as pass]
            [editor.graph-observer :as graph-observer]
            [editor.handler :as handler]
            [editor.localization :as localization]
            [editor.outline :as outline]
            [editor.outline-view :as outline-view]
            [editor.resource :as resource]
            [editor.scene :as scene]
            [editor.scene-visibility :as scene-visibility]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll])
  (:import [javafx.scene.control TreeItem TreeView]
           [javafx.scene.input Clipboard]))

(defn- outline
  ([node]
   (outline node []))
  ([node path]
   (loop [outline (g/node-value node :node-outline)
          path path]
     (if-let [segment (first path)]
       (recur (get (vec (:children outline)) segment) (rest path))
       outline))))

(def ^:private ^:dynamic *clipboard* nil)
(def ^:private ^:dynamic *dragboard* nil)
(def ^:private ^:dynamic *drag-source-entries* nil)

(defn- delete? [node path]
  (outline/delete? [(test-util/outline-entry node path)]))

(defn- delete! [node path]
  (when (delete? node path)
    (g/delete-node! (g/override-root (:node-id (outline node path))))))

(defn- copy! [project node path]
  (let [data (test-util/outline-copy project node path)]
    (alter-var-root #'*clipboard* (constantly data))))

(defn- cut? [node & paths]
  (outline/cut? (mapv #(test-util/outline-entry node %) paths)))

(defn- cut! [project node & paths]
  (let [entries (mapv #(test-util/outline-entry node %) paths)
        data (outline/cut! project entries)]
    (alter-var-root #'*clipboard* (constantly data))))

(defn- paste!
  ([project app-view node]
   (paste! project app-view node []))
  ([project app-view node path]
   (let [it (test-util/outline-entry node path)]
     (assert (outline/paste? project it *clipboard*))
     (outline/paste! project it *clipboard* (partial app-view/select app-view)))))

(defn- copy-paste! [project app-view node path]
  (copy! project node path)
  (paste! project app-view node (butlast path)))

(defn- drag? [node path]
  (outline/drag? [(test-util/outline-entry node path)]))

(defn- drag! [project node path]
  (let [source-entries [(test-util/outline-entry node path)]
        data (outline/copy project source-entries)]
    (alter-var-root #'*dragboard* (constantly data))
    (alter-var-root #'*drag-source-entries* (constantly source-entries))))

(defn- drop!
  ([project app-view node]
   (drop! project app-view node []))
  ([project app-view node path]
   (outline/drop! project
                  *drag-source-entries*
                  (test-util/outline-entry node path)
                  *dragboard*
                  (partial app-view/select app-view))))

(defn- drop?
  ([project node]
   (drop? project node []))
  ([project node path]
   (outline/drop? project
                  *drag-source-entries*
                  (test-util/outline-entry node path)
                  *dragboard*)))

(defn- child-count
  ([node]
   (child-count node []))
  ([node path]
   (count (:children (outline node path)))))

(defn- outline-seq [root]
  (tree-seq :children :children (g/node-value root :node-outline)))

(defn- outline-labeled
  [root label]
  (first (filter #(= label (:label %)) (outline-seq root))))

(defn- label [root path]
  (:label (test-util/outline root path)))

(deftest copy-paste-ref-component
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/main.go")]
      (is (= 4 (child-count root)))
      (copy-paste! project app-view root [0])
      (is (= 5 (child-count root))))))

(deftest copy-paste-double-embed
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/embedded_embedded_sounds.collection")]
      ; 2 go instance
      (is (= 2 (child-count root)))
      (copy! project root [0])
      (paste! project app-view root)
      ; 3 go instances
      (is (= 3 (child-count root))))))

(deftest copy-paste-component-onto-go-instance
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/embedded_embedded_sounds.collection")]
      ; 1 comp instance
      (is (= 1 (child-count root [0])))
      (copy! project root [0 0])
      (paste! project app-view root [0])
      ; 2 comp instances
      (is (= 2 (child-count root [0]))))))

(deftest copy-paste-game-object
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/atlas_sprite.go")]
      ; 1 comp instance
      (is (= 1 (child-count root)))
      (copy! project root [0])
      (paste! project app-view root)
      ; 2 comp instances
      (is (= 2 (child-count root)))
      (is (contains? (outline root [1]) :icon))
      (cut! project root [0])
      ; 1 comp instances
      (is (= 1 (child-count root))))))

(deftest delete-component
  (with-clean-system
    (let [[workspace project app-view] (test-util/setup!)
          root (test-util/resource-node project "/logic/atlas_sprite.go")]
      ; 1 comp instance
      (is (= 1 (child-count root)))
      (delete! root [0])
      (is (= 0 (child-count root))))))

(deftest copy-paste-collection
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/atlas_sprite.collection")]
      ; * Collection
      ;   * main (ref-game-object)
      ;     * sprite (component)
      ; 1 go instance
      (is (= 1 (child-count root)))
      ; 1 sprite comp
      (is (= 1 (child-count root [0])))
      (copy! project root [0]) ;; copy go-instance
      (paste! project app-view root) ;; paste into root
      ; 2 go instances
      (is (= 2 (child-count root)))
      ; 1 sprite comp
      (is (= 1 (child-count root [1])))
      (paste! project app-view root [0])
      ; 1 sprite comp + 1 go instance
      (is (= 2 (child-count root [0])))
      ; go instance can be cut
      (is (cut? root [0 0]))
      (cut! project root [0 0])
      ; 1 sprite
      (is (= 1 (child-count root [0]))))))

(deftest copy-paste-between-collections
  (test-util/with-loaded-project
    (let [;; * Collection
          ;;   * main (ref-game-object)
          ;;     * sprite (component)
          src-root (test-util/resource-node project "/logic/atlas_sprite.collection")
          ;; * Collection
          tgt-root (test-util/resource-node project "/collection/test.collection")]
      ; 0 go instance
      (is (= 0 (child-count tgt-root)))
      (copy! project src-root [0]) ;; copy go-instance from source
      (paste! project app-view tgt-root) ;; paste into target root
      ; 1 go instance
      (is (= 1 (child-count tgt-root))))))

(deftest copy-paste-collection-instance
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_props.collection")]
      ; Original tree
      ; + Collection (root)
      ;   + props (collection)
      ;     + props (go)
      ;     + props_embedded (go)
      ; 1 collection instance
      (is (= 1 (child-count root)))
      ; 2 go instances
      (is (= 2 (child-count root [0])))
      (copy! project root [0])
      (paste! project app-view root)
      (is (= 2 (child-count root)))
      ; 2 go instances in referenced collection
      (is (= 2 (child-count root [0])))
      (is (= 2 (child-count root [1])))
      (cut! project root [0 0])
      ; 1 go instance remains in referenced collection
      (is (= 1 (child-count root [0])))
      (is (= 1 (child-count root [1])))
      (paste! project app-view root)
      ; 2 collection instances + 1 go instances
      (is (= 3 (child-count root)))
      (cut! project root [2])
      (paste! project app-view root [0])
      ; 2 collection instances
      (is (= 2 (child-count root)))
      ; 2 go instances in referenced collection
      (is (= 2 (child-count root [0])))
      (is (= 2 (child-count root [1]))))))

(deftest dnd-collection
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/atlas_sprite.collection")]
      (is (= 1 (child-count root)))
      (let [first-id (get (outline root [0]) :label)]
        (drag! project root [0])
        (is (not (drop? project root)))
        (is (not (drop? project root [0])))
        (copy-paste! project app-view root [0])
        (is (= 2 (child-count root)))
        (let [second-id (get (outline root [1]) :label)]
          (is (not= first-id second-id))
          (drag! project root [1])
          (is (drop? project root [0]))
          (drop! project app-view root [0])
          (is (= 1 (child-count root)))
          (is (= 2 (child-count root [0])))
          (is (= second-id (get (outline root [0 0]) :label)))
          (drag! project root [0 0])
          (drop! project app-view root)
          (is (= 2 (child-count root)))
          (is (= second-id (get (outline root [1]) :label))))))))

(deftest copy-paste-dnd-collection
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/atlas_sprite.collection")]
      (copy-paste! project app-view root [0])
      (drag! project root [0])
      (drop! project app-view root [1]))))

(deftest dnd-between-instances-of-same-collection
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_props.collection")
          props (test-util/resource-node project "/collection/props.collection")]
      ; Original tree
      ; + Collection (root)
      ;   + props (collection)
      ;     + props (go)
      ;     + props_embedded (go)
      (copy-paste! project app-view root [0])
      ; Current tree
      ; + Collection (root)
      ;   + props (collection)
      ;     + props (go)
      ;     + props_embedded (go)
      ;   + props1 (collection)
      ;     + props (go)
      ;     + props_embedded (go)
      (is (= "props_embedded" (:label (outline root [0 1]))))
      (is (= "props_embedded" (:label (outline root [1 1]))))
      (drag! project root [0 1])
      ;; Not possible to drop onto the same game object in the other instance
      ;; since both are references to the same embedded game object
      (is (not (drop? project root [1 1])))
      (drop! project app-view root [1 1])
      (is (= 2 (child-count props)))
      (is (= 2 (child-count root [0])))
      (is (= 2 (child-count root [1]))))))

(deftest read-only-items
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/main.gui")]
      (doseq [path [[] [0] [1] [2] [3]]]
        (is (not (delete? root path)))
        (is (not (cut? root path)))
        (is (not (drag? root path)))))))

(deftest dnd-gui
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/logic/main.gui")]
      (let [first-id (get (outline root [0 1]) :label)
            next-id (get (outline root [0 2]) :label)]
        (drag! project root [0 1])
        (drop! project app-view root [0 0])
        (let [second-id (get (outline root [0 0 0]) :label)]
          (is (= first-id second-id))
          (is (= next-id (get (outline root [0 1]) :label)))
          (drag! project root [0 0 0])
          (drop! project app-view root [0])
          (is (= second-id (get (outline root [0 5]) :label))))))))

(defn- prop [root path property]
  (let [p (g/node-value (:node-id (outline root path)) :_properties)]
    (get-in p [:properties property :value])))

(deftest copy-paste-gui-box
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/simple.gui")
          path [0 0]
          texture (prop root path :texture)]
      (copy-paste! project app-view root path)
      (is (= texture (prop root [0 2] :texture))))))

;; GUI copy/paste increments the copied node's number, skips occupied numbers,
;; and does not reuse lower gaps (regression for #11868).
(deftest copy-paste-numbered-gui-node
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/simple.gui")]
      (g/set-property! (:node-id (outline root [0 0])) :id "node_1")
      (g/set-property! (:node-id (outline root [0 1])) :id "node_3")

      (copy-paste! project app-view root [0 0])
      (is (= "node_2" (prop root [0 2] :id)))

      (paste! project app-view root [0])
      (is (= "node_4" (prop root [0 3] :id)))

      (delete! root [0 2])
      (copy-paste! project app-view root [0 2])
      (is (= "node_5" (prop root [0 3] :id))))))

(deftest copy-paste-gui-text-utf-16
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/simple.gui")
          path [0 1]
          text (prop root path :text)]
      (copy-paste! project app-view root path)
      (is (= text (prop root [0 2] :text))))))

(deftest copy-paste-gui-template
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/scene.gui")
          path [0 1]
          orig-sub-id (prop root (conj path 0) :generated-id)]
      (is (= "sub_scene/sub_box" (:label (outline root [0 1 0]))))
      (copy-paste! project app-view root path)
      (is (= orig-sub-id (prop root (conj path 0) :generated-id)))
      (let [copy-path [0 4]
            copy-sub-id (prop root (conj copy-path 0) :generated-id)]
        (is (not (nil? copy-sub-id)))
        (is (not= copy-sub-id orig-sub-id))
        (is (= "sub_scene/sub_box" (:label (outline root [0 1 0]))))
        (is (= "sub_scene1/sub_box" (:label (outline root [0 4 0])))))))
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/super_scene.gui")
          tmpl-path [0 0]]
      (g/transact (g/set-property (:node-id (outline root (conj tmpl-path 0))) :position [-100.0 0.0 0.0]))
      (copy-paste! project app-view root tmpl-path)
      (let [p (g/node-value (:node-id (outline root [0 1])) :_properties)]
        (is (= -100.0 (get-in p [:properties :template :value :overrides "box" :position 0])))))))

(deftest copy-paste-gui-template-delete-repeat
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/scene.gui")
          path [0 1]]
      (dotimes [i 5]
        (is (= "sub_scene" (:label (outline root path))))
        (is (not (outline-labeled root "sub_scene1")))
        (copy-paste! project app-view root path)
        (let [new-tmpl (outline-labeled root "sub_scene1")]
          (is new-tmpl)
          (is (g/node-value (:node-id new-tmpl) :_properties))
          (g/transact (g/delete-node (:node-id new-tmpl))))))))

(deftest dnd-gui-template
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/scene.gui")
          tmpl-path [0 1]
          new-pos [-100.0 0.0 0.0]
          super-root (test-util/resource-node project "/gui/super_scene.gui")
          super-tmpl-path [0 0]]
      (is (contains? (:overrides (prop super-root super-tmpl-path :template)) "sub_scene/sub_box"))
      (is (= "sub_scene" (get (outline root tmpl-path) :label)))
      (is (not (nil? (outline root (conj tmpl-path 0)))))
      (let [sub-id (:node-id (outline root (conj tmpl-path 0)))]
        (g/transact (g/set-property sub-id :position new-pos)))
      (drag! project root tmpl-path)
      (drop! project app-view root [0 0])
      (let [tmpl-path [0 0 1]]
        (is (= -100.0 (get-in (prop root tmpl-path :template) [:overrides "sub_box" :position 0])))
        (is (= "sub_scene" (get (outline root tmpl-path) :label)))
        (is (not (nil? (outline root (conj tmpl-path 0)))))
        (is (= new-pos (prop root (conj tmpl-path 0) :position))))
      (is (contains? (:overrides (prop super-root super-tmpl-path :template)) "sub_scene/sub_box")))))

(deftest gui-template-overrides
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/scene.gui")
          paths [[0 1] [0 1 0]]
          new-pos [-100.0 0.0 0.0]
          sub-box (:node-id (outline root [0 1 0]))]
      (g/transact (g/set-property sub-box :position new-pos))
      ;; NOTE: Only the affected node is marked as overridden.
      ;; Parent nodes obtain the :child-overridden? attribute
      ;; when decorated in the outline view.
      (is (not (:outline-overridden? (outline root [0]))))
      (is (not (:outline-overridden? (outline root [0 1]))))
      (is (:outline-overridden? (outline root [0 1 0]))))))

(deftest gui-template-structure-modifiable
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/scene.gui")
          sub-path [0 1 0]]
      (is (delete? root sub-path))
      (is (cut? root sub-path))
      (is (drag? root sub-path)))))

(deftest outline-shows-missing-parts
  (with-clean-system
    (let [[workspace project] (log/without-logging (test-util/setup! "test/resources/missing_project"))]  ; no logging as purposely partially broken project
      (testing "Missing go file visible in collection outline"
        (let [root (test-util/resource-node project "/missing_go.collection")]
          (is (= 1 (child-count root)))
          (is (.startsWith (:label (outline root [0])) "non-existent"))))
      (testing "Missing sub collection visible in collection outline"
        (let [root (test-util/resource-node project "/missing_collection.collection")]
          (is (= 1 (child-count root)))
          (is (.startsWith  (:label (outline root [0])) "non-existent"))))
      (testing "Missing script visible in go outline"
        (let [root (test-util/resource-node project "/missing_component.go")]
          (is (= 1 (child-count root)))
          (is (.startsWith (:label (outline root [0])) "non-existent"))))
      (testing "Missing script visible in collection-go-outline"
        (let [root (test-util/resource-node project "/missing_go_component.collection")
              labels (map :label (outline-seq root))]
          (is (= [(localization/message "outline.collection")
                  "missing_component"
                  "non-existent"]
                 labels)))))))

(deftest outline-shows-nil-parts
  (with-clean-system
    (let [[workspace project] (log/without-logging (test-util/setup! "test/resources/nil_project"))]  ; no logging as purposely partially broken project
      (testing "Nil go file visible in collection outline"
        (let [root (test-util/resource-node project "/nil_go.collection")]
          (is (= 1 (child-count root)))
          (is (.startsWith (:label (outline root [0])) "nil-go"))))
      (testing "Nil sub collection visible in collection outline"
        (let [root (test-util/resource-node project "/nil_collection.collection")]
          (is (= 1 (child-count root)))
          (is (.startsWith  (:label (outline root [0])) "nil-collection"))))
      (testing "Nil script visible in go outline"
        (let [root (test-util/resource-node project "/nil_component.go")]
          (is (= 1 (child-count root)))
          (is (.startsWith (:label (outline root [0])) "nil-component"))))
      (testing "Nil script visible in collection-go-outline"
        (let [root (test-util/resource-node project "/nil_go_component.collection")
              labels (map :label (outline-seq root))]
          (is (= [(localization/message "outline.collection")
                  "nil-go"
                  "nil-component"]
                 labels)))))))

(deftest outline-tile-source
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/graphics/sprites.tileset")
          ol (g/node-value node-id :node-outline)]
      (is (some? ol)))))

(deftest copy-paste-particlefx
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/particlefx/fireworks_big.particlefx")]
      ; Original tree
      ; Root (particlefx)
      ; + Drag (modifier)
      ; + Acceleration (modifier)
      ; + primary (emitter)
      ; + secondary (emitter)
      (is (= 4 (child-count root)))
      (copy! project root [2])
      (paste! project app-view root)
      (is (= 5 (child-count root)))
      (is (some? (g/node-value (:node-id (outline root [3])) :scene))))))

;; Pasted packages append in the outline and get unique names, so renaming the
;; copy preserves references to the original package through undo and redo.
(deftest copy-paste-live-update-package
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [root (test-util/resource-node project "/packages.archivemanifest")
          original (g/node-value root :save-value)
          [levels copy] (:packages original)
          pasted (assoc original :packages [levels copy (assoc levels :name "levels1")])
          renamed (assoc-in pasted [:packages 2 :name] "renamed")]
      (copy-paste! project app-view root [2])
      (is (= pasted (g/node-value root :save-value)))
      (is (coll/empty? (g/node-value root :diagnostics)))
      (g/transact (g/set-property (:node-id (outline root [4])) :id "renamed"))
      (is (= renamed (g/node-value root :save-value)))
      (g/undo! :undo/global)
      (is (= pasted (g/node-value root :save-value)))
      (g/undo! :undo/global)
      (is (= original (g/node-value root :save-value)))
      (g/redo! :undo/global)
      (is (= pasted (g/node-value root :save-value)))
      (g/redo! :undo/global)
      (is (= renamed (g/node-value root :save-value))))))

;; Pasted Add rules follow the destination's Remove rule and retain their
;; relative order, so the last matching rule still wins.
(deftest paste-live-update-rules-appends
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [manifest {:packages [{:name "source"
                                :rules [{:name "Episode" :path "/episode[.]collection"}
                                        {:name "Data" :path "/extra[.]json"}]}
                               {:name "destination"
                                :rules [{:name "Include source" :package "source"}
                                        {:name "Exclude source" :package "source" :operation :remove}]}]}]
      (test-util/make-resource! workspace "/new.archivemanifest" manifest)
      (workspace/resource-sync! workspace)
      (let [root (test-util/resource-node project "/new.archivemanifest")
            original (g/node-value root :save-value)
            pasted (update-in original [:packages 1 :rules] into (get-in original [:packages 0 :rules]))
            data (test-util/outline-copy project root [2 0] [2 1])]
        (outline/paste! project (test-util/outline-entry root [3]) data (partial app-view/select app-view))
        (is (= pasted (g/node-value root :save-value)))
        (g/undo! :undo/global)
        (is (= original (g/node-value root :save-value)))))))

;; Copies of the first preset append after existing presets in both groups.
(deftest paste-live-update-presets-appends
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/new.archivemanifest")
    (workspace/resource-sync! workspace)
    (let [root (test-util/resource-node project "/new.archivemanifest")]
      (doseq [[group label copy-name] [[0 :container-presets "Zip1"]
                                       [1 :file-compression-presets "None1"]]]
        (let [original (g/node-value root :save-value)
              preset (first (label original))
              pasted (update original label conj (assoc preset :name copy-name))]
          (copy-paste! project app-view root [1 group 0])
          (is (= pasted (g/node-value root :save-value))))))))

(deftest copied-contents
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_sub_props.collection")]
      ;; Original tree
      ;; Collection (collection "/collection/sub_sub_props.collection")
      ;; + sub_props (collection "/collection/sub_props.collection")
      ;;   + props (collection "/collection/props.collection")
      ;;     + props (game_object "/game_object/props.go")
      ;;       + script (script "/script/props.script")
      ;;     + props_embedded (game-object)
      ;;       + script (script "/script/props.script")

      ;; Copy "props_embedded" game_object.
      (is (= "props_embedded" (:label (outline root [0 0 1]))))
      (let [{:keys [arcs attachments nodes]} (#'outline/deserialize (copy! project root [0 0 1]))
            serial-id->node-type (into {} (map (juxt :serial-id :node-type)) nodes)]

        (is (= {0 collection/EmbeddedGOInstanceNode
                1 game-object/GameObjectNode
                2 game-object/ReferencedComponent}
               serial-id->node-type))

        ;; When pasting, we will invoke the tx-attach-fn from the matching req.
        ;; In this case, EmbeddedGOInstanceNode will select the GameObjectNode
        ;; as the parent for the pasted ReferencedComponent.
        (is (= [[0 2]]
               (sort attachments)))

        ;; Copied arcs should not include connections made by the tx-attach-fn
        ;; selected to attach the ReferencedComponent to the GameObjectNode.
        (is (= [[0 :url 1 :base-url]
                [1 :_node-id 0 :source-id]
                [1 :build-targets 0 :source-build-targets]
                [1 :ddf-component-properties 0 :ddf-component-properties]
                [1 :node-outline 0 :source-outline]
                [1 :proto-msg 0 :proto-msg]
                [1 :resource 0 :source-resource]
                [1 :resource-property-build-targets 0 :resource-property-build-targets]
                [1 :scene 0 :scene]]
               (sort arcs)))))))

(deftest drag-drop-between-referenced-collections
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_sub_props.collection")]
      ;; Original tree
      ;; Collection (collection "/collection/sub_sub_props.collection")
      ;; + sub_props (collection "/collection/sub_props.collection")
      ;;   + props (collection "/collection/props.collection")
      ;;     + props (game_object "/game_object/props.go")
      ;;       + script (script "/script/props.script")
      ;;     + props_embedded (game-object)
      ;;       + script (script "/script/props.script")

      ;; Drag "props_embedded" game_object to the root collection.
      (is (= "props_embedded" (:label (outline root [0 0 1]))))
      (is (= 1 (child-count root)))
      (is (= 2 (child-count root [0 0])))
      (drag! project root [0 0 1])
      (drop! project app-view root)
      (is (= 2 (child-count root)))
      (is (= 1 (child-count root [0 0])))

      ;; Verify connections.
      (let [dragged-game-object (:node-id (outline root [1]))]
        (is (false? (g/override? dragged-game-object)))
        (is (= "props_embedded" (g/node-value dragged-game-object :id)))
        (is (= ["props_embedded"
                "sub_props"]
               (sort (keys (g/node-value root :id-counts)))))
        (g/set-property! dragged-game-object :id "props_embedded_renamed")
        (is (= ["props_embedded_renamed"
                "sub_props"]
               (sort (keys (g/node-value root :id-counts)))))
        (g/set-property! dragged-game-object :id "props_embedded"))

      ;; Drag "props_embedded" game_object under the "props" game object inside the "props" collection.
      (is (= "props_embedded" (:label (outline root [1]))))
      (is (= "props" (:label (outline root [0 0]))))
      (is (= "props" (:label (outline root [0 0 0]))))
      (is (= 2 (child-count root)))
      (is (= 1 (child-count root [0 0 0])))
      (drag! project root [1])
      (drop! project app-view root [0 0 0])
      (is (= 1 (child-count root)))
      (is (= 2 (child-count root [0 0 0])))

      ;; Verify connections.
      (let [dragged-game-object (:node-id (outline root [0 0 0 0]))]
        (is (true? (g/override? dragged-game-object)))
        (is (= "props_embedded" (g/node-value dragged-game-object :id)))
        (is (= ["props"
                "props_embedded"]
               (sort (keys (g/node-value dragged-game-object :id-counts)))))
        (g/set-property! dragged-game-object :id "props_embedded_renamed")
        (is (= ["props"
                "props_embedded_renamed"]
               (sort (keys (g/node-value dragged-game-object :id-counts)))))))))

(deftest cut-paste-between-referenced-collections
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_sub_props.collection")
          sub-props (test-util/resource-node project "/collection/sub_props.collection")]
      ;; Original tree
      ;; Collection (collection "/collection/sub_sub_props.collection")
      ;; + sub_props (collection "/collection/sub_props.collection")
      ;;   + props (collection "/collection/props.collection")
      ;;     + props (game_object "/game_object/props.go")
      ;;       + script (script "/script/props.script")
      ;;     + props_embedded (game-object)
      ;;       + script (script "/script/props.script")

      ;; Cut "props_embedded" game_object and paste it below "sub_props".
      (is (= "props_embedded" (:label (outline root [0 0 1]))))
      (is (= 2 (child-count root [0 0])))
      (cut! project root [0 0 1])
      (is (= 1 (child-count root [0 0])))

      (is (= "sub_props" (:label (outline root [0]))))
      (is (nil? (outline-labeled sub-props "props_embedded")))
      (is (= 1 (child-count root [0])))
      (paste! project app-view root [0])
      (is (= 2 (child-count root [0])))
      (is (some? (outline-labeled sub-props "props_embedded")))

      ;; Verify connections.
      (let [pasted-game-object (:node-id (outline root [0 1]))
            sibling-game-object (:node-id (outline root [0 0]))]
        (is (g/override? pasted-game-object))
        (is (= "props_embedded" (g/node-value pasted-game-object :id)))
        (is (= ["props"
                "props_embedded"]
               (sort (keys (g/node-value pasted-game-object :id-counts)))))
        (g/set-property! sibling-game-object :id "props_renamed")
        (is (= ["props_embedded"
                "props_renamed"]
               (sort (keys (g/node-value pasted-game-object :id-counts))))))

      ;; Cut "props" game_object and paste it below the root collection.
      (is (= "props" (:label (outline root [0 0 0]))))
      (is (= 1 (child-count root [0 0])))
      (cut! project root [0 0 0])
      (is (= 0 (child-count root [0 0])))

      (is (= (localization/message "outline.collection") (:label (outline root))))
      (is (= 1 (child-count root)))
      (paste! project app-view root)
      (is (= 2 (child-count root)))

      ;; Verify connections.
      (let [pasted-game-object (:node-id (outline root [1]))
            sibling-coll-instance (:node-id (outline root [0]))]
        (is (false? (g/override? pasted-game-object)))
        (is (= "props" (g/node-value pasted-game-object :id)))
        (is (= ["props"
                "sub_props"]
               (sort (keys (g/node-value pasted-game-object :id-counts)))))
        (g/set-property! sibling-coll-instance :id "sub_props_renamed")
        (is (= ["props"
                "sub_props_renamed"]
               (sort (keys (g/node-value pasted-game-object :id-counts)))))))))

(deftest cut-paste-between-referenced-gui-scenes
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/gui/super_scene.gui")
          sub-scene (test-util/resource-node project "/gui/sub_scene.gui")]
      ;; Original tree
      ;; Gui (gui "/gui/super_scene.gui")
      ;; + Nodes
      ;;   + scene (template "/gui/scene.gui")
      ;;     + scene/box (box)
      ;;       + scene/pie (pie)
      ;;     + scene/sub_scene (template "/gui/sub_scene.gui")
      ;;       + scene/sub_scene/sub_box (box)
      ;;     + scene/box1 (box)
      ;;     + scene/text (text)

      ;; Cut "scene/pie" and paste it below "scene/sub_scene/sub_box".
      (is (= "scene/pie" (:label (outline root [0 0 0 0]))))
      (is (= 1 (child-count root [0 0 0])))
      (cut! project root [0 0 0 0])
      (is (= 0 (child-count root [0 0 0])))

      (is (= "scene/sub_scene/sub_box" (:label (outline root [0 0 1 0]))))
      (is (nil? (outline-labeled sub-scene "pie")))
      (is (= 0 (child-count root [0 0 1 0])))
      (paste! project app-view root [0 0 1 0])
      (is (= 1 (child-count root [0 0 1 0])))
      (is (some? (outline-labeled sub-scene "pie")))

      ;; Verify connections.
      (let [sub-box (:node-id (outline root [0 0 1 0]))
            pasted-pie (:node-id (outline root [0 0 1 0 0]))]
        (is (g/override? pasted-pie))
        (is (= "scene/sub_scene/pie" (g/node-value pasted-pie :id)))
        (is (= "scene/sub_scene/sub_box" (g/node-value sub-box :id)))
        (is (= ["scene/sub_scene/pie"
                "scene/sub_scene/sub_box"]
               (sort (keys (g/node-value pasted-pie :id-counts)))))
        (g/set-property! sub-box :id "sub_box_renamed")
        (is (= "scene/sub_scene/sub_box_renamed" (g/node-value sub-box :id)))
        (is (= ["scene/sub_scene/pie"
                "scene/sub_scene/sub_box_renamed"]
               (sort (keys (g/node-value pasted-pie :id-counts)))))
        (g/set-property! sub-box :id "sub_box"))

      ;; Cut "scene/sub_scene/sub_box" and paste it below "Nodes" in the root gui.
      (is (= "scene/sub_scene" (:label (outline root [0 0 1]))))
      (is (= 1 (child-count root [0 0 1])))
      (cut! project root [0 0 1 0])
      (is (= 0 (child-count root [0 0 1])))

      (is (= (localization/message "outline.gui.nodes") (:label (outline root [0]))))
      (is (nil? (outline-labeled root "sub_box")))
      (is (= 1 (child-count root [0])))
      (paste! project app-view root [0])
      (is (= 2 (child-count root [0])))
      (is (some? (outline-labeled root "sub_box")))

      ;; Verify connections.
      (let [pasted-sub-box (:node-id (outline root [0 1]))
            pasted-pie (:node-id (outline root [0 1 0]))
            sibling-scene (:node-id (outline root [0 0]))]
        (is (false? (g/override? pasted-sub-box)))
        (is (= "sub_box" (g/node-value pasted-sub-box :id)))
        (is (= "pie" (g/node-value pasted-pie :id)))
        (is (= "scene" (g/node-value sibling-scene :id)))
        (is (= ["pie"
                "scene"
                "sub_box"]
               (sort (keys (g/node-value pasted-sub-box :id-counts)))))
        (g/set-property! sibling-scene :id "scene_renamed")
        (g/set-property! pasted-sub-box :id "sub_box_renamed")
        (is (= ["pie"
                "scene_renamed"
                "sub_box_renamed"]
               (sort (keys (g/node-value pasted-sub-box :id-counts)))))))))

(deftest cut-paste-multiple
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/go_hierarchy.collection")]
      ; Original tree
      ; Collection
      ; + left (go)
      ;   + left_child (go)
      ; + right (go)
      ;   + right_child (go)
      (is (= 2 (child-count root)))
      (testing "Cut `left_child` and `right`"
        (is (true? (cut? root [0 0] [1])))
        (cut! project root [0 0] [1])
        (is (= 0 (child-count root [0])))
        (is (= 1 (child-count root))))
      (testing "Paste `left_child` and `right` below `root`"
        (paste! project app-view root)
        (is (= 3 (child-count root)))))))

(deftest cut-disallowed-multiple
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/game_object/sprite_with_collision.go")]
      ; Original tree
      ; Game Object
      ; + collisionobject
      ;   + Sphere (shape)
      ;   + Box (shape)
      ;   + Capsule (shape)
      ; + sprite
      (is (= 2 (child-count root)))
      (testing "Cut is disallowed when both `Capsule` and `sprite` are selected"
        (is (false? (cut? root [0 2] [1])))))))

(defn- handler-run [command app-view selection user-data]
  (test-util/handler-run command [{:name :workbench :env {:selection selection :app-view app-view}}] user-data))

(defn- add-collision-shape [app-view collision-object shape-type]
  (handler-run :edit.add-embedded-component app-view [collision-object] {:shape-type shape-type}))

(deftest dnd-collision-shape
  (test-util/with-loaded-project
    (testing "dnd between two embedded"
      (let [root (test-util/resource-node project "/logic/one_embedded.go")
            collision-object (-> (test-util/outline root [0]) :alt-outline :node-id)]
               ; Original tree:
               ; Game Object
               ; + collisionobject
        (copy-paste! project app-view root [0])
        (add-collision-shape app-view collision-object :type-sphere)
               ; Game Object
               ; + collisionobject
               ;   + sphere
               ; + collisionobject1
        (is (= 1 (child-count root [0])))
        (is (= 0 (child-count root [1])))
        (drag! project root [0 0])
        (drop! project app-view root [1])
               ; Game Object
               ; + collisionobject
               ; + collisionobject1
               ;   + sphere
        (is (= 0 (child-count root [0])))
        (is (= 1 (child-count root [1])))))
    (testing "dnd between two references of the same file"
      (let [root (test-util/resource-node project "/game_object/sprite_with_collision.go")]
               ; Original tree:
               ; Game Object
               ; + collisionobject - ref
               ;   + Sphere (shape)
               ;   + Box (shape)
               ;   + Capsule (shape)
               ; + sprite
        (copy-paste! project app-view root [0])
               ; Current tree:
               ; Game Object
               ; + collisionobject - ref
               ;   + Sphere (shape)
               ;   + Box (shape)
               ;   + Capsule (shape)
               ; + collisionobject1 - ref
               ;   + Sphere (shape)
               ;   + Box (shape)
               ;   + Capsule (shape)
               ; + sprite
        (drag! project root [0 0])
        ;; Not possible to drag to the second collisionobject1 since they are references to the same file
        (is (not (drop? project root [1])))))))

;; Dropping a modifier onto another appearance of its emitter preserves the
;; original node. Dropping it onto a different emitter still moves it.
(deftest drag-modifier-between-referenced-emitters
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/go_pfx.collection")
          first-emitter [0 0 0]
          modifier (conj first-emitter 0)
          same-emitter [0 1 0]
          other-emitter [0 1 1]]
      (copy-paste! project app-view root [0 0])
      (copy! project root [0 0 2])
      (paste! project app-view root first-emitter)
      (is (= (:node-id (outline root first-emitter)) (:node-id (outline root same-emitter))))
      (let [modifier-id (:node-id (outline root modifier))]
        (drag! project root modifier)
        (is (not (drop? project root same-emitter)))
        (drop! project app-view root same-emitter)
        (is (= modifier-id (:node-id (outline root modifier))))
        (is (drop? project root other-emitter))
        (drop! project app-view root other-emitter)
        (is (zero? (child-count root first-emitter)))
        (is (= 1 (child-count root other-emitter)))))))

(deftest alt-outlines
  (test-util/with-loaded-project
    (doseq [root (map #(test-util/resource-node project %) [;; Contains both embedded and referenced components
                                                            "/logic/main.go"
                                                            ;; Contains referenced sub collections
                                                            "/collection/sub_defaults.collection"
                                                            ;; Contains both embedded and referenced game objects
                                                            "/logic/hierarchy.collection"])]
      (let [children (-> (g/node-value root :node-outline) :children)
            node-ids (map :node-id children)
            alt-node-ids (map (comp :node-id :alt-outline) children)]
        (is (every? (fn [[nid alt]] (or (nil? alt) (and nid (not= nid alt)))) (map vector node-ids alt-node-ids)))))))

(deftest add-pfx-emitter-modifier
  (test-util/with-loaded-project
    (let [pfx (test-util/open-tab! project app-view "/particlefx/blob.particlefx")
          children-fn (fn [] (mapv :label (:children (test-util/outline pfx []))))
          acceleration (localization/message "command.edit.add-secondary-embedded-component.variant.particlefx.option.acceleration")]
      (is (= ["emitter" acceleration] (children-fn)))
      ;; Add emitter through command
      (handler-run :edit.add-embedded-component app-view [pfx] {:emitter-type :emitter-type-circle})
      (is (= ["emitter" "emitter1" acceleration] (children-fn)))
      ;; Copy-paste 'emitter'
      (copy-paste! project app-view pfx [0])
      (is (= ["emitter" "emitter1" "emitter2" acceleration] (children-fn)))
      ;; Add modifier through command
      (handler-run :edit.add-secondary-embedded-component app-view [pfx] {:modifier-type :modifier-type-acceleration})
      (is (= ["emitter" "emitter1" "emitter2" acceleration acceleration] (children-fn)))
      ;; Copy-paste 'Acceleration'
      (copy-paste! project app-view pfx [3])
      (is (= ["emitter" "emitter1" "emitter2" acceleration acceleration acceleration] (children-fn))))))

(deftest add-to-referenced-collection
  (test-util/with-loaded-project
    (let [root (test-util/resource-node project "/collection/sub_sub_props.collection")
          run-handler! (fn [command user-data root path]
                         (let [parent (:node-id (outline root path))
                               env {:app-view app-view :project project :selection [parent] :workspace workspace}]
                           (test-util/handler-run command [{:env env :name :workbench}] user-data)))
          add-game-object-to-collection! (partial run-handler! :edit.add-embedded-component nil)
          add-child-game-object! (partial run-handler! :edit.add-secondary-embedded-component nil)
          sub-props-collection (test-util/resource-node project "/collection/sub_props.collection")
          props-collection (test-util/resource-node project "/collection/props.collection")]
      ;; Original tree
      ;; Collection (collection "/collection/sub_sub_props.collection")
      ;; + sub_props (collection "/collection/sub_props.collection")
      ;;   + props (collection "/collection/props.collection")
      ;;     + props (game_object "/game_object/props.go")
      ;;       + script (script "/script/props.script")
      ;;     + props_embedded (game-object)
      ;;       + script (script "/script/props.script")

      ;; Add game object to "sub_props" collection.
      (is (= "sub_props" (:label (outline root [0]))))
      (is (= 1 (child-count sub-props-collection)))
      (is (= 1 (child-count root [0])))
      (add-game-object-to-collection! root [0])
      (is (= 2 (child-count root [0])))
      (is (= 2 (child-count sub-props-collection)))

      ;; Verify connections.
      (let [added-game-object (:node-id (outline root [0 1]))
            sibling-coll-instance (:node-id (outline root [0 0]))]
        (is (g/override? added-game-object))
        (is (= "go" (g/node-value added-game-object :id)))
        (is (= "props" (g/node-value sibling-coll-instance :id)))
        (is (= ["go"
                "props"]
               (sort (keys (g/node-value added-game-object :id-counts)))))
        (g/set-property! sibling-coll-instance :id "props_renamed")
        (is (= ["go"
                "props_renamed"]
               (sort (keys (g/node-value added-game-object :id-counts)))))
        (g/set-property! added-game-object :id "added_renamed")
        (is (= ["added_renamed"
                "props_renamed"]
               (sort (keys (g/node-value sibling-coll-instance :id-counts)))))
        (g/set-property! sibling-coll-instance :id "props"))

      ;; Add game object to "props" collection.
      (is (= "props" (:label (outline root [0 0]))))
      (is (= 2 (child-count props-collection)))
      (is (= 2 (child-count root [0 0])))
      (add-game-object-to-collection! root [0 0])
      (is (= 3 (child-count root [0 0])))
      (is (= 3 (child-count props-collection)))

      ;; Verify connections.
      (let [added-game-object (:node-id (outline root [0 0 2]))
            sibling-game-object (:node-id (outline root [0 0 0]))]
        (is (g/override? added-game-object))
        (is (= "go" (g/node-value added-game-object :id)))
        (is (= "props" (g/node-value sibling-game-object :id)))
        (is (= ["go"
                "props"
                "props_embedded"]
               (sort (keys (g/node-value added-game-object :id-counts)))))
        (g/set-property! sibling-game-object :id "props_renamed")
        (is (= ["go"
                "props_embedded"
                "props_renamed"]
               (sort (keys (g/node-value added-game-object :id-counts)))))
        (g/set-property! added-game-object :id "added_renamed")
        (is (= ["added_renamed"
                "props_embedded"
                "props_renamed"]
               (sort (keys (g/node-value sibling-game-object :id-counts)))))
        (g/set-property! sibling-game-object :id "props"))

      ;; Add game object instance to "props" game object.
      (is (= "props" (:label (outline root [0 0 0]))))
      (is (= 3 (count (keys (g/node-value props-collection :go-inst-ids)))))
      (is (= 1 (child-count root [0 0 0])))
      (add-child-game-object! root [0 0 0])
      (is (= 2 (child-count root [0 0 0])))
      (is (= 4 (count (keys (g/node-value props-collection :go-inst-ids))))))))

(deftest gen-node-outline-keys-test
  (is (= [] (outline/gen-node-outline-keys nil)))
  (is (= ["a0"] (outline/gen-node-outline-keys ["a"])))
  (is (= ["a0" "a1"] (outline/gen-node-outline-keys ["a" "a"])))
  (is (= ["a0" "b0" "a1"] (outline/gen-node-outline-keys ["a" "b" "a"])))
  (is (= ["a0" "b0" "c0" "b1" "a1" "b2"] (outline/gen-node-outline-keys ["a" "b" "c" "b" "a" "b"]))))

(deftest next-node-outline-key-test
  (is (= "a0" (outline/next-node-outline-key "a" #{})))
  (is (= "a0" (outline/next-node-outline-key "a1" #{})))
  (is (= "b0" (outline/next-node-outline-key "b11" #{})))
  (is (= "a1" (outline/next-node-outline-key "a" #{"a0"})))
  (is (= "a2" (outline/next-node-outline-key "a" #{"a1"})))
  (is (= "a2" (outline/next-node-outline-key "a123" #{"a0" "a1" "b0" "b1" "b2" "b3"})))
  (is (= "b4" (outline/next-node-outline-key "b123" #{"a0" "a1" "b0" "b1" "b2" "b3"})))
  (is (= "b4" (outline/next-node-outline-key "b123" #{"a1" "b3"}))))

;; An absent outline must decorate without crashing during startup or after
;; closing the last resource tab.
(deftest decorate-empty-outline-test
  (let [decorated
        (outline-view/decorate-outline nil #{} #{} @test-util/localization [])]
    (is (nil? (:outline decorated)))
    (is (= {} (:default-selected-node-id->node-id-paths decorated)))
    (is (= {} (:default-node-id-path->expanded decorated))))
  (let [entry-tree (outline/make-entry-tree {})

        {:keys [outline default-selected-node-id->node-id-paths default-node-id-path->expanded]}
        (outline-view/decorate-outline entry-tree #{} #{} @test-util/localization [])]
    (is (nil? (peek (-> outline :value :item-id-path))))
    (is (= [nil] (-> outline :value :item-id-path)))
    (is (= [] (:children outline)))
    (is (= {} default-selected-node-id->node-id-paths))
    (is (= {[nil] true} default-node-id-path->expanded))))

(defn- attach-shared-outline-node [parent-id child-id]
  (g/connect child-id :node-outline parent-id :child-outlines))

(g/defnode SharedOutlineNode
  (inherits outline/OutlineNode)
  (property name g/Str)
  (property sort-children g/Bool (default false))
  (output node-outline outline/OutlineData
          (g/fnk [_node-id name sort-children child-outlines]
            (let [requirements [{:node-type outline/OutlineNode
                                 :tx-attach-fn attach-shared-outline-node}]

                  children
                  (if-not sort-children
                    child-outlines
                    (localization/annotate-as-sorted localization/natural-sort-by child-outlines))]
              {:node-id _node-id
               :node-outline-key name
               :label name
               :icon "icons/32/Icons_13-Atlas.png"
               :child-reqs requirements
               :children [{:node-id _node-id
                           :node-outline-key "group"
                           :label "Group"
                           :icon "icons/32/Icons_13-Atlas.png"
                           :read-only true
                           :child-reqs requirements
                           :children children}]}))))

;; Localized sorting must retain rebased owners and nested selection paths,
;; including after an outline is claimed more than once. Equal siblings keep
;; their separate entries when the tree items are sorted.
(deftest claim-outline-with-localized-derived-entries
  (let [sibling {:node-id 1 :node-outline-key "sibling" :label "A"}

        children
        [{:node-id 1
          :node-outline-key "parent"
          :label "B"
          :children [{:node-id 1 :node-outline-key "tip" :label "Tip"}]}
         sibling
         sibling]

        source-outline {:node-id 1 :label "Source"
                        :children (localization/annotate-as-sorted localization/natural-sort-by children)}]
    (doseq [claimed-outline [(outline/claim-outline source-outline 2)
                             (outline/claim-outline (outline/claim-outline source-outline 4) 2)]]
      (let [entry-tree (outline/make-entry-tree claimed-outline)

            decorated-outline
            (:outline (outline-view/decorate-outline entry-tree #{} #{} @test-util/localization []))

            [sibling other-sibling parent] (:children decorated-outline)
            tip (first (:children parent))]
        (is (= ["sibling" "parent"] (mapv #(-> % :value :item :node-outline-key) [sibling parent])))
        (is (= [2 2] (mapv #(-> % :value :item :node-id) [sibling parent])))
        (is (= (outline/->OutlineEntrySelection 2 ["parent" "tip"])
               (peek (-> tip :value :item-id-path))))
        (is (identical? claimed-outline (-> decorated-outline :value :item)))
        (is (= [2 "parent" "tip"] (-> tip :value :node-outline-key-path)))
        (is (= (-> parent :value :item-id-path) (pop (-> tip :value :item-id-path))))
        (doseq [[index row] [[1 sibling] [2 other-sibling]]]
          (let [entry
                (-> entry-tree outline/tree-item-children (nth index) outline/tree-item-entry)]
            (is (identical? (outline/entry-item-id-path entry) (-> row :value :item-id-path)))))))))

(g/defnode SharedSceneOutlineNode
  (inherits SharedOutlineNode)
  (output scene g/Any
          (g/fnk [_node-id]
            {:node-id _node-id
             :children [{:node-id _node-id
                         :node-outline-key "group"
                         :selection-id (outline/->OutlineEntrySelection _node-id ["group"])
                         :renderable {:passes [pass/transparent pass/selection]}}]})))

;; Referenced components, game objects and collections keep shared-node entries
;; distinct under their new owner without rebasing ordinary child graph nodes.
(deftest referenced-shared-node-outline-entries
  (with-clean-system
    (let [[source child component game-object-instance collection-instance visibility]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [source [SharedSceneOutlineNode :name "Source"]
                             child [SharedOutlineNode :name "Child"]
                             component [game-object/ComponentNode :id "component"]
                             game-object-instance [collection/GameObjectInstanceNode :id "game-object"]
                             collection-instance [collection/CollectionInstanceNode :id "collection"]
                             visibility scene-visibility/SceneVisibilityNode]
                (attach-shared-outline-node source child)
                (g/connect source :node-outline component :source-outline)
                (g/connect source :node-outline game-object-instance :source-outline)
                (g/connect source :node-outline collection-instance :source-outline)
                (g/connect source :scene component :scene)
                (g/connect source :scene game-object-instance :scene)
                (g/connect source :scene collection-instance :scene)
                (g/connect component :scene visibility :active-scene))))]
      (is (= source (get-in (g/node-value source :node-outline) [:children 0 :node-id])))
      (doseq [instance [component game-object-instance collection-instance]]
        (g/transact (g/connect instance :scene visibility :active-scene))
        (let [instance-outline (g/node-value instance :node-outline)
              entry-tree (outline/make-entry-tree instance-outline)

              decorated-outline
              (:outline (outline-view/decorate-outline entry-tree #{} #{} @test-util/localization []))

              group-row (first (:children decorated-outline))
              group (:value group-row)
              group-selection-id (peek (:item-id-path group))
              ordinary-child (-> group-row :children first :value)
              render-data (scene/produce-scene-render-data
                            {:scene (g/node-value instance :scene)
                             :selection [group-selection-id]
                             :hidden-renderable-tags #{}
                             :hidden-node-outline-key-paths #{}
                             :local-camera (camera/make-camera)})]
          (is (= instance (-> group :item :node-id)))
          (is (= (outline/->OutlineEntrySelection instance ["group"]) group-selection-id))
          (is (= child (-> ordinary-child :item :node-id)))
          (is (= child (peek (:item-id-path ordinary-child))))
          (is (= #{["group"]} (g/node-value visibility :outline-name-paths)))
          (is (= [group-selection-id] (mapv :selection-id (:selected-renderables render-data))))
          (is (= #{instance}
                 (coll/into-> (get-in render-data [:renderables pass/selection]) #{}
                   (map :picking-node-id))))
          (is (= (g/node-value child :node-outline) (get-in instance-outline [:children 0 :children 0]))))))))

(g/defnode OutlineCopyState
  (property selection g/Any (default [])))

(defn- outline-pane-desc [project app-view outline-view]
  (let [pane
        (outline-view/pane-definition
          outline-view
          {:project project :app-view app-view :localization test-util/localization})]
    {:fx/type ui/ext-with-evaluation-context
     :desc ((:content pane) {})}))

;; The mounted Outline must reflect graph changes such as validation results
;; without a user event requesting another pane layout.
(deftest outline-observes-graph-changes
  (test-util/with-loaded-project
    (let [outline-view (outline-view/make-outline-view)

          root
          (first
            (g/tx-nodes-added
              (g/transact
                (g/make-nodes [root [SharedOutlineNode :name "Before"]]
                  (g/connect root :node-outline outline-view :active-outline)
                  (g/connect root :_node-id outline-view :active-resource-node)))))

          component
          (ui/run-now
            (fx/create-component (outline-pane-desc project app-view outline-view)))

          ^TreeView tree (fx/instance component)]
      (try
        (ui/run-now
          (graph-observer/refresh!)
          (is (= "Before" (-> tree .getRoot .getValue :item :label)))
          (g/set-property! root :name "After")
          (graph-observer/refresh!))
        (ui/run-now
          (is (= "After" (-> tree .getRoot .getValue :item :label))))
        (finally
          (ui/run-now
            (fx/delete-component component)))))))

(defn- outline-tree-desc [project app-view outline-view open-resource-nodes]
  (assoc (g/node-value outline-view :outline-info)
    :fx/type outline-view/outline-tree-view
    :project project
    :app-view app-view
    :outline-view outline-view
    :localization test-util/localization
    :open-resource-nodes open-resource-nodes))

;; Opening a GUI as text first must leave the scene root expanded by default.
;; Switching back to text must still preserve a manual collapse.
(deftest outline-expansion-after-text-view-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [gui (test-util/resource-node project "/gui/empty.gui")
            outline-view (outline-view/make-outline-view)]
        (g/transact (g/connect gui :_node-id outline-view :active-resource-node))
        (let [text-desc (outline-tree-desc project app-view outline-view [gui])
              component (volatile! (fx/create-component text-desc))]
          (try
            (g/transact (g/connect gui :node-outline outline-view :active-outline))
            (let [scene-desc
                  (outline-tree-desc project app-view outline-view [gui])

                  ^TreeView tree
                  (fx/instance (vswap! component fx/advance-component scene-desc))]
              (is (.isExpanded (.getRoot tree)))
              (.setExpanded (.getRoot tree) false)
              (vswap! component fx/advance-component text-desc)
              (vswap! component fx/advance-component scene-desc)
              (is (false? (.isExpanded (.getRoot tree)))))
            (finally
              (fx/delete-component @component))))))))

;; Renaming a sibling must leave unchanged row values intact. The preceding row
;; selected after deletion must still expose the updated parent and siblings.
(deftest outline-sibling-rename-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [outline-view (outline-view/make-outline-view)

            [root first-child last-child]
            (g/tx-nodes-added
              (g/transact
                (g/make-nodes [root [SharedOutlineNode :name "Root"]
                               first-child [SharedOutlineNode :name "First"]
                               last-child [SharedOutlineNode :name "Last"]
                               state [OutlineCopyState :selection [last-child]]]
                  (attach-shared-outline-node root first-child)
                  (attach-shared-outline-node root last-child)
                  (g/connect root :node-outline outline-view :active-outline)
                  (g/connect root :_node-id outline-view :active-resource-node)
                  (g/connect state :selection outline-view :selection))))

            describe
            (fn describe []
              (outline-tree-desc project app-view outline-view [root]))

            component (volatile! (fx/create-component (describe)))
            ^TreeView tree (fx/instance @component)
            selection-provider (:selection-provider (ui/context tree))
            ^TreeItem group (first (.getChildren (.getRoot tree)))
            children (.getChildren group)
            first-value (.getValue ^TreeItem (first children))]
        (try
          (g/set-property! last-child :name "Renamed")
          (vswap! component fx/advance-component (describe))
          (is (identical? first-value (.getValue ^TreeItem (first children))))
          (is (= "Renamed" (-> ^TreeItem (second children) .getValue :item :label)))
          (is (= [first-value] (ui/succeeding-selection tree [(second children)])))
          (g/with-auto-evaluation-context evaluation-context
            (let [[selected]
                  (handler/selection selection-provider evaluation-context)

                  [successor]
                  (handler/succeeding-selection selection-provider evaluation-context)]
              (is (= last-child (outline/entry-selection-id selected)))
              (is (= first-child (outline/entry-selection-id successor)))
              (is (= (outline/entry-parent selected) (outline/entry-parent successor)))))
          (finally
            (fx/delete-component @component)))))))

;; The displayed selection and command target use source order for the fallback
;; even in a sorted tree. An explicit occurrence survives while its path exists.
(deftest outline-selection-fallback-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [[root _zebra apple _mango child selection-state]
            (g/tx-nodes-added
              (g/transact
                (g/make-nodes [root [SharedOutlineNode :name "Root" :sort-children true]
                               zebra [SharedOutlineNode :name "Zebra"]
                               apple [SharedOutlineNode :name "Apple"]
                               mango [SharedOutlineNode :name "Mango"]
                               child [SharedOutlineNode :name "Child"]
                               _selection-state OutlineCopyState]
                  (attach-shared-outline-node root zebra)
                  (attach-shared-outline-node root apple)
                  (attach-shared-outline-node root mango)
                  (attach-shared-outline-node zebra child)
                  (attach-shared-outline-node apple child)
                  (attach-shared-outline-node mango child))))

            outline-view (outline-view/make-outline-view)

            pane-content-desc
            (fn pane-content-desc []
              (outline-tree-desc project app-view outline-view [root]))

            command-paths
            (fn command-paths []
              (mapv outline/entry-node-outline-key-path
                    (g/node-value outline-view :selected-root-entries)))

            visible-paths
            (fn visible-paths [tree]
              (mapv :node-outline-key-path (ui/selection tree)))

            zebra-path [root "group" "Zebra" "group" "Child"]
            apple-path [root "group" "Apple" "group" "Child"]]
        (g/transact
          [(g/connect selection-state :selection outline-view :selection)
           (g/connect root :node-outline outline-view :active-outline)
           (g/connect root :_node-id outline-view :active-resource-node)
           (g/set-property selection-state :selection [child])])
        (is (= [zebra-path] (command-paths)))
        (let [component (volatile! (fx/create-component (pane-content-desc)))
              ^TreeView tree (fx/instance @component)]
          (try
            (let [^TreeItem group (first (.getChildren (.getRoot tree)))
                  ^TreeItem apple-row (first (.getChildren group))
                  ^TreeItem apple-group (first (.getChildren apple-row))
                  ^TreeItem apple-child (first (.getChildren apple-group))]
              (is (= ["Apple" "Mango" "Zebra"]
                     (mapv #(-> ^TreeItem % .getValue :item :label)
                           (.getChildren group))))
              (is (= [zebra-path] (visible-paths tree) (command-paths)))
              (.setExpanded apple-row true)
              (.setExpanded apple-group true)
              (.clearAndSelect (.getSelectionModel tree) (.getRow tree apple-child))
              (is (= [apple-path] (visible-paths tree) (command-paths)))
              (vswap! component fx/advance-component (pane-content-desc))
              (is (= [apple-path] (visible-paths tree) (command-paths)))
              (testing "A missing selected occurrence falls back to Zebra ahead of Mango in source order"
                (g/transact (g/disconnect child :node-outline apple :child-outlines))
                (is (= [zebra-path] (command-paths)))
                (vswap! component fx/advance-component (pane-content-desc))
                (is (= [zebra-path] (visible-paths tree) (command-paths)))))
            (finally
              (fx/delete-component @component))))))))

;; A drag cannot target its own row, descendants, or parent even if the visible
;; rows came from an earlier outline. A different parent remains a valid target.
(deftest drag-drop-compares-outline-paths-test
  (test-util/with-loaded-project
    (let [[root first-parent second-parent child selection-state outline-view]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [root [SharedOutlineNode :name "Root"]
                             first-parent [SharedOutlineNode :name "First"]
                             second-parent [SharedOutlineNode :name "Second"]
                             child [SharedOutlineNode :name "Child"]
                             selection-state OutlineCopyState
                             outline-view outline-view/OutlineView]
                (attach-shared-outline-node root first-parent)
                (attach-shared-outline-node root second-parent)
                (attach-shared-outline-node first-parent child)
                (attach-shared-outline-node second-parent child)
                (g/connect selection-state :selection outline-view :selection)
                (g/connect root :node-outline outline-view :active-outline)
                (g/connect root :_node-id outline-view :active-resource-node))))

          root-group (outline/->OutlineEntrySelection root ["group"])
          first-group (outline/->OutlineEntrySelection first-parent ["group"])
          second-group (outline/->OutlineEntrySelection second-parent ["group"])
          child-group (outline/->OutlineEntrySelection child ["group"])
          source-path [root root-group second-parent second-group child]

          entries-by-path
          (ui/run-now
            (let [component
                  (fx/create-component (outline-tree-desc project app-view outline-view [root]))

                  ^TreeView tree (fx/instance component)]
              (try
                (coll/into-> (ui/tree-item-seq (.getRoot tree)) {}
                  (map outline-view/tree-item-entry)
                  (coll/pair-map-by outline/entry-item-id-path))
                (finally
                  (fx/delete-component component)))))

          source-row (entries-by-path source-path)
          source-descendant (entries-by-path (conj source-path child-group))
          source-parent (:parent source-row)

          other-parent
          (entries-by-path [root root-group first-parent first-group])]
      (g/transact
        [(g/set-property selection-state :selection [child])
         (g/set-property outline-view :tree-selection-paths #{source-path})])
      (is (= source-row (first (g/node-value outline-view :selected-root-entries))))

      ;; Keep the visible targets from before the rename while the graph
      ;; supplies the renamed source at the same path.
      (g/transact (g/set-property child :name "Renamed Child"))
      (let [sources (g/node-value outline-view :selected-root-entries)
            source (first sources)
            data (outline/copy project sources)]
        (is (= source-path (outline/entry-item-id-path source)))
        (is (not= source-row source))
        (doseq [target [source-row source-descendant source-parent]]
          (is (outline/paste? project target data))
          (is (not (outline/drop? project sources target data))))
        (is (outline/drop? project sources other-parent data))))))

;; Copy must reject shared-node entries and mixed selections containing them,
;; while ordinary nodes remain copyable, including those below such entries.
(deftest copy-disabled-for-shared-node-outline-entries
  (test-util/with-loaded-project
    (let [[source _child state outline-view]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [source [SharedOutlineNode :name "Source"]
                             child [SharedOutlineNode :name "Child"]
                             state OutlineCopyState
                             outline-view outline-view/OutlineView]
                (attach-shared-outline-node source child)
                (g/connect source :_node-id outline-view :active-resource-node)
                (g/connect source :node-outline outline-view :active-outline)
                (g/connect state :selection outline-view :selection))))]
      (doseq [[paths copyable] [[[] false]
                                [[[]] true]
                                [[[0]] false]
                                [[[0 0]] true]
                                [[[0 0 0]] false]
                                [[[] [0]] false]
                                [[[0 0] [0]] false]
                                [[[0] [0 0 0]] false]]]
        (let [selection (mapv #(test-util/outline-entry source %) paths)
              entry-node-id (comp :node-id outline/entry-item)]
          (g/set-property! state :selection (mapv outline/entry-selection-id selection))
          (doseq [context-selection [selection (mapv entry-node-id selection)]]
            (is (= copyable
                   (test-util/handler-enabled? :edit.copy
                                               [(handler/->context :workbench
                                                                   {:outline-view outline-view
                                                                    :selection context-selection}
                                                                   nil {} {Long entry-node-id})]
                                               {}))
                (str "Selected outline paths: " paths))))))))

;; A mixed selection must keep using entries when commands try alternate
;; targets.
;; A referenced resource's alternate target has its own identity and ancestry.
(deftest alternate-outline-selection-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [root
            (test-util/resource-node project "/collection/sub_defaults.collection")

            root-item (g/node-value root :node-outline)
            child-item (coll/first-where :alt-outline (:children root-item))
            child (:node-id child-item)
            alternate-child (-> child-item :alt-outline :node-id)

            outline-view (outline-view/make-outline-view)

            state
            (first (g/tx-nodes-added
                     (g/transact
                       (g/make-nodes [state [OutlineCopyState :selection [root child]]]
                         (g/connect state :selection outline-view :selection)
                         (g/connect root :node-outline outline-view :active-outline)
                         (g/connect root :_node-id outline-view :active-resource-node)))))

            component
            (fx/create-component (outline-pane-desc project app-view outline-view))]
        (try
          (let [{:keys [selection-provider adapters]}
                (ui/context (fx/instance component))]
            (g/with-auto-evaluation-context evaluation-context
              (let [selection
                    (handler/selection selection-provider evaluation-context)

                    alternate
                    (handler/alt-selection selection-provider evaluation-context)]
                (is (= [[root] [root child]] (mapv outline/entry-item-id-path selection)))
                (is (= [[root] [alternate-child]] (mapv outline/entry-item-id-path alternate)))
                (binding [handler/*adapters* adapters]
                  (is (= [root child] (handler/selection->node-ids selection evaluation-context)))
                  (is (= [root alternate-child] (handler/selection->node-ids alternate evaluation-context)))
                  (is (= (:link child-item)
                         (handler/adapt-single [(peek selection)] resource/Resource evaluation-context))))))
            (g/set-property! state :selection [root])
            (g/with-auto-evaluation-context evaluation-context
              (is (coll/empty? (handler/alt-selection selection-provider evaluation-context)))))
          (finally
            (fx/delete-component component)))))))

;; Copy/paste passes through shared-id grouping entries, preserving real child
;; attachments without recursing back into or attaching the parent to itself.
(deftest copy-paste-shared-node-outline-entries
  (test-util/with-loaded-project
    (let [[source child target]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [source [SharedOutlineNode :name "Source"]
                             child [SharedOutlineNode :name "Child"]
                             _target [SharedOutlineNode :name "Target"]]
                (attach-shared-outline-node source child))))

          data (test-util/outline-copy project source [])]
      (is (= source (:node-id (outline source [0]))))
      (is (= child (:node-id (outline source [0 0]))))
      (is (outline/paste? project (test-util/outline-entry target [0]) data))
      (outline/paste! project (test-util/outline-entry target [0]) data nil)
      (is (= "Source" (:label (outline target [0 0]))))
      (is (= "Child" (:label (outline target [0 0 0 0]))))
      (is (not= source (:node-id (outline target [0 0]))))
      (is (not= child (:node-id (outline target [0 0 0 0])))))))

;; Clipboard commands and visibility paths use the current graph selection even
;; without an Outline pane and preserve the chosen occurrence of repeated items.
(deftest clipboard-commands-with-unmounted-outline
  (doseq [mounted [true false]]
    (testing (str "Outline mounted: " mounted)
      (test-util/with-loaded-project
        (ui/run-now
          (let [[root first-parent second-parent child state]
                (g/tx-nodes-added
                  (g/transact
                    (g/make-nodes [root [SharedOutlineNode :name "Root"]
                                   first-parent [SharedOutlineNode :name "First"]
                                   second-parent [SharedOutlineNode :name "Second"]
                                   child [SharedOutlineNode :name "Child"]
                                   _state OutlineCopyState]
                      (attach-shared-outline-node root first-parent)
                      (attach-shared-outline-node root second-parent)
                      (attach-shared-outline-node first-parent child)
                      (attach-shared-outline-node second-parent child))))

                outline-view (outline-view/make-outline-view)

                _ (g/transact
                    [(g/connect state :selection outline-view :selection)
                     (g/connect root :node-outline outline-view :active-outline)
                     (g/connect root :_node-id outline-view :active-resource-node)])

                pane-content-desc
                (fn pane-content-desc []
                  (outline-tree-desc project app-view outline-view [root state]))

                component
                (volatile! (fx/create-component (pane-content-desc)))

                unmount!
                (fn unmount! []
                  (fx/delete-component @component)
                  (vreset! component nil))

                select-second-child!
                (fn select-second-child! []
                  (let [^TreeView tree (fx/instance @component)

                        second-child
                        (reduce
                          (fn [^TreeItem parent index]
                            (.setExpanded parent true)
                            (.get (.getChildren parent) (int index)))
                          (.getRoot tree)
                          [0 1 0 0])]
                    (.clearAndSelect (.getSelectionModel tree) (.getRow tree second-child))))

                selected-paths
                (fn selected-paths []
                  (mapv outline/entry-node-outline-key-path (g/node-value outline-view :selected-entries)))

                visible-paths
                (fn visible-paths []
                  (mapv :node-outline-key-path (ui/selection (fx/instance @component))))

                second-path [root "group" "Second" "group" "Child"]
                first-path [root "group" "First" "group" "Child"]

                selection-provider
                (:selection-provider (ui/context (fx/instance @component)))

                clipboard (Clipboard/getSystemClipboard)

                clipboard-before
                (coll/pair-map-by identity #(.getContent clipboard %) (.getContentTypes clipboard))

                contexts
                (fn contexts []
                  [(handler/->context :workbench
                                      {:outline-view outline-view
                                       :project project
                                       :app-view app-view
                                       :selection (mapv outline/selection-node-id (g/node-value state :selection))}
                                      (app-view/->selection-provider app-view) {} {Long :node-id})])

                select!
                (fn select! [selection]
                  (g/set-property! state :selection selection)
                  (when @component
                    (vswap! component fx/advance-component (pane-content-desc))))

                run!
                (fn run! [command]
                  (is (test-util/handler-enabled? command (contexts) {}))
                  (test-util/handler-run command (contexts) {}))]
            (try
              (select! [child])
              (when-not mounted
                (unmount!))
              (testing "A stale child selection cannot make the root cuttable"
                (select! [root])
                (is (= [[root]] (selected-paths)))
                (g/with-auto-evaluation-context evaluation-context
                  (is (= [root] (mapv (comp :node-id outline/entry-item)
                                      (handler/selection selection-provider evaluation-context)))))
                (is (not (test-util/handler-enabled? :edit.cut (contexts) {}))))
              (testing "Copying a selected parent and descendant copies one subtree"
                (select! [child first-parent])
                (run! :edit.copy)
                (select! [root])
                (run! :edit.paste)
                (is (= 3 (child-count root [0])))
                (is (= "First" (:label (outline root [0 2]))))
                (is (= "Child" (:label (outline root [0 2 0 0])))))
              (testing "Changing selection invalidates the remembered paste parent"
                (select! [second-parent])
                (run! :edit.copy)
                (select! [first-parent])
                (run! :edit.paste)
                (is (= 3 (child-count root [0])))
                (is (= 2 (child-count first-parent [0]))))
              (testing "Paste accepts a shared-node grouping entry as its target"
                (select! [(outline/->OutlineEntrySelection first-parent ["group"])])
                (run! :edit.paste)
                (is (= 3 (child-count root [0])))
                (is (= 3 (child-count first-parent [0]))))
              (testing "Copy and Paste keep the selected occurrence when Outline hides"
                (select! [child])
                (when-not mounted
                  (vreset! component (fx/create-component (pane-content-desc))))
                (select-second-child!)
                (is (= [second-path] (visible-paths) (selected-paths)))
                (if-not mounted
                  (unmount!)
                  (let [tree (fx/instance @component)]
                    (g/transact
                      [(g/disconnect root :node-outline outline-view :active-outline)
                       (g/connect state :_node-id outline-view :active-resource-node)])
                    (select! [])
                    (is (nil? (fx/instance @component)))
                    (g/transact
                      [(g/connect root :node-outline outline-view :active-outline)
                       (g/connect root :_node-id outline-view :active-resource-node)])
                    (select! [child])
                    (is (identical? tree (fx/instance @component)))
                    (is (= [second-path] (visible-paths)))))
                (is (= [second-path] (selected-paths)))
                (run! :edit.copy)
                (run! :edit.paste)
                (is (= 3 (child-count first-parent [0])))
                (is (= 2 (child-count second-parent [0]))))
              (when-not mounted
                (testing "Reopening an explicitly hidden Outline falls back to the first occurrence"
                  (vreset! component (fx/create-component (pane-content-desc)))
                  (is (= [first-path] (visible-paths) (selected-paths)))
                  (run! :edit.copy)
                  (run! :edit.paste)
                  (is (= 4 (child-count first-parent [0])))
                  (is (= 2 (child-count second-parent [0])))))
              (testing "Cut deletes the current target and Paste restores its subtree"
                (select-second-child!)
                (select! [second-parent child])
                (when-not mounted
                  (unmount!))
                (run! :edit.cut)
                (is (nil? (g/node-by-id second-parent)))
                (is (some? (g/node-by-id child)))
                (g/with-auto-evaluation-context evaluation-context
                  (is (coll/every? #(g/node-by-id (-> % outline/entry-item :node-id))
                                   (handler/selection selection-provider evaluation-context))))
                (select! [root])
                (run! :edit.paste)
                (is (= 3 (child-count root [0]))))
              (finally
                (when @component
                  (fx/delete-component @component))
                (.setContent clipboard clipboard-before)))))))))

;; Command selections resolve current hierarchy and occurrence paths without a
;; TreeView, excluding selected descendants and duplicate occurrences.
(deftest selection-root-entries-test
  (let [root-entries
        (fn root-entries [entry-tree selection preferred]
          (let [candidates (outline/selection-candidates entry-tree selection)]
            (outline/selection-roots (outline/selection-entries candidates selection preferred))))

        entry-tree
        (outline/make-entry-tree
          {:node-id 1
           :children [{:node-id 2 :children [{:node-id 4}]}
                      {:node-id 3 :children [{:node-id 4}]}]})

        paths
        (fn selected-paths [selection preferred]
          (mapv :item-id-path
                (root-entries entry-tree selection preferred)))]
    (testing "Parents cover selected descendants regardless of selection order"
      (is (= [[1 2]] (paths [4 2] #{[1 2 4]})))
      (is (= [[1]] (paths [4 2 1] #{}))))
    (testing "Repeated entries retain their selected occurrence and ancestors"
      (let [entry
            (first (root-entries entry-tree [4] #{[1 3 4]}))]
        (is (= [1 3 4] (:item-id-path entry)))
        (is (= 3 (-> entry :parent :item :node-id)))
        (is (= 1 (-> entry :parent :parent :item :node-id))))
      (is (= [[1 2 4]] (paths [4] #{})))
      (is (= [[1 2 4]] (paths [4] #{[99 4]})))
      (is (= [[1 2 4]] (paths [4 4] #{[1 2 4] [1 3 4]})))
      (is (= [[1 3 4] [1 2]] (paths [4 2] #{[1 2 4] [1 3 4]}))))
    (testing "Shared-node entries have distinct selection identities"
      (let [group (outline/->OutlineEntrySelection 1 ["group"])

            entry-tree
            (outline/make-entry-tree
              {:node-id 1
               :children [{:node-id 1
                           :node-outline-key "group"
                           :children [{:node-id 2}]}]})

            entries (root-entries entry-tree [group] #{})]
        (is (= [1 group] (:item-id-path (first entries))))
        (is (= [group] (mapv #(peek (:item-id-path %))
                             (root-entries entry-tree [2 group] #{}))))))
    (testing "Missing outlines, selections and stale occurrence paths are harmless"
      (is (= [] (root-entries nil [4] #{})))
      (is (= [] (paths [] #{})))
      (is (= [] (paths [99] #{[1 2 4]}))))))
