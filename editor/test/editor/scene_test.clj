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

(ns editor.scene-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.camera :as camera]
            [editor.camera-editor :as camera-editor]
            [editor.defold-project :as project]
            [editor.geom :as geom]
            [editor.gl.pass :as pass]
            [editor.math :as math]
            [editor.outline :as outline]
            [editor.pose :as pose]
            [editor.scene :as scene]
            [support.test-support :refer [with-clean-system]]
            [util.coll :refer [pair]])
  (:import [com.jogamp.opengl GLAutoDrawable]
           [javax.vecmath Vector3d]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn- flatten-scene [scene preview-overrides]
  (scene/produce-world-space-scene {:scene scene :preview-overrides preview-overrides}))

(defn- scene-renderables-by-pass [scene local-camera]
  (-> {:scene scene
       :selection []
       :hidden-renderable-tags #{}
       :hidden-node-outline-key-paths #{}
       :local-camera local-camera}
      (scene/produce-scene-render-data)
      (:renderables)))

;; Referenced scenes group all viewport picks under the instance while retaining
;; ordinary descendant graph identities and their outline keys.
(deftest claim-scene-test
  (let [scene {:node-id :scene-node-id
               :children [{:node-id :scene-node-id
                           :children [{:node-id :scene-node-id}]}
                          {:node-id :tree-node-id
                           :node-outline-key "tree-node-outline-key"
                           :children [{:node-id :apple-node-id
                                       :node-outline-key "apple-node-outline-key"}]}
                          {:node-id :house-node-id
                           :node-outline-key "house-node-outline-key"
                           :children [{:node-id :door-node-id
                                       :node-outline-key "door-node-outline-key"
                                       :children [{:node-id :door-handle-node-id
                                                   :node-outline-key "door-handle-node-outline-key"}]}]}]}]
    (is (= {:node-id :new-node-id
            :picking-node-id :new-node-id
            :node-outline-key "new-node-outline-key"
            :children [{:node-id :new-node-id
                        :picking-node-id :new-node-id
                        :node-outline-key "new-node-outline-key"
                        :children [{:node-id :new-node-id
                                    :picking-node-id :new-node-id
                                    :node-outline-key "new-node-outline-key"}]}
                       {:node-id :tree-node-id
                        :node-outline-key "tree-node-outline-key"
                        :picking-node-id :new-node-id
                        :children [{:node-id :apple-node-id
                                    :node-outline-key "apple-node-outline-key"
                                    :picking-node-id :new-node-id}]}
                       {:node-id :house-node-id
                        :node-outline-key "house-node-outline-key"
                        :picking-node-id :new-node-id
                        :children [{:node-id :door-node-id
                                    :node-outline-key "door-node-outline-key"
                                    :picking-node-id :new-node-id
                                    :children [{:node-id :door-handle-node-id
                                                :node-outline-key "door-handle-node-outline-key"
                                                :picking-node-id :new-node-id}]}]}]}
           (scene/claim-scene scene :new-node-id "new-node-outline-key")))))

