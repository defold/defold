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

(ns integration.light-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.gl :as gl]
            [editor.gl.light :as light]
            [editor.gl.shader :as shader]
            [editor.scene-tools :as scene-tools]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.gl-support :as gl-support])
  (:import [com.jogamp.opengl GL3]
           [javax.vecmath Vector3d]))

(set! *warn-on-reflection* true)

;; Load the shipped glTF shader and check its private reflection atlas on GL3.
(deftest builtin-gltf-area-reflection-test
  (test-util/with-loaded-project "test/resources/empty_project"
    (gl-support/with-offscreen-gl
      (let [material
            (test-util/resource-node project "/builtins/materials/gltf.material")

            shader (g/node-value material :shader)
            samplers (g/node-value material :samplers)
            textures (zipmap (map :name samplers) (repeat nil))

            atlas
            (get (light/with-light-textures gl shader textures) "defold_ggx_ltc")

            value (int-array 1)]
        (is (= [5] (:texture-units atlas)))
        (gl/with-gl-bindings gl {} [shader atlas]
          (shader/set-samplers-by-name shader gl "defold_ggx_ltc" (:texture-units atlas))
          (is (= 5 (gl-support/sampler-unit gl "defold_ggx_ltc")))
          (doseq [[parameter expected] [[GL3/GL_TEXTURE_WIDTH 64]
                                        [GL3/GL_TEXTURE_HEIGHT 128]
                                        [GL3/GL_TEXTURE_INTERNAL_FORMAT GL3/GL_RGBA16F]]]
            (.glGetTexLevelParameteriv gl GL3/GL_TEXTURE_2D 0 (int parameter) value 0)
            (is (= expected (aget value 0))))
          (is (= GL3/GL_NO_ERROR (.glGetError gl))))))))

;; Verify that the lit-model preview links on GL3 and retains the light uniforms
;; used to supply area dimensions and orientation.
(deftest builtin-lit-model-preview-driver-test
  (test-util/with-loaded-project "test/resources/empty_project"
    (let [material
          (test-util/resource-node project "/builtins/materials/model_lit.material")

          request-data (g/node-value material :shader-request-data)
          drawable (gl/offscreen-drawable 16 16)]
      (is (= 8 (:preview-light-capacity request-data)))
      (is drawable "Expected an offscreen GL3 drawable.")
      (when drawable
        (try
          (is (true?
                (gl/with-drawable-as-current drawable
                  (let [{:keys [program uniform-infos]}
                        (#'shader/make-shader-program gl request-data)]
                    (try
                      (is (pos? program))
                      (doseq [uniform ["light_info"
                                       "lights[0].position"
                                       "lights[0].color"
                                       "lights[0].direction_range"
                                       "lights[0].params"]]
                        (is (contains? uniform-infos uniform) uniform))
                      true
                      (finally
                        (.glDeleteProgram ^GL3 gl (int program)))))))
              "The preview shader must compile and link on GL3.")
          (finally
            (.destroy drawable)))))))

;; Check defaults and saved dimensions and range after uniform scaling.
(deftest area-light-defaults-and-manipulation-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (test-util/write-file-resource! workspace "/test.area_light" {:data {}})
    (workspace/resource-sync! workspace)
    (let [node-id (test-util/resource-node project "/test.area_light")]
      (is (= {:data {"color" [1.0 1.0 1.0]
                     "intensity" 1.0
                     "range" 10.0
                     "width" 1.0
                     "height" 1.0}}
             (g/node-value node-id :save-value)))
      (test-util/manip-scale! node-id [2.0 2.0 2.0])
      (is (= 2.0 (g/node-value node-id :width)))
      (is (= 2.0 (g/node-value node-id :height)))
      (is (= 20.0 (g/node-value node-id :range)))
      (is (= ["light" "area_light"] (g/node-value node-id :rt-tags)))
      (is (= 2.0 (get-in (g/node-value node-id :save-value) [:data "width"])))
      (is (= 2.0 (get-in (g/node-value node-id :save-value) [:data "height"])))
      (is (= 20.0 (get-in (g/node-value node-id :save-value) [:data "range"]))))))

;; Only uniform scaling should change the range, including during preview.
(deftest area-light-scale-preview-and-commit-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (test-util/write-file-resource! workspace "/test.area_light" {:data {}})
    (workspace/resource-sync! workspace)
    (let [node-id (test-util/resource-node project "/test.area_light")]
      (doseq [[scale expected]
              [[[2.0 2.0 2.0] {:width 8.0 :height 12.0 :range 20.0}]
               [[0.5 0.5 0.5] {:width 2.0 :height 3.0 :range 5.0}]
               [[-2.0 -2.0 -2.0] {:width 8.0 :height 12.0 :range 20.0}]
               [[0.0 0.0 0.0] {:width 0.0 :height 0.0 :range 0.0}]
               [[2.0 1.0 1.0] {:width 8.0 :height 6.0 :range 10.0}]
               [[1.0 0.5 1.0] {:width 4.0 :height 3.0 :range 10.0}]
               [[0.5 2.0 1.0] {:width 2.0 :height 12.0 :range 10.0}]]]
        (testing (str "Scale " scale)
          (g/transact (g/set-properties node-id :width 4.0 :height 6.0 :range 10.0))
          (is (= expected
                 (g/with-auto-evaluation-context evaluation-context
                   (:manip/prop-kw->override-value
                     (scene-tools/manip-scale node-id (Vector3d. (double-array scale))
                                              :manip-phase/preview evaluation-context)))))
          (test-util/manip-scale! node-id scale)
          (is (= expected
                 {:width (g/node-value node-id :width)
                  :height (g/node-value node-id :height)
                  :range (g/node-value node-id :range)})))))))

;; Allow zero extents but reject negative, nonfinite and overflowing values.
(deftest area-light-validation-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (test-util/write-file-resource! workspace "/test.area_light" {:data {}})
    (workspace/resource-sync! workspace)
    (let [node-id (test-util/resource-node project "/test.area_light")]
      (doseq [property [:intensity :range :width :height]]
        (doseq [value [0.0 1.0]]
          (g/set-property! node-id property value)
          (is (nil? (g/node-value node-id :own-build-errors))))
        (doseq [value [-1.0 1.0e100 Double/NaN Double/POSITIVE_INFINITY Double/NEGATIVE_INFINITY]]
          (g/set-property! node-id property value)
          (is (g/error-package? (g/node-value node-id :own-build-errors)))
          (is (g/error-value? (g/node-value node-id :build-targets))))
        (g/set-property! node-id property 1.0))
      (doseq [value [1.0e100 Double/NaN Double/POSITIVE_INFINITY]]
        (g/set-property! node-id :color [1.0 value 1.0])
        (is (g/error-package? (g/node-value node-id :own-build-errors)))))))
