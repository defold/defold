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

(ns integration.sprite-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.buffers :as buffers]
            [editor.camera :as camera]
            [editor.defold-project :as project]
            [editor.game-object-non-editable :as game-object-non-editable]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.texture :as texture]
            [editor.math :as math]
            [editor.pose :as pose]
            [editor.scene :as scene]
            [editor.scene-cache :as scene-cache]
            [editor.scene-picking :as scene-picking]
            [editor.shaders :as shaders]
            [editor.sprite :as sprite]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.gl-support :as gl-support])
  (:import [com.jogamp.opengl DebugGL3 GL3]
           [editor.types Region]
           [java.awt.image BufferedImage]
           [java.nio IntBuffer]))

(deftest replacing-sprite-image-replaces-dep-build-targets
  (test-util/with-loaded-project
    (let [sprite-id
          (project/get-resource-node project "/logic/session/pow.sprite")

          old-texture-binding-info
          (first (g/node-value sprite-id :texture-binding-infos))

          old-texture-binding-node-id (:_node-id old-texture-binding-info)
          old-image (:texture old-texture-binding-info)
          old-default-animation (g/node-value sprite-id :default-animation)
          _ (g/set-property! sprite-id :default-animation "test")

          old-build-resources
          (mapv :resource (test-util/resolve-build-dependencies sprite-id project))]
      (g/transact
        [(g/set-property old-texture-binding-node-id :texture (workspace/find-resource workspace "/switcher/switcher.atlas"))
         (g/set-property sprite-id :default-animation "blue_candy")])
      (is (= (count old-build-resources) (count (mapv :resource (test-util/resolve-build-dependencies sprite-id project)))))
      (is (not= (set old-build-resources) (set (mapv :resource (test-util/resolve-build-dependencies sprite-id project)))))
      (g/transact
        [(g/set-property old-texture-binding-node-id :texture old-image)
         (g/set-property sprite-id :default-animation "test")])
      (is (= (count old-build-resources) (count (mapv :resource (test-util/resolve-build-dependencies sprite-id project)))))
      (is (= (set old-build-resources) (set (mapv :resource (test-util/resolve-build-dependencies sprite-id project)))))
      (g/set-property! sprite-id :default-animation old-default-animation)
      nil)))

(deftest sprite-validation
  (test-util/with-loaded-project
    (let [node-id (project/get-resource-node project "/sprite/atlas.sprite")]
      (testing "unknown atlas"
        (test-util/with-prop [node-id :__sampler__texture_sampler__0 (workspace/resolve-workspace-resource workspace "/graphics/unknown_atlas.atlas")]
          (is (g/error? (test-util/prop-error node-id :__sampler__texture_sampler__0)))))
      (testing "invalid atlas"
        (test-util/with-prop [node-id :__sampler__texture_sampler__0 (workspace/resolve-workspace-resource workspace "/graphics/img_not_found.atlas")]
          (is (g/error? (test-util/prop-error node-id :__sampler__texture_sampler__0))))))))

(deftest sprite-scene
  (test-util/with-loaded-project
    (let [node-id (project/get-resource-node project "/sprite/atlas.sprite")]
      (test-util/test-uses-assigned-material workspace project node-id
                                             :material
                                             [:renderable :user-data :shader]
                                             [:renderable :user-data :scene-infos 0 :gpu-texture]))))

;; Instances of one sprite can share a selection batch, but a different
;; primary texture must start a new batch for the alpha test.
(deftest sprite-selection-batch-key-test
  (test-util/with-loaded-project
    (let [sprite-scene
          (fn sprite-scene [path]
            (g/valid-node-value (test-util/resource-node project path) :scene))

          shared-sprite (sprite-scene "/sprite/atlas.sprite")

          world-scene
          (scene/produce-world-space-scene
            {:scene {:node-id 0
                     :children [(scene/claim-scene shared-sprite 1 "first")
                                (scene/claim-scene shared-sprite 2 "second")
                                (sprite-scene "/sprite/small_atlas.sprite")]}})

          [first-sprite second-sprite other-sprite]
          (get-in world-scene [:renderables pass/selection])]
      (is (not= (:picking-id first-sprite) (:picking-id second-sprite)))
      (is (some? (:select-batch-key first-sprite)))
      (is (= (:select-batch-key first-sprite) (:select-batch-key second-sprite)))
      (is (some? (:select-batch-key other-sprite)))
      (is (not= (:select-batch-key first-sprite) (:select-batch-key other-sprite))))))