;; Claiming a referenced scene preserves derived entry keys and rebases owners;
;; viewport picking remains grouped under the instance after nested claims.
(deftest claim-scene-with-derived-entries-test
  (let [source-selection (outline/->OutlineEntrySelection 1 ["bone"])
        foreign-selection (outline/->OutlineEntrySelection 3 ["slot"])
        source-scene {:node-id 1
                      :selection-id 1
                      :children [{:node-id 1
                                  :node-outline-key "bone"
                                  :selection-id source-selection
                                  :renderable {:passes [pass/transparent pass/outline pass/selection]}
                                  :children [{:node-id 1
                                              :renderable {:passes [pass/outline]}}]}
                                 {:node-id 3
                                  :node-outline-key "slot"
                                  :selection-id foreign-selection
                                  :renderable {:passes [pass/selection]}}]}]
    (doseq [claimed-scene [(scene/claim-scene source-scene 2 "component")
                           (scene/claim-scene (scene/claim-scene source-scene 4 "source") 2 "component")]]
      (let [claimed-selection (outline/->OutlineEntrySelection 2 ["bone"])
            render-data (scene/produce-scene-render-data
                          {:scene {:node-id 0 :children [claimed-scene]}
                           :selection [claimed-selection]
                           :hidden-renderable-tags #{}
                           :hidden-node-outline-key-paths #{}
                           :local-camera (camera/make-camera)})
            selected-renderable (first (:selected-renderables render-data))]
        (is (= 2 (:selection-id claimed-scene)))
        (is (= "component" (:node-outline-key claimed-scene)))
        (is (= "bone" (get-in claimed-scene [:children 0 :node-outline-key])))
        (is (= claimed-selection (:selection-id selected-renderable)))
        (is (= [0 "component" "bone"] (:node-outline-key-path selected-renderable)))
        (is (= [claimed-selection claimed-selection]
               (mapv :selection-id (get-in render-data [:renderables pass/outline]))))
        (is (= [2 2] (mapv :picking-node-id (get-in render-data [:renderables pass/selection]))))
        (is (= foreign-selection (get-in claimed-scene [:children 1 :selection-id])))))))

(deftest displayed-node-properties-test
  (let [selected-node-properties
        [{:node-id 1
          :properties {:position {:value [0.0 0.0 0.0]
                                  :original-value [9.0 9.0 9.0]}
                       :rotation {:value [0.0 0.0 0.0 1.0]}}}
         {:node-id 2
          :properties {:position {:value [10.0 0.0 0.0]}
                       :scale {:value [1.0 1.0 1.0]}}}]]

    (testing "Overlays preview values onto matching node-id/property pairs."
      (is (= [{:node-id 1
               :properties {:position {:value [1.0 2.0 3.0]
                                       :original-value [9.0 9.0 9.0]}
                            :rotation {:value [0.0 0.0 0.0 1.0]}}}
              {:node-id 2
               :properties {:position {:value [20.0 0.0 0.0]}
                            :scale {:value [3.0 3.0 3.0]}}}]
             (scene/displayed-node-properties
               selected-node-properties
               {1 {:position [1.0 2.0 3.0]}
                2 {:position [20.0 0.0 0.0]
                   :scale [3.0 3.0 3.0]}}))))

    (testing "Ignores unmatched preview entries."
      (is (= selected-node-properties
             (scene/displayed-node-properties
               selected-node-properties
               {3 {:position [1.0 2.0 3.0]}
                1 {:scale [2.0 2.0 2.0]}}))))

    (testing "Returns the original input when there are no preview overrides."
      (is (identical? selected-node-properties
                      (scene/displayed-node-properties
                        selected-node-properties
                        nil)))
      (is (identical? selected-node-properties
                      (scene/displayed-node-properties
                        selected-node-properties
                        {}))))))

(deftest flatten-scene-preview-overrides-test
  (let [scene {:node-id :root
               :children [{:node-id :child
                           :pose (pose/translation-pose 1.0 2.0 3.0)
                           :aabb (geom/coords->aabb [10.0 10.0 10.0] [100.0 100.0 100.0])}]}]

    (testing "Without preview overrides."
      (let [flattened-scene (flatten-scene scene nil)]
        (is (= (geom/coords->aabb [11.0 12.0 13.0] [101.0 102.0 103.0])
               (:scene-aabb flattened-scene)))))

    (testing "With preview overrides."
      (let [preview-overrides {:child {:position [2.0 3.0 4.0]}}
            flattened-scene (flatten-scene scene preview-overrides)]
        (is (= (geom/coords->aabb [12.0 13.0 14.0] [102.0 103.0 104.0])
               (:scene-aabb flattened-scene)))))))

