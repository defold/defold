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

(ns integration.scene-test
  (:require [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.camera :as camera]
            [editor.geom :as geom]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.math :as math]
            [editor.scene :as scene]
            [editor.system :as system]
            [editor.types :as types]
            [editor.ui :as ui]
            [integration.test-util :as test-util]
            [internal.graph.types :as gt]
            [util.coll :as coll]
            [util.fn :as fn])
  (:import [editor.types AABB]
           [javafx.css PseudoClass]
           [javafx.event Event]
           [javafx.geometry Insets]
           [javafx.scene Node Scene]
           [javafx.scene.control Tab TabPane]
           [javafx.scene.layout AnchorPane BorderStroke Pane StackPane]
           [javafx.scene.paint Color]
           [javax.vecmath Matrix4d Quat4d Vector3d]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; The mouse-transparent free-camera highlight fills the viewport without
;; adding insets to the scene content or its tab or initializing a GL drawable.
(deftest free-camera-frame-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [tab (Tab.)
            parent (AnchorPane.)

            view-id
            (scene/make-view parent
                             (test-util/resource-node project "/logic/atlas_sprite.collection")
                             {:tab tab
                              :app-view app-view
                              :prefs (test-util/make-test-prefs)
                              :select-fn (partial app-view/select app-view)})

            tabs (TabPane. (into-array Tab [tab]))
            fx-scene (Scene. tabs)]
        (try
          (scene/suspend-scene-view! view-id)
          (.setContent tab parent)
          (.add (.getStylesheets fx-scene) (str (io/resource "editor.css")))
          (.resize tabs 640.0 480.0)
          (.applyCss tabs)
          (let [^Pane frame (.lookup parent ".scene-frame")
                viewport (.getParent ^Node (g/node-value view-id :image-view))
                ^AnchorPane wrapper (.getParent frame)
                ^StackPane content-area (.getParent parent)]
            (is (.isMouseTransparent frame))
            (is (= Color/TRANSPARENT (.getTopStroke ^BorderStroke (first (.getStrokes (.getBorder frame))))))
            (.pseudoClassStateChanged content-area (PseudoClass/getPseudoClass "free-cam-mode-active") true)
            (.applyCss tabs)
            (.layout tabs)
            (let [bounds (.getBoundsInParent viewport)]
              (is (pos? (.getWidth bounds)))
              (is (pos? (.getHeight bounds)))
              (is (identical? wrapper (.getParent viewport)))
              (is (= bounds (.getBoundsInParent frame))))
            (is (not= Color/TRANSPARENT (.getTopStroke ^BorderStroke (first (.getStrokes (.getBorder frame))))))
            (is (= Insets/EMPTY (.getInsets wrapper)))
            (is (= Insets/EMPTY (.getInsets content-area)))
            (is (nil? (g/node-value view-id :drawable))))
          (finally
            (Event/fireEvent tab (Event. Tab/CLOSED_EVENT))))))))

(defn- check-camera-invalidation! [view-id]
  (let [world-space-scene (g/node-value view-id :world-space-scene)
        projected-scene (g/node-value view-id :scene-render-data)
        camera-id (g/node-value view-id :camera-id)
        camera (g/node-value camera-id :local-camera)
        rotated (assoc camera :rotation (math/euler->quat [0.0 90.0 0.0]))]
    (camera/set-camera! camera-id camera rotated false)
    (is (identical? world-space-scene (g/node-value view-id :world-space-scene)))
    (is (not (identical? projected-scene (g/node-value view-id :scene-render-data))))))

(deftest gen-scene
  (testing "Scene generation"
    (let [cases {"/logic/atlas_sprite.collection"
                 (fn [node-id view-id]
                   (let [go (some-> (first (g/inputs (g/now) node-id :child-scenes)) gt/source-id)]
                     (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-101 -97 0] [101 97 0])))
                     (check-camera-invalidation! view-id)
                     (g/transact (g/set-property go :position [10 0 0]))
                     (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-91 -97 0] [111 97 0])))))

                 "/logic/atlas_sprite.go"
                 (fn [node-id view-id]
                   (let [component (some-> (first (g/inputs (g/now) node-id :child-scenes)) gt/source-id)]
                     (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-101 -97] [101 97])))
                     (g/transact (g/set-property component :position [10 0 0]))
                     (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-91 -97] [111 97])))))

                 "/sprite/atlas.sprite"
                 (fn [_node-id view-id]
                   (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-101 -97] [101 97]))))

                 "/car/env/env.cubemap"
                 (fn [_node-id view-id]
                   (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [-1 -1 -1] [1 1 1]))))

                 "/switcher/switcher.atlas"
                 (fn [_node-id view-id]
                   (is (= (g/node-value view-id :scene-aabb) (geom/coords->aabb [0 0] [2048 1024]))))}]

      (test-util/with-loaded-project
        (doseq [[path test-fn] cases]
          (let [[node-id view-id] (test-util/open-scene-view! project app-view path 128 128)]
            (is (not (nil? node-id)) (format "Could not find '%s'" path))
            (test-fn node-id view-id)))))))