(when (gl/supported?)

  ;; Distinct sprites in a non-editable game object can share an updatable
  ;; node ID. Each must display its own frame when the shared index advances.
  (deftest shared-sprite-playback-test
    (ui/run-now
      (let [make-page
            (fn make-page [rgba]
              (let [pixels (byte-array rgba)
                    data (buffers/wrap-byte-array pixels :byte-order/native)]
                (texture/make-texture-request-data data 0 :rgba 1 1 false)))

            gpu-texture
            (texture/make-gpu-texture
              ::animation-pages
              (mapv make-page [[-1 0 0 -1] [0 -1 0 -1] [0 0 -1 -1]])
              (vector-of :int 0 1 2)
              {:min-filter gl/nearest :mag-filter gl/nearest})

            make-frame
            (fn make-frame [page-index]
              {:width 1.0
               :height 1.0
               :page-index page-index
               :tex-coords [[0.0 0.0] [0.0 1.0] [1.0 1.0] [1.0 0.0]]})

            make-sprite
            (fn make-sprite [node-id pages]
              (sprite/produce-scene
                {:_node-id node-id
                 :size-mode :size-mode-auto
                 :size [1.0 1.0 0.0]
                 :material-shader shaders/basic-texture-paged-world-space
                 :blend-mode :blend-mode-alpha
                 :scene-infos [{:gpu-texture gpu-texture
                                :sampler "texture_sampler"
                                :animation {:fps 1
                                            :playback :playback-loop-forward
                                            :frames (mapv make-frame pages)}}]}))

            game-object
            (game-object-non-editable/produce-scene
              {:_node-id 3
               :prototype-desc
               {:components [{:id "left" :component "/left.sprite" :position [-0.5 0.0 0.0]}
                             {:id "right" :component "/right.sprite" :position [0.5 0.0 0.0]}]}

               :embedded-component-resource-data->scene-index {}
               :embedded-component-scenes []
               :referenced-component-proj-path->scene-index {"/left.sprite" 0 "/right.sprite" 1}
               :referenced-component-scenes [(make-sprite 1 [0 1 2]) (make-sprite 2 [0 2])]})

            world-scene (scene/produce-world-space-scene {:scene game-object})
            sprites (get-in world-scene [:renderables pass/transparent])

            {:keys [node-id initial-state update-fn]}
            (:updatable (first sprites))

            second-state (update-fn initial-state {:dt 1.0})
            third-state (update-fn second-state {:dt 1.0})
            viewport (Region. 0 16 0 16)

            camera
            (camera/make-camera :orthographic identity {:fov-x 2.0 :fov-y 2.0})

            render-args
            (scene/pass-render-args viewport camera pass/transparent)

            drawable (gl/offscreen-drawable 16 16)

            frame-colors
            (fn frame-colors [state]
              (let [^BufferedImage image
                    (scene/produce-frame
                      {:drawable drawable
                       :viewport viewport
                       :all-renderables {pass/transparent sprites}
                       :pass->render-args {pass/transparent render-args}
                       :updatable-states {node-id state}})]
                (mapv #(bit-and 0xffffff (.getRGB image (int %) 8)) [4 12])))]
        (try
          (.display drawable)
          (is (= [3 3] (mapv (comp :node-id :updatable) sprites)))
          (is (= [0xff0000 0xff0000] (frame-colors initial-state)))
          (is (= [0x00ff00 0x0000ff] (frame-colors second-state)))
          (testing "a shared frame outside the shorter animation uses its first frame"
            (is (= [0x0000ff 0xff0000] (frame-colors third-state))))
          (finally
            (gl/with-drawable-as-current drawable
              (scene-cache/drop-context! gl))
            (.destroy drawable))))))

  ;; Draw textureless sprites together, then overlapping sprites from two
  ;; atlas pages in a second draw. Transparent pixels must pick through to
  ;; the sprite behind them.
  (deftest batched-sprite-picking-test
    (ui/run-now
      (gl-support/with-offscreen-gl
        (let [draws (volatile! [])

              traced-gl
              (proxy [DebugGL3] [gl]
                (glDrawArrays [mode start count]
                  (vswap! draws conj [mode start count])
                  (.glDrawArrays gl (int mode) (int start) (int count))))

              make-page
              (fn make-page [right-alpha]
                (let [pixels (byte-array [0 0 0 -1 0 0 0 right-alpha])
                      data (buffers/wrap-byte-array pixels :byte-order/native)]
                  (texture/make-texture-request-data data 0 :rgba 2 1 false)))

              gpu-texture
              (texture/make-gpu-texture
                ::paged-texture
                [(make-page -1) (make-page 0)]
                (vector-of :int 0 1)
                {:min-filter gl/nearest :mag-filter gl/nearest})

              make-sprite
              (fn make-sprite [node-id x page-index]
                (let [height (if (nil? page-index) 2.0 1.0)

                      frame
                      {:width 1.0
                       :height height
                       :page-index page-index
                       :tex-coords [[0.0 0.0] [0.0 1.0] [1.0 1.0] [1.0 0.0]]}

                      scene-infos
                      (if (nil? page-index)
                        []
                        [{:gpu-texture gpu-texture :animation {:frames [frame]}}])

                      sprite-scene
                      (sprite/produce-scene
                        {:_node-id node-id
                         :size-mode :size-mode-auto
                         :size [1.0 height 0.0]
                         :scene-infos scene-infos})]
                  (assoc sprite-scene :pose (pose/translation-pose x 0.0 0.0))))

              scene-render-data
              (scene/produce-scene-render-data
                {:local-camera (camera/make-camera :orthographic)
                 :scene {:node-id 0
                         :children [(make-sprite 1 -0.5 nil)
                                    (make-sprite 2 0.5 nil)
                                    (make-sprite 3 -0.5 0)
                                    {:node-id 6 :renderable {:passes [pass/selection]}}
                                    (make-sprite 4 0.5 0)
                                    (make-sprite 5 0.0 1)]}})

              renderables
              (get-in (scene/merge-render-datas {} {} scene-render-data)
                      [:renderables pass/selection])

              [back-left-id back-right-id left-id right-id front-id]
              (mapv :picking-id renderables)

              render-args
              {:pass pass/selection
               :view math/identity-mat4
               :projection math/identity-mat4
               :texture math/identity-mat4}

              read-id
              (fn read-id [x y]
                (let [pixel (IntBuffer/allocate 1)]
                  (.glReadPixels gl (int x) (int y) 1 1 GL3/GL_BGRA GL3/GL_UNSIGNED_BYTE pixel)
                  (scene-picking/argb->picking-id (.get pixel 0))))]
          (.glViewport gl 0 0 16 16)
          (.glDisable gl GL3/GL_DITHER)
          (gl/gl-clear gl 0.0 0.0 0.0 1.0)
          (pass/prepare-gl pass/selection gl)
          (try
            (is (= 6 (count (get-in scene-render-data [:renderables pass/selection]))))
            (is (= [[0 2] [2 5]]
                   (scene/batch-render traced-gl render-args renderables :select-batch-key)))
            (is (= [[GL3/GL_TRIANGLES 0 12] [GL3/GL_TRIANGLES 0 18]] @draws))
            (is (= [back-left-id back-right-id] [(read-id 2 1) (read-id 14 1)]))
            (is (= [left-id front-id right-id right-id]
                   (mapv #(read-id % 8) [2 6 10 14])))
            (is (= GL3/GL_NO_ERROR (.glGetError gl)))
            (finally
              (scene-cache/drop-context! traced-gl))))))))

(deftest multi-textures
  (test-util/with-loaded-project
    (let [sprite
          (project/get-resource-node project "/sprite/multi_texture.sprite")]
      (test-util/with-prop [sprite :material (workspace/find-resource workspace "/sprite/multi_texture.material")]
        (test-util/with-prop [sprite :__sampler__texture_diffuse__0 (workspace/find-resource workspace "/switcher/switcher.atlas")]
          (test-util/with-prop [sprite :__sampler__texture_normal__0 (workspace/find-resource workspace "/switcher/switcher.atlas")]
            (test-util/with-prop [sprite :default-animation "bomb"]
              (is (not (g/error? (g/node-value sprite :build-targets))))
              (is (not (g/error? (g/node-value sprite :scene)))))))))))

;; A missing secondary frame should zero only that sampler's UVs.
(deftest missing-secondary-animation-frame
  (test-util/with-scratch-project "test/resources/test_project"
    (doseq [[atlas-path images]
            [["/sprite/diffuse.atlas" ["/graphics/ball.png" "/graphics/pow.png" "/graphics/block.png"]]
             ["/sprite/normal.atlas" ["/graphics/ball.png" "/graphics/pow.png"]]]]
      (test-util/make-resource!
        workspace
        atlas-path
        {:animations [{:id "walk"
                       :fps 1
                       :playback :playback-loop-forward
                       :images (mapv #(hash-map :image %) images)}]}))
    (test-util/make-resource!
      workspace
      "/sprite/walk.sprite"
      {:default-animation "walk"
       :material "/sprite/multi_texture.material"
       :textures [{:sampler "texture_diffuse" :texture "/sprite/diffuse.atlas"}
                  {:sampler "texture_normal" :texture "/sprite/normal.atlas"}]})
    (workspace/resource-sync! workspace)
    (let [sprite (test-util/resource-node project "/sprite/walk.sprite")]
      (is (nil? (test-util/prop-error sprite :__sampler__texture_normal__0)))
      (is (not (g/error? (g/node-value sprite :build-targets))))

      (let [scene (g/node-value sprite :scene)
            {:keys [initial-state update-fn]} (:updatable scene)

            first-frame
            (get-in scene [:renderable :user-data :initial-frame-data])

            second-state (update-fn initial-state {:dt 1.0})
            third-state (update-fn second-state {:dt 1.0})

            normal-atlas
            (test-util/resource-node project "/sprite/normal.atlas")

            normal-frames
            (get-in (g/node-value normal-atlas :anim-data) ["walk" :frames])]
        (testing "both samplers use all four UV corners for the shared image"
          (is (= [4 4]
                 (mapv (comp count set :uv-data) (:texcoord-datas first-frame)))))

        (testing "the second frame uses pow from the normal atlas"
          (is (= (set (:tex-coords (normal-frames 1)))
                 (set (get-in second-state [:frame-data :texcoord-datas 1 :uv-data])))))

        (testing "only the secondary sampler has zero UVs for the missing block image"
          (is (= 4
                 (count (set (get-in third-state [:frame-data :texcoord-datas 0 :uv-data])))))
          (is (= (vec (repeat 6 [0.0 0.0]))
                 (get-in third-state [:frame-data :texcoord-datas 1 :uv-data])))))

      (testing "omitting the entire animation still fails editor validation"
        (test-util/prop! sprite
                         :__sampler__texture_normal__0
                         (workspace/find-resource workspace "/graphics/atlas.atlas"))
        (is (g/error? (test-util/prop-error sprite :__sampler__texture_normal__0)))
        (is (g/error? (g/node-value sprite :build-targets)))))))