(deftest flatten-scene-preview-fn-test
  (let [aabb (geom/coords->aabb [100.0 100.0 100.0] [200.0 200.0 200.0])
        visibility-aabb (geom/coords->aabb [-1.0 -2.0 -3.0] [4.0 5.0 6.0])
        preview-aabb (geom/coords->aabb [-10.0 -20.0 -30.0] [40.0 50.0 60.0])
        preview-args-atom (atom nil)
        preview-fn (fn preview-fn [visibility-aabb user-data prop-kw->override-value]
                     (reset! preview-args-atom [visibility-aabb user-data prop-kw->override-value])
                     (pair preview-aabb
                           (merge user-data prop-kw->override-value)))
        renderable-user-data {:user-data-key :user-data-value}
        scene {:node-id :root
               :children [{:node-id :child
                           :aabb aabb
                           :visibility-aabb visibility-aabb
                           :renderable {:passes [pass/transparent]
                                        :preview-fn preview-fn
                                        :user-data renderable-user-data}}]}
        preview-position [2.0 3.0 4.0]
        preview-translation (doto (Vector3d.) (math/clj->vecmath preview-position))
        preview-transform-matrix (pose/matrix (pose/translation-pose 2.0 3.0 4.0))
        preview-aabb-transformed (geom/aabb-transform preview-aabb preview-transform-matrix)
        preview-overrides {:child {:position preview-position
                                   :custom :custom-value}}
        flattened-scene (flatten-scene scene preview-overrides)
        renderables-by-pass (:renderables flattened-scene)
        flattened-child-renderable (get-in renderables-by-pass [pass/transparent 0])]
    (is (= [visibility-aabb renderable-user-data {:custom :custom-value}]
           @preview-args-atom))
    (is (= :child
           (:node-id flattened-child-renderable)))
    (is (= preview-translation
           (:world-translation flattened-child-renderable)))
    (is (= preview-translation
           (math/translation (:world-transform flattened-child-renderable))))
    (is (= preview-aabb-transformed
           (:scene-aabb flattened-scene)))
    (is (= {:user-data-key :user-data-value
            :custom :custom-value}
           (:user-data flattened-child-renderable)))))

(deftest flatten-scene-preview-overrides-same-node-id-test
  (let [preview-fn-overrides-atom (atom [])

        preview-fn
        (fn preview-fn [visibility-aabb user-data prop-kw->override-value]
          (swap! preview-fn-overrides-atom conj prop-kw->override-value)
          [visibility-aabb user-data])

        scene
        {:node-id 0
         :renderable {:passes [pass/transparent]}
         :children [{:node-id 1
                     :renderable {:passes [pass/transparent]}
                     :children [{:node-id 1
                                 :renderable {:passes [pass/transparent]
                                              :preview-fn preview-fn}}]}]}

        preview-overrides
        {1 {:position [1.0 2.0 3.0]
            :custom :value}}

        renderables-by-pass (:renderables (flatten-scene scene preview-overrides))
        [_ parent-renderable child-renderable] (get renderables-by-pass pass/transparent)]

    (testing "Transform preview overrides are only applied once for repeated node ids."
      (is (= (Vector3d. 1.0 2.0 3.0) (:world-translation parent-renderable)))
      (is (= (Vector3d. 1.0 2.0 3.0) (:world-translation child-renderable))))

    (testing "Child :preview-fn still receives non-transform overrides."
      (is (= [{:custom :value}] @preview-fn-overrides-atom)))))

(deftest flatten-scene-preserves-negative-scale-test
  (let [local-pose (pose/make [1.0 2.0 3.0]
                              pose/default-rotation
                              [-2.0 3.0 -4.0])
        scene {:node-id :root
               :children [{:node-id :child
                           :pose local-pose
                           :renderable {:passes [pass/transparent]}}]}
        renderable (get-in (flatten-scene scene nil) [:renderables pass/transparent 0])]
    (is (= (Vector3d. 1.0 2.0 3.0) (:world-translation renderable)))
    (is (= (Vector3d. -2.0 3.0 -4.0) (:world-scale renderable)))
    (is (= (pose/matrix local-pose) (:world-transform renderable)))
    (is (not (contains? renderable :pose)))
    (is (not (contains? renderable :transform)))))

