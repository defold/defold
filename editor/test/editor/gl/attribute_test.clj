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

(ns editor.gl.attribute-test
  (:require [clojure.test :refer :all]
            [editor.buffers :as buffers]
            [editor.gl :as gl]
            [editor.gl.attribute :as attribute]
            [editor.graphics.types :as graphics.types]
            [editor.scene-cache :as scene-cache]
            [support.gl-support :as gl-support]
            [util.coll :as coll])
  (:import [clojure.lang ExceptionInfo]
           [com.jogamp.opengl DebugGL3 GL3 GLException]
           [java.nio Buffer ByteBuffer]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Checks the vertex count and byte offset for a mixed-width layout.
(deftest interleaved-attribute-buffer-test
  (let [position-element-type
        (graphics.types/make-element-type :vector-type-vec3 :type-float false)

        texcoord-element-type
        (graphics.types/make-element-type :vector-type-vec2 :type-unsigned-short true)

        element-types [position-element-type texcoord-element-type]

        buffer-data
        (buffers/make-buffer-data (buffers/new-byte-buffer 32 :byte-order/native))

        attribute-buffer
        (attribute/make-attribute-buffer ::interleaved buffer-data element-types :static)

        texcoord-binding
        (attribute/make-attribute-buffer-binding attribute-buffer 1 7)]
    (is (= element-types (graphics.types/element-types attribute-buffer)))
    (is (= 2 (graphics.types/element-count attribute-buffer)))
    (is (= [[7 12]]
           (mapv (juxt :location :byte-offset)
                 (:attribute-pointers texcoord-binding))))
    (is (thrown?
          IllegalArgumentException
          (attribute/make-interleaved-attribute-buffer-binding
            attribute-buffer
            [{:location 7}])))))

(when (gl/supported?)

  ;; A single bind must cover the upload and all attribute pointers, including
  ;; matrix columns. Retry failed uploads and reuse successful ones until the
  ;; data version changes.
  (deftest interleaved-attribute-binding-test
    (gl-support/with-offscreen-gl
      (let [calls (volatile! [])
            fail-next-upload (volatile! true)

            traced-gl
            (proxy [DebugGL3] [gl]
              (glBindBuffer [target id]
                (.glBindBuffer gl (int target) (int id))
                (when (= GL3/GL_ARRAY_BUFFER target)
                  (vswap! calls conj (if (zero? (int id)) :unbind :bind))))
              (glBufferData [target size data usage]
                (when @fail-next-upload
                  (vreset! fail-next-upload false)
                  (throw (GLException. "Simulated upload failure")))
                (.glBufferData gl (int target) (long size) ^Buffer data (int usage))
                (vswap! calls conj :upload))
              (glVertexAttribPointer [location size type normalize stride offset]
                (.glVertexAttribPointer gl
                                        (int location)
                                        (int size)
                                        (int type)
                                        (boolean normalize)
                                        (int stride)
                                        (long offset))
                (vswap! calls conj [location size type normalize stride offset])))

            element-types
            [(graphics.types/make-element-type :vector-type-vec3 :type-float false)
             (graphics.types/make-element-type :vector-type-mat2 :type-float false)
             (graphics.types/make-element-type :vector-type-vec2 :type-unsigned-short true)]

            buffer-data
            (buffers/make-buffer-data (buffers/new-byte-buffer 32 :byte-order/native))

            buffer
            (attribute/make-attribute-buffer ::mixed buffer-data element-types :stream)

            attributes [{:location 7} {:location 1} {:location 4}]

            expected-attribute-pointers
            [[7 3 GL3/GL_FLOAT false 32 0]
             [1 2 GL3/GL_FLOAT false 32 12]
             [2 2 GL3/GL_FLOAT false 32 20]
             [4 2 GL3/GL_UNSIGNED_SHORT true 32 28]]

            enabled?
            (fn enabled? [location]
              (let [value (int-array 1)]
                (.glGetVertexAttribiv gl (int location) GL3/GL_VERTEX_ATTRIB_ARRAY_ENABLED value 0)
                (pos? (aget value 0))))]
        (try
          (testing "A failed upload releases the buffer and leaves the same version pending."
            (let [binding
                  (attribute/make-interleaved-attribute-buffer-binding buffer attributes)]
              (is (thrown-with-msg?
                    GLException
                    #"Simulated upload failure"
                    (gl/bind traced-gl binding {})))
              (is (= [:bind :unbind] @calls))))

          (doseq [[attribute-buffer start]
                  [[buffer [:bind :upload]]
                   [buffer [:bind]]
                   [(attribute/update-attribute-buffer buffer identity) [:bind :upload]]]]
            (let [binding
                  (attribute/make-interleaved-attribute-buffer-binding attribute-buffer attributes)]
              (vreset! calls [])
              (gl/with-gl-bindings traced-gl {} [binding]
                (is (= (conj (into start expected-attribute-pointers) :unbind)
                       @calls))
                (is (coll/every? enabled? [7 1 2 4])))
              (is (coll/not-any? enabled? [7 1 2 4]))
              (is (= GL3/GL_NO_ERROR (.glGetError gl)))))
          (finally
            (scene-cache/drop-context! traced-gl)))))))

;; Rejects buffers that end partway through a vertex.
(deftest attribute-buffer-rejects-partial-vertex-data-test
  (let [element-type
        (graphics.types/make-element-type :vector-type-vec3 :type-float false)

        buffer-data
        (buffers/make-buffer-data (buffers/new-byte-buffer 13 :byte-order/native))]
    (is (thrown-with-msg?
          ExceptionInfo
          #"buffer-data byte size must be divisible"
          (attribute/make-attribute-buffer ::partial buffer-data [element-type] :static)))))

;; Replacement storage must be GL-compatible and contain whole vertices.
(deftest update-attribute-buffer-test
  (let [element-type
        (graphics.types/make-element-type :vector-type-vec3 :type-float false)

        allocate #(buffers/new-byte-buffer % :byte-order/native)

        empty-buffer
        (attribute/make-attribute-buffer
          ::resize
          (buffers/make-buffer-data (allocate 0) 10)
          [element-type]
          :stream)

        replacement (allocate 24)

        updated
        (attribute/update-attribute-buffer empty-buffer (constantly replacement))]
    (is (= 2 (graphics.types/element-count updated)))
    (is (= (buffers/make-buffer-data replacement 11)
           (graphics.types/buffer-data updated)))
    (is (identical? replacement (.-data (graphics.types/buffer-data updated))))
    (is (thrown-with-msg?
          ExceptionInfo
          #"must be divisible"
          (attribute/update-attribute-buffer updated (constantly (allocate 13)))))
    (is (thrown?
          IllegalArgumentException
          (attribute/update-attribute-buffer
            updated
            (constantly (.asReadOnlyBuffer (ByteBuffer/allocate 12))))))))

;; Index updates can resize the storage but must preserve its buffer class so
;; the draw type continues to match the stored indices.
(deftest update-index-buffer-type-test
  (let [storage (buffers/new-byte-buffer 8 :byte-order/native)
        larger-storage (buffers/new-byte-buffer 24 :byte-order/native)
        shorts (.asShortBuffer storage)
        ints (.asIntBuffer storage)]
    (doseq [[initial replacement wrong-width gl-type expected-count]
            [[shorts (.asShortBuffer larger-storage) ints GL3/GL_UNSIGNED_SHORT 12]
             [ints (.asIntBuffer larger-storage) shorts GL3/GL_UNSIGNED_INT 6]]]
      (let [original
            (attribute/make-index-buffer
              ::indices
              (buffers/make-buffer-data initial 10)
              :stream)

            updated
            (attribute/update-index-buffer original (constantly replacement))]
        (is (= expected-count (graphics.types/element-count updated)))
        (is (= gl-type (attribute/index-buffer-gl-type updated)))
        (is (identical? replacement (.-data (graphics.types/buffer-data updated))))
        (is (= (buffers/make-buffer-data replacement 11)
               (graphics.types/buffer-data updated)))
        (is (thrown?
              IllegalArgumentException
              (attribute/update-index-buffer updated (constantly wrong-width))))))))