(deftest gen-renderables
  (testing "Renderables generation"
    (test-util/with-loaded-project
      (let [path          "/sprite/small_atlas.sprite"
            [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
            renderables   (g/node-value view :all-renderables)]
        (is (reduce fn/and (map #(contains? renderables %) [pass/transparent pass/selection])))))))

(when (gl/supported?)
  (deftest scene-selection
    (testing "Scene selection"
      (test-util/with-loaded-project
        (let [path          "/logic/atlas_sprite.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node       (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)]
          (is (test-util/selected? app-view resource-node))
          ;; Press
          (test-util/mouse-press! view 32 32)
          (is (test-util/selected? app-view resource-node))
          ;; Click
          (test-util/mouse-release! view 32 32)
          (is (test-util/selected? app-view go-node))
          ;; Drag
          (test-util/mouse-drag! view 32 32 32 36)
          (is (test-util/selected? app-view go-node))
          ;; Deselect - default to "root" node
          (test-util/mouse-click! view 0 0)
          (is (test-util/selected? app-view resource-node))
          ;; Toggling
          (let [modifiers (if system/mac? [:meta] [:shift])]
            (test-util/mouse-click! view 32 32)
            (is (test-util/selected? app-view go-node))
            (test-util/mouse-click! view 32 32 modifiers)
            (is (test-util/selected? app-view resource-node))))))))

(when (gl/supported?)
  (deftest scene-multi-selection
    (testing "Scene multi selection"
      (test-util/with-loaded-project
        (let [path          "/logic/two_atlas_sprites.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-nodes      (map gt/source-id (g/inputs (g/now) resource-node :child-scenes))]
          (is (test-util/selected? app-view resource-node))
          ;; Drag entire screen
          (test-util/mouse-drag! view 0 0 128 128)
          (is (every? #(test-util/selected? app-view %) go-nodes)))))))

(defn- pos
  ^Vector3d [node]
  (doto (Vector3d.) (math/clj->vecmath (g/node-value node :position))))

(defn- rot
  ^Quat4d [node]
  (doto (Quat4d.) (math/clj->vecmath (g/node-value node :rotation))))

(defn- scale
  ^Vector3d [node]
  (doto (Vector3d.) (math/clj->vecmath (g/node-value node :scale))))

(when (gl/supported?)
  (deftest transform-tools
    (testing "Transform tools and manipulator interactions"
      (test-util/with-loaded-project
        (let [path "/logic/atlas_sprite.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)]
          (is (test-util/selected? app-view resource-node))
          ;; Initial selection
          (test-util/mouse-click! view 64 64)
          (is (test-util/selected? app-view go-node))
          ;; Move tool
          (test-util/set-active-tool! app-view :move)
          (is (= 0.0 (.x (pos go-node))))
          (test-util/mouse-drag! view 64 64 68 64)
          (is (not= 0.0 (.x (pos go-node))))
          (g/undo! :undo/global)
          ;; Rotate tool
          (test-util/set-active-tool! app-view :rotate)
          (is (= 0.0 (.x (rot go-node))))
          ;; begin drag at y = 80 to hit y axis (for x rotation)
          (test-util/mouse-drag! view 64 80 64 84)
          (is (not= 0.0 (.x (rot go-node))))
          (g/undo! :undo/global)
          ;; Scale tool
          (test-util/set-active-tool! app-view :scale)
          (is (= 1.0 (.x (scale go-node))))
          (test-util/mouse-drag! view 64 64 68 64)
          (is (not= 1.0 (.x (scale go-node)))))))))

(defn- displayed-property-value [view-node-id node-id prop-kw]
  (->> (g/node-value view-node-id :displayed-node-properties)
       (coll/first-where #(= node-id (:node-id %)))
       :properties
       prop-kw
       :value))

(when (gl/supported?)
  (deftest displayed-node-properties-preview-overrides
    (testing "Scene view shows preview overrides in displayed node properties during drag."
      (test-util/with-loaded-project
        (let [path "/logic/atlas_sprite.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)]
          (test-util/mouse-click! view 64 64)
          (is (test-util/selected? app-view go-node))
          (test-util/set-active-tool! app-view :move)
          (let [initial-position (displayed-property-value view go-node :position)]
            (test-util/mouse-press! view 64 64)
            (test-util/mouse-move! view 68 64)
            (let [preview-position (displayed-property-value view go-node :position)]
              (is (not= initial-position preview-position))
              (is (not= (g/node-value go-node :position) preview-position)))
            (test-util/mouse-release! view 68 64)
            (is (= (g/node-value go-node :position)
                   (displayed-property-value view go-node :position)))))))))

(deftest scene-camera-clip-planes-follow-preview-overrides
  (testing "Scene view camera clip planes respond to preview overrides before commit."
    (test-util/with-loaded-project
      (let [path "/logic/atlas_sprite.collection"
            [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
            go-node (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)
            tool-controller (some-> (first (g/inputs (g/now) view :preview-overrides)) gt/source-id)
            initial-position (g/node-value go-node :position)
            initial-camera (g/node-value view :camera)]
        (g/transact
          {:undoable false}
          (g/set-property tool-controller :preview-overrides {go-node {:position [0.0 0.0 -1000.0]}}))
        (let [preview-camera (g/node-value view :camera)]
          (is (< (:z-far initial-camera) (:z-far preview-camera)))
          (is (= initial-position (g/node-value go-node :position))))
        (g/transact
          {:undoable false}
          (g/set-property tool-controller :preview-overrides nil))
        (is (= initial-position (g/node-value go-node :position)))))))

(when (gl/supported?)
  (deftest delete-undo-delete-selection
    (testing "Scene generation"
      (test-util/with-loaded-project
        (let [path          "/logic/atlas_sprite.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node       (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)]
          (is (test-util/selected? app-view resource-node))
          ;; Click
          (test-util/mouse-click! view 32 32)
          (is (test-util/selected? app-view go-node))
          ;; Delete
          (g/transact (g/delete-node go-node))
          (is (test-util/empty-selection? app-view))
          ;; Undo
          (g/undo! :undo/global)
          (is (test-util/selected? app-view go-node))
          ;; Select again
          (test-util/mouse-click! view 32 32)
          (is (test-util/selected? app-view go-node))
          ;; Delete again
          (g/transact (g/delete-node go-node))
          (is (test-util/empty-selection? app-view))
          ;; Select again
          (test-util/mouse-click! view 32 32)
          (is (test-util/selected? app-view resource-node)))))))

(when (gl/supported?)
  (deftest transform-tools-empty-go
    (testing "Transform tools and manipulator interactions"
      (test-util/with-loaded-project
        (let [path          "/collection/empty_go.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node       (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)]
          (is (test-util/selected? app-view resource-node))
          ;; Initial selection (empty go's are not selectable in the view)
          (app-view/select! app-view [go-node])
          (is (test-util/selected? app-view go-node))
          ;; Move tool
          (test-util/set-active-tool! app-view :move)
          (is (= 0.0 (.x (pos go-node))))
          (test-util/mouse-drag! view 64 64 100 64)
          (is (not= 0.0 (.x (pos go-node)))))))))

(when (gl/supported?)
  (deftest transform-tools-preserve-types
    (testing "Transform tools and manipulator interactions"
      (test-util/with-loaded-project
        (let [path "/logic/atlas_sprite.collection"
              [resource-node view] (test-util/open-scene-view! project app-view path 128 128)
              go-node (some-> (first (g/inputs (g/now) resource-node :child-scenes)) gt/source-id)
              original-meta {:version "original"}]
          (app-view/select! app-view [go-node])
          (is (test-util/selected? app-view go-node))

          (testing "Move tool"
            (test-util/set-active-tool! app-view :move)
            (doseq [original-position
                    (mapv #(with-meta % original-meta)
                          [[(float 0.0) (float 0.0) (float 0.0)]
                           [(double 0.0) (double 0.0) (double 0.0)]
                           (vector-of :float 0.0 0.0 0.0)
                           (vector-of :double 0.0 0.0 0.0)])]
              (with-open [_ (test-util/make-system-reverter)]
                (g/set-property! go-node :position original-position)
                (test-util/mouse-drag! view 64 64 68 64)
                (let [modified-position (g/node-value go-node :position)]
                  (is (not= original-position modified-position))
                  (is (= (count original-position) (count modified-position)))
                  (test-util/ensure-number-type-preserving! original-position modified-position)))))

          (testing "Rotate tool"
            (test-util/set-active-tool! app-view :rotate)
            (doseq [original-rotation
                    (mapv #(with-meta % original-meta)
                          [[(float 0.0) (float 0.0) (float 0.0) (float 1.0)]
                           [(double 0.0) (double 0.0) (double 0.0) (double 1.0)]
                           (vector-of :float 0.0 0.0 0.0 1.0)
                           (vector-of :double 0.0 0.0 0.0 1.0)])]
              (with-open [_ (test-util/make-system-reverter)]
                (g/set-property! go-node :rotation original-rotation)
                (test-util/mouse-drag! view 64 80 64 84)
                (let [modified-rotation (g/node-value go-node :rotation)]
                  (is (not= original-rotation modified-rotation))
                  (is (= (count original-rotation) (count modified-rotation)))
                  (test-util/ensure-number-type-preserving! original-rotation modified-rotation)))))

          (testing "Scale tool"
            (test-util/set-active-tool! app-view :scale)
            (doseq [original-scale
                    (mapv #(with-meta % original-meta)
                          [[(float 1.0) (float 1.0) (float 1.0)]
                           [(double 1.0) (double 1.0) (double 1.0)]
                           (vector-of :float 1.0 1.0 1.0)
                           (vector-of :double 1.0 1.0 1.0)])]
              (with-open [_ (test-util/make-system-reverter)]
                (g/set-property! go-node :scale original-scale)
                (test-util/mouse-drag! view 64 64 68 64)
                (let [modified-scale (g/node-value go-node :scale)]
                  (is (not= original-scale modified-scale))
                  (is (= (count original-scale) (count modified-scale)))
                  (test-util/ensure-number-type-preserving! original-scale modified-scale))))))))))

(deftest select-component-part-in-collection
  (testing "Transform tools and manipulator interactions"
    (test-util/with-loaded-project
      (let [path "/collection/go_pfx.collection"
            [resource-node view]          (test-util/open-scene-view! project app-view path 128 128)
            emitter (:node-id (test-util/outline resource-node [0 0 0]))]
        (is (not (seq (g/node-value view :selected-renderables))))
        (app-view/select! app-view [emitter])
        (is (seq (g/node-value view :selected-renderables)))))))

(defn- render-pass? [pass]
  (satisfies? types/Pass pass))

(defn- output-renderable? [renderable]
  (is (map? renderable))
  (is (= #{:aabb
           :batch-key
           :node-id
           :node-id-path
           :node-outline-key
           :node-outline-key-path
           :picking-id
           :picking-node-id
           :parent-world-transform
           :render-fn
           :render-key
           :select-batch-key
           :selected
           :tags
           :user-data
           :world-rotation
           :world-scale
           :world-transform
           :world-translation} (set (keys renderable))))
  (is (instance? AABB (:aabb renderable)))
  (is (some? (:node-id renderable)))
  (is (vector? (:node-id-path renderable)))
  (is (every? some? (:node-id-path renderable)))
  (is (vector? (:node-outline-key-path renderable)))
  (is keyword? (first (:node-outline-key-path renderable)))
  (is (every? string? (rest (:node-outline-key-path renderable))))
  (is (or (nil? (:picking-node-id renderable)) (= (type (:node-id renderable)) (type (:picking-node-id renderable)))))
  (is (instance? Matrix4d (:parent-world-transform renderable)))
  (is (some? (:render-fn renderable)))
  (is (instance? Comparable (:render-key renderable)))
  (is (or (nil? (:selected renderable))
          (= :self-selected (:selected renderable))
          (= :parent-selected (:selected renderable))))
  (is (instance? Matrix4d (:world-transform renderable))))

(defn- output-renderable-vector? [coll]
  (and (vector? coll)
       (every? output-renderable? coll)))

(defn- produce-render-data [scene selection aux-renderables camera]
  (let [scene-render-data (scene/produce-scene-render-data {:scene scene :selection selection :hidden-renderable-tags #{} :hidden-node-outline-key-paths #{} :local-camera camera})
        aux-render-data (scene/produce-aux-render-data {:aux-renderables aux-renderables :internal-renderables {} :hidden-renderable-tags []})]
    (scene/merge-render-datas aux-render-data {} scene-render-data)))

(deftest produce-render-data-test
  (let [passes [pass/transparent pass/selection pass/outline]
        camera (camera/make-camera)
        scene {:node-id :scene-node-id
               :node-outline-key "scene-node-outline-key"
               :renderable {:render-fn :scene-render-fn
                            :passes passes}
               :children [{:node-id :scene-node-id
                           :node-outline-key "scene-node-outline-key"
                           :renderable {:render-fn :scene-render-fn-2
                                        :passes passes}}
                          {:node-id :tree-node-id
                           :node-outline-key "tree-node-outline-key"
                           :renderable {:render-fn :tree-render-fn
                                        :passes passes}
                           :children [{:node-id :apple-node-id
                                       :node-outline-key "apple-node-outline-key"
                                       :renderable {:render-fn :apple-render-fn
                                                    :passes passes}
                                       :children [{:node-id :apple-node-id
                                                   :node-outline-key "apple-node-outline-key"
                                                   :renderable {:render-fn :apple-render-fn-2
                                                                :passes passes}}]}]}
                          {:node-id :house-node-id
                           :node-outline-key "house-node-outline-key"
                           :renderable {:render-fn :house-render-fn
                                        :passes passes}
                           :children [{:node-id :door-node-id
                                       :node-outline-key "door-node-outline-key"
                                       :renderable {:render-fn :door-render-fn
                                                    :passes passes}
                                       :children [{:node-id :door-handle-node-id
                                                   :node-outline-key "door-handle-node-outline-key"
                                                   :renderable {:render-fn :door-handle-render-fn
                                                                :passes passes}}]}]}
                          {:node-id :well-node-id
                           :node-outline-key "well-node-outline-key"
                           :renderable {:render-fn :well-render-fn
                                        :passes passes}
                           :children [{:node-id :rope-node-id
                                       :node-outline-key "rope-node-outline-key"
                                       :picking-id :dont-care
                                       :picking-node-id :well-node-id
                                       :renderable {:render-fn :rope-render-fn
                                                    :passes passes}
                                       :children [{:node-id :bucket-node-id
                                                   :node-outline-key "bucket-node-outline-key"
                                                   :picking-id :dont-care
                                                   :picking-node-id :well-node-id
                                                   :renderable {:render-fn :bucket-render-fn
                                                                :passes passes}}]}]}]}]
    (testing "Output is well-formed"
      (let [render-data (produce-render-data scene [] [] camera)]
        (is (= [:renderables :selected-renderables] (keys render-data)))
        (is (every? render-pass? (keys (:renderables render-data))))
        (is (every? output-renderable-vector? (vals (:renderables render-data))))
        (is (output-renderable-vector? (:selected-renderables render-data)))))

    (testing "Aux renderables are included unaltered"
      (let [background-renderable {:batch-key [false 0 0] :render-fn :background-render-fn}
            aux-renderables [{pass/background [background-renderable]}]
            render-data (produce-render-data scene [] aux-renderables camera)
            background-renderables (-> render-data :renderables (get pass/background))]
        (is (some? (some #(= background-renderable %) background-renderables)))))

    (testing "Node paths are relative to scene"
      (let [render-data (produce-render-data scene [] [] camera)
            selection-renderables (-> render-data :renderables (get pass/selection))]
        (are [render-fn node-id-path]
          (= [node-id-path] (into []
                                  (comp (filter (fn [renderable]
                                                  (= render-fn (:render-fn renderable))))
                                        (map :node-id-path))
                                  selection-renderables))
          :scene-render-fn       []
          :scene-render-fn-2     []
          :tree-render-fn        [:tree-node-id]
          :apple-render-fn       [:tree-node-id :apple-node-id]
          :apple-render-fn-2     [:tree-node-id :apple-node-id]
          :house-render-fn       [:house-node-id]
          :door-render-fn        [:house-node-id :door-node-id]
          :door-handle-render-fn [:house-node-id :door-node-id :door-handle-node-id])))

    (testing "Picking node ids are assigned correctly"
      (let [render-data (produce-render-data scene [] [] camera)
            selection-renderables (-> render-data :renderables (get pass/selection))
            picking-node-ids-by-node-id (into {}
                                              (map (fn [[node-id renderables]]
                                                     [node-id (mapv :picking-node-id renderables)]))
                                              (group-by :node-id selection-renderables))]
        (are [node-id picking-node-ids]
          (= picking-node-ids (get picking-node-ids-by-node-id node-id ::missing))

          :scene-node-id       [nil nil]
          :tree-node-id        [:tree-node-id]
          :apple-node-id       [:apple-node-id :apple-node-id]
          :house-node-id       [:house-node-id]
          :door-node-id        [:door-node-id]
          :door-handle-node-id [:door-handle-node-id]
          :well-node-id        [:well-node-id]
          :rope-node-id        [:well-node-id]
          :bucket-node-id      [:well-node-id])))

    (testing "Node key paths are assigned correctly"
      (let [render-data (produce-render-data scene [] [] camera)
            selection-renderables (-> render-data :renderables (get pass/selection))
            node-outline-key-paths-by-node-id (into {}
                                                    (map (fn [[node-id renderables]]
                                                           [node-id (mapv :node-outline-key-path renderables)]))
                                                    (group-by :node-id selection-renderables))]
        (are [node-id node-outline-key-paths]
          (= node-outline-key-paths (get node-outline-key-paths-by-node-id node-id ::missing))

          :scene-node-id       [[:scene-node-id]
                                [:scene-node-id]]
          :tree-node-id        [[:scene-node-id "tree-node-outline-key"]]
          :apple-node-id       [[:scene-node-id "tree-node-outline-key" "apple-node-outline-key"]
                                [:scene-node-id "tree-node-outline-key" "apple-node-outline-key"]]
          :house-node-id       [[:scene-node-id "house-node-outline-key"]]
          :door-node-id        [[:scene-node-id "house-node-outline-key" "door-node-outline-key"]]
          :door-handle-node-id [[:scene-node-id "house-node-outline-key" "door-node-outline-key" "door-handle-node-outline-key"]]
          :well-node-id        [[:scene-node-id "well-node-outline-key"]]
          :rope-node-id        [[:scene-node-id "well-node-outline-key" "rope-node-outline-key"]]
          :bucket-node-id      [[:scene-node-id "well-node-outline-key" "rope-node-outline-key" "bucket-node-outline-key"]])))

    (testing "Selection"
      (are [selection appears-selected]
        (let [render-data (produce-render-data scene selection [] camera)
              outline-renderables (-> render-data :renderables (get pass/outline))
              selected-renderables (:selected-renderables render-data)]
          (is (= selection (mapv :node-id selected-renderables)))
          (is (= appears-selected (mapv :node-id (filter :selected outline-renderables)))))

        []
        []

        [:apple-node-id]
        [:apple-node-id :apple-node-id]

        [:tree-node-id]
        [:apple-node-id :apple-node-id :tree-node-id]

        [:door-node-id]
        [:door-handle-node-id :door-node-id]

        [:house-node-id]
        [:door-node-id :door-handle-node-id :house-node-id]

        [:house-node-id :door-handle-node-id]
        [:door-node-id :house-node-id :door-handle-node-id]

        [:bucket-node-id]
        [:bucket-node-id]

        [:rope-node-id]
        [:bucket-node-id :rope-node-id]

        [:well-node-id]
        [:rope-node-id :bucket-node-id :well-node-id]

        [:well-node-id :rope-node-id]
        [:bucket-node-id :well-node-id :rope-node-id]))

    (testing "Selected renderables are ordered"
      (are [selection]
        (let [selected-renderables (:selected-renderables (produce-render-data scene selection [] camera))]
          (is (= selection (mapv :node-id selected-renderables))))
        [:house-node-id :door-node-id :door-handle-node-id]
        [:door-handle-node-id :house-node-id :door-node-id]
        [:door-node-id :door-handle-node-id :house-node-id]
        [:door-handle-node-id :door-node-id :house-node-id]
        [:house-node-id :door-handle-node-id :door-node-id]
        [:door-node-id :house-node-id :door-handle-node-id]))))
