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

(ns integration.shaders-test
  (:require [clojure.test :refer [deftest is testing]]
            [dynamo.graph :as g]
            [editor.camera :as camera]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.shader :as shader]
            [editor.gl.texture :as texture]
            [editor.light :as light]
            [editor.scene :as scene]
            [editor.scene-picking :as scene-picking]
            [editor.shaders :as shaders]
            [editor.ui :as ui]
            [integration.test-util :as test-util]
            [support.gl-support :as gl-support]
            [util.coll :as coll])
  (:import [com.jogamp.opengl GL3]
           [editor.types Region]
           [java.nio IntBuffer]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Verifies that clearing a shader reports an error in preview and build, and
;; that restoring its source lets both paths recover.
(deftest empty-shader-source-test
  (test-util/with-temp-project-content
    {"/test.material" {:name "test"
                       :vertex-program "/test.vp"
                       :fragment-program "/test.fp"}
     "/test.vp" ["#version 140" "void main() { gl_Position = vec4(0.0); }"]
     "/test.fp" ["#version 140" "out vec4 color;" "void main() { color = vec4(1.0); }"]
     "/test.compute" {:compute-program "/test.cp"}
     "/test.cp" ["#version 430" "layout(local_size_x = 1) in;" "void main() {}"]}
    (let [material-node (test-util/resource-node project "/test.material")
          compute-node (test-util/resource-node project "/test.compute")]
      (doseq [[shader-path consumer-node outputs]
              [["/test.fp" material-node [:shader :build-targets]]
               ["/test.vp" material-node [:shader :build-targets]]
               ["/test.cp" compute-node [:build-targets]]]]
        (testing shader-path
          (let [shader-node (test-util/resource-node project shader-path)
                original-lines (test-util/code-editor-lines shader-node)]
            (doseq [output outputs]
              (is (some? (g/valid-node-value consumer-node output))))

            (test-util/set-code-editor-lines! shader-node [""])
            (doseq [output outputs]
              (testing (name output)
                (let [error (g/node-value consumer-node output)]
                  (is (g/error-fatal? error))
                  (is (= (str "Shader source is empty: " shader-path ".")
                         (test-util/localization (g/error-message error)))))))

            (test-util/set-code-editor-lines! shader-node original-lines)
            (doseq [output outputs]
              (is (some? (g/valid-node-value consumer-node output))))))))))

;; Only the picking color should use normalized bytes. In particular, the
;; material color and world matrix must retain their reflected formats.
(deftest selection-vertex-description-test
  (doseq [[shader expected-size]
          [[shaders/selection-attribute-local-space 24]
           [shaders/selection-attribute-world-space 24]
           [shaders/selection-attribute-paged-local-space 28]
           [shaders/selection-attribute-paged-world-space 28]
           [shaders/selection-instance-local-space 104]
           [shaders/selection-instance-paged-local-space 92]]]
    (let [reflected (shader/attribute-reflection-infos shader)
          {:keys [attributes size]} (shaders/vertex-description shader)
          index (coll/first-index-where #(= "id_color" (:name %)) reflected)]
      (is (= expected-size size))
      (is (= :type-float (:data-type (reflected index))))
      (is (= (update reflected index assoc :data-type :type-unsigned-byte :normalize true)
             attributes)))))

(when (gl/supported?)
  ;; Check the light icon's vertex data and both model binding paths with
  ;; channel values above 127 to catch signed or unnormalized byte writes.
  (deftest selection-attribute-picking-test
    (test-util/with-loaded-project
      (let [light (g/make-node! light/AmbientLightNode)
            mesh (test-util/resource-node project "/mesh/quad.gltf")
            model (test-util/resource-node project "/model/test.model")

            camera
            (camera/make-camera :orthographic identity {:fov-x 2.0 :fov-y 2.0})

            viewport (Region. 0 16 0 16)
            picking-id 0x80fe01]
        (ui/run-now
          (gl-support/with-offscreen-gl
            (.glViewport gl 0 0 16 16)
            (.glDisable gl GL3/GL_DITHER)
            (doseq [[description node-id render-pass]
                    [["Light icon" light pass/selection]
                     ["Mesh preview" mesh pass/opaque-selection]
                     ["Model component" model pass/opaque-selection]]]
              (testing description
                (let [render-args
                      (scene/pass-render-args viewport camera render-pass)

                      scene-render-data
                      (scene/produce-scene-render-data
                        {:scene (g/valid-node-value node-id :scene)
                         :local-camera camera})

                      renderables
                      (get-in (scene/merge-render-datas {} {} scene-render-data)
                              [:renderables render-pass])

                      ;; The untextured quad still needs an opaque texel for the
                      ;; selection shader's alpha test on texture unit zero.
                      bindings (if (= mesh node-id) [@texture/white-pixel] [])
                      pixels (IntBuffer/allocate 256)]
                  (gl/gl-clear gl 0.0 0.0 0.0 1.0)
                  (pass/prepare-gl render-pass gl)
                  (gl/with-gl-bindings gl render-args bindings
                    (scene/batch-render gl
                                        render-args
                                        (mapv #(assoc % :picking-id picking-id) renderables)
                                        :select-batch-key))
                  (.glReadPixels gl 0 0 16 16 GL3/GL_BGRA GL3/GL_UNSIGNED_BYTE pixels)
                  (is (= #{picking-id}
                         (coll/into-> (.array pixels) #{}
                           (map scene-picking/argb->picking-id)
                           (remove zero?))))
                  (is (= GL3/GL_NO_ERROR (.glGetError gl))))))))))))