(deftest flatten-scene-rejects-transform-test
  (let [scene {:node-id :root
               :children [{:node-id :child
                           :transform math/identity-mat4}]}]
    (is (thrown-with-msg? clojure.lang.ExceptionInfo
                          #"Scene maps must use :pose instead of :transform"
                          (flatten-scene scene nil)))))

(deftest renderables-sort-back-to-front-test
  (let [camera (camera/make-camera)
        scene {:node-id :root
               :children [{:node-id :near
                           :pose (pose/translation-pose 0.0 0.0 -1.0)
                           :renderable {:passes [pass/transparent]}}
                          {:node-id :far
                           :pose (pose/translation-pose 0.0 0.0 -100.0)
                           :renderable {:passes [pass/transparent]}}]}
        renderables-by-pass (scene-renderables-by-pass scene camera)]
    (is (= [:far :near]
           (->> (get renderables-by-pass pass/transparent)
                (scene/render-sort)
                (mapv :node-id))))))

;; Equal keys share an instance across the scene. Distinct keys and unbatchable
;; draws retain their batch boundaries.
(deftest shared-scene-batch-keys-test
  (let [batch-keys
        (mapv #(when % {:material % :textures [:atlas]}) [:a :a nil nil :b :a])

        scene
        {:node-id :root
         :children (mapv (fn [node-id batch-key]
                           {:node-id node-id
                            :renderable {:passes [pass/transparent]
                                         :batch-key batch-key}})
                         (range (count batch-keys))
                         batch-keys)}

        renderables
        (get-in (flatten-scene scene nil) [:renderables pass/transparent])

        shared-keys (mapv :batch-key renderables)]
    (is (not (identical? (batch-keys 0) (batch-keys 1))))
    (is (= batch-keys shared-keys))
    (is (identical? (shared-keys 0) (shared-keys 1)))
    (is (identical? (shared-keys 0) (shared-keys 5)))
    (is (= [[0 2] [2 3] [3 4] [4 5] [5 6]]
           (scene/batch-render nil {} renderables :batch-key)))))

;; Flattening shares equal compound selection keys but leaves scalar keys alone.
(deftest scene-selection-batch-keys-test
  (let [batch-keys [(String. "shared") (String. "shared")]

        children
        (mapv (fn [node-id batch-key]
                {:node-id node-id
                 :renderable {:passes [pass/selection]
                              :batch-key batch-key
                              :select-batch-key [:texture batch-key]}})
              [1 2]
              batch-keys)

        scene {:node-id 3 :children children}

        [first-renderable second-renderable :as renderables]
        (get-in (flatten-scene scene nil) [:renderables pass/selection])]
    (is (identical? (batch-keys 0) (:batch-key first-renderable)))
    (is (identical? (batch-keys 1) (:batch-key second-renderable)))
    (is (= [:texture "shared"] (:select-batch-key first-renderable)))
    (is (identical? (:select-batch-key first-renderable)
                    (:select-batch-key second-renderable)))
    (is (= [[0 2]]
           (scene/batch-render nil {} renderables :select-batch-key)))))

;; A shared draw batch key must not merge instances in the selection pass
;; when their renderer omits the selection batch key.
(deftest claimed-scene-selection-batches-test
  (let [source
        {:node-id 1
         :renderable {:passes [pass/selection]
                      :batch-key 1}}

        scene
        {:node-id 2
         :children [(scene/claim-scene source 3 "first")
                    (scene/claim-scene source 4 "second")]}

        renderables
        (get-in (flatten-scene scene nil) [:renderables pass/selection])]
    (is (= [3 4] (mapv :picking-node-id renderables)))
    (is (= [[0 1] [1 2]]
           (scene/batch-render nil {} renderables :select-batch-key)))))

;; Checks stable draw order for tied and missing keys when sorting a mixed pass.
(deftest render-sort-stable-test
  (let [renderables
        [{:node-id :back :render-key [false -1.0 0]}
         {:node-id :first-unkeyed}
         {:node-id :first-tied :render-key [false 0.0 1]}
         {:node-id :second-unkeyed}
         {:node-id :second-tied :render-key [false 0.0 1]}]]
    (is (= [:first-unkeyed :second-unkeyed :back :first-tied :second-tied]
           (mapv :node-id (scene/render-sort renderables))))))

;; Checks that a visible scene survives LRU pressure and releases its retained
;; world data when the view is suspended or deleted.
(deftest retain-visible-world-space-scene-test
  ;; The with-clean-system lint hook evaluates its configuration as a test form.
  #_{:clj-kondo/ignore [:missing-test-assertion]}
  (with-clean-system {:cache-size 1 :cache-retain? project/cache-retain?}
    (let [view (g/make-node! scene/SceneView)
          other-view (g/make-node! scene/SceneView)
          endpoint (g/endpoint view :world-space-scene)
          drawable (reify GLAutoDrawable)]
      (g/node-value view :world-space-scene)
      (g/set-property! view :drawable drawable)
      (is (not (contains? (g/cache) endpoint)))
      (let [world (g/node-value view :world-space-scene)]
        (g/node-value other-view :world-space-scene)
        (is (identical? world (get (g/cache) endpoint))))
      (g/set-property! view :drawable nil)
      (is (not (contains? (g/cache) endpoint)))
      (g/node-value view :world-space-scene)
      (g/node-value other-view :world-space-scene)
      (is (not (contains? (g/cache) endpoint)))
      (g/set-property! view :drawable drawable)
      (g/node-value view :world-space-scene)
      (g/delete-node! view)
      (is (not (contains? (g/cache) endpoint))))))

(g/defnode OverlaySceneSource
  (property scene-value g/Any)
  (output scene g/Any :cached (g/fnk [scene-value] scene-value)))

;; Checks that changes to the root info text, custom overlay, and error reach
;; the view, and that cursor changes reuse the cached overlay data.
(deftest scene-overlay-data-test
  (with-clean-system
    (let [source (g/make-node! OverlaySceneSource)
          view (g/make-node! scene/SceneView)
          overlay {:visible false}
          error :scene-error]
      (g/transact (g/connect source :scene view :scene))
      (g/set-property! source :scene-value {:info-text "Preview"})
      (is (= "Preview" (g/node-value view :info-text)))
      (is (= "Preview"
             (get-in (g/node-value view :overlay-anchor-pane-props) [:children 0 :text])))

      (g/set-property! source
        :scene-value
        {:info-text "Custom"
         :overlay-anchor-pane-props overlay})
      (is (= "Custom" (g/node-value view :info-text)))
      (is (= overlay (g/node-value view :overlay-anchor-pane-props)))
      (let [source-scene (g/endpoint source :scene)]
        (is (contains? (g/cache) source-scene))
        (g/clear-system-cache! g/*the-system* source)
        (g/set-property! view :cursor-pos [100.0 200.0])
        (is (= overlay (g/node-value view :overlay-anchor-pane-props)))
        (is (not (contains? (g/cache) source-scene))))

      (g/set-property! source
        :scene-value
        {:overlay-anchor-pane-props overlay
         :error error})
      (is (= error
             (get-in (g/node-value view :overlay-anchor-pane-props) [:children 0 :error]))))))

;; Checks that rotating a cached scene reverses depth order while preserving
;; world transforms, indexed topmost draws, and the selected outline priority.
(deftest project-world-space-scene-test
  (let [child
        (fn child [id z options]
          {:node-id id
           :pose (pose/translation-pose 0.0 0.0 z)
           :renderable (assoc options :passes [pass/transparent pass/outline pass/selection])})

        scene
        {:node-id :root
         :children [(child :near -1.0 {})
                    (child :far -10.0 {})
                    (child :last 0.0 {:topmost? true :index 2})
                    (child :first 0.0 {:topmost? true :index 1})]}

        world-space-scene
        (scene/produce-world-space-scene {:scene scene :selection [:near]})

        camera (camera/make-camera)

        project
        (fn project [camera]
          (scene/project-scene-render-data {:world-space-scene world-space-scene
                                            :local-camera camera}))

        front (project camera)

        back
        (project (assoc camera :rotation (math/euler->quat [0.0 180.0 0.0])))

        order
        (fn order [data pass]
          (mapv :node-id (scene/render-sort (get-in data [:renderables pass]))))]
    (is (= [:far :near :first :last] (order front pass/transparent)))
    (is (= [:near :far :first :last] (order back pass/transparent)))
    (is (= [:near :far :first :last] (order back pass/selection)))
    (is (= [:far :first :last :near] (order back pass/outline)))
    (is (= (get-in back [:renderables pass/selection 0])
           (first (:selected-renderables back))))
    (is (identical? (get-in front [:renderables pass/transparent 0 :world-transform])
                    (get-in back [:renderables pass/transparent 0 :world-transform])))))

(deftest invalid-fixed-orthographic-camera-inset-test
  (let [renderable {:node-id :camera
                    :node-id-path [:camera]
                    :selected :self-selected
                    :tags #{:camera}
                    :user-data {:is-orthographic true
                                :orthographic-mode :ortho-mode-fixed
                                :orthographic-zoom 0.0
                                :display-width 1920.0
                                :display-height 1080.0}}
        scene-render-data {:renderables {pass/selection [renderable]}}]
    (is (false? (#'scene/valid-camera-inset-orthographic-zoom? renderable)))
    (is (nil? (#'scene/make-camera-inset-render-data scene-render-data)))))

(deftest selected-renderables-include-selected-camera-selection-pass-test
  (let [local-camera (camera/make-camera)
        scene {:node-id :root
               :children [{:node-id :camera
                           :aabb geom/null-aabb
                           :renderable {:tags #{:camera}
                                        :user-data {:is-orthographic false}
                                        :select-batch-key :camera
                                        :passes [pass/outline pass/selection]}}]}]
    (testing "Camera renderable is selected when the camera node itself is selected"
      (let [scene-render-data (scene/produce-scene-render-data {:scene scene
                                                                :selection [:camera]
                                                                :hidden-renderable-tags #{}
                                                                :hidden-node-outline-key-paths #{}
                                                                :local-camera local-camera})]
        (is (= [:camera]
               (mapv :node-id (:selected-renderables scene-render-data))))
        (is (= #{:camera}
               (-> scene-render-data
                   (#'scene/find-selected-camera-renderable)
                   :tags)))))
    (testing "Camera renderable is found when a parent node is selected"
      (let [deeper-scene {:node-id :root
                          :children [{:node-id :go
                                      :aabb geom/null-aabb
                                      :children [{:node-id :camera
                                                  :aabb geom/null-aabb
                                                  :renderable {:tags #{:camera}
                                                               :user-data {:is-orthographic false}
                                                               :select-batch-key :camera
                                                               :passes [pass/outline pass/selection]}}]}]}
            scene-render-data (scene/produce-scene-render-data {:scene deeper-scene
                                                                :selection [:go]
                                                                :hidden-renderable-tags #{}
                                                                :hidden-node-outline-key-paths #{}
                                                                :local-camera local-camera})]
        (is (= #{:camera}
               (-> scene-render-data
                   (#'scene/find-selected-camera-renderable)
                   :tags)))))))

(deftest camera-scene-includes-selection-pass-test
  (let [camera-scene (camera-editor/produce-camera-scene {:_node-id :camera
                                                          :fov 1.0
                                                          :aspect-ratio 1.7777777778
                                                          :auto-aspect-ratio false
                                                          :near-z 1.0
                                                          :far-z 1000.0
                                                          :orthographic-projection false
                                                          :orthographic-zoom 1.0
                                                          :orthographic-mode :ortho-mode-auto-fit
                                                          :project-display-width 1920.0
                                                          :project-display-height 1080.0
                                                          :project-render-clear-color [0.0 0.0 0.0 1.0]})]
    (is (= [pass/outline pass/selection]
           (get-in camera-scene [:children 0 :renderable :passes])))))
