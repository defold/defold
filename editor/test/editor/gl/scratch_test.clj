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

(ns editor.gl.scratch-test
  (:require [clojure.test :refer :all]
            [editor.buffers :as buffers]
            [editor.gl.attribute :as attribute]
            [editor.gl.scratch :as scratch]
            [editor.graphics.types :as graphics.types]
            [editor.ui :as ui])
  (:import [clojure.lang ExceptionInfo]
           [com.jogamp.opengl GL3]
           [java.nio Buffer ByteBuffer ByteOrder IntBuffer ShortBuffer]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Alternating layouts must reuse the latest allocation, including after growth,
;; while keeping their own GL request IDs and advancing the upload version.
(deftest scratch-attribute-buffer-sharing-test
  (ui/run-now
    (let [positions
          [(graphics.types/make-element-type :vector-type-vec3 :type-float false)]

          uvs
          [(graphics.types/make-element-type :vector-type-vec2 :type-float false)]

          small (buffers/new-byte-buffer 12 :byte-order/native)
          large (buffers/new-byte-buffer 16 :byte-order/native)

          first-batch
          (scratch/attribute-buffer! positions :stream (constantly small))

          second-batch
          (scratch/attribute-buffer!
            uvs
            :dynamic
            (fn grow-buffer [storage]
              (is (identical? small storage))
              large))

          third-batch
          (scratch/attribute-buffer!
            positions
            :stream
            (fn reuse-buffer [^ByteBuffer storage]
              (is (identical? large storage))
              (.limit storage 12)))]
      (is (identical? large (.-data (graphics.types/buffer-data third-batch))))
      (is (= 1 (graphics.types/element-count third-batch)))
      (is (= (:request-id first-batch) (:request-id third-batch)))
      (is (not= (:request-id first-batch) (:request-id second-batch)))
      (let [version (.-data-version (graphics.types/buffer-data first-batch))]
        (is (= (unchecked-inc-int version)
               (.-data-version (graphics.types/buffer-data second-batch))))
        (is (= (unchecked-add-int version 2)
               (.-data-version (graphics.types/buffer-data third-batch))))))))

;; An invalid write must not install an unusable buffer for the next layout.
(deftest scratch-attribute-buffer-rejects-invalid-replacement-test
  (ui/run-now
    (let [layout
          [(graphics.types/make-element-type :vector-type-vec4 :type-float false)]

          storage (buffers/new-byte-buffer 16 :byte-order/native)
          initial (scratch/attribute-buffer! layout :stream (constantly storage))]
      (doseq [invalid [(.asFloatBuffer storage)
                       (.asReadOnlyBuffer storage)
                       (ByteBuffer/allocate 16)]]
        (is (thrown?
              IllegalArgumentException
              (scratch/attribute-buffer! layout :stream (constantly invalid)))))

      (let [wrong-order
            (if (= (ByteOrder/nativeOrder) ByteOrder/BIG_ENDIAN)
              ByteOrder/LITTLE_ENDIAN
              ByteOrder/BIG_ENDIAN)]
        (is (thrown?
              IllegalArgumentException
              (scratch/attribute-buffer!
                layout
                :stream
                (fn [^ByteBuffer buffer]
                  (.order buffer wrong-order))))))

      (is (thrown-with-msg?
            ExceptionInfo
            #"must be divisible"
            (scratch/attribute-buffer!
              layout
              :stream
              (fn [^ByteBuffer buffer]
                (.limit buffer 15)))))

      (let [reused (scratch/attribute-buffer! layout :stream identity)
            buffer-data (graphics.types/buffer-data reused)]
        (is (identical? storage (.-data buffer-data)))
        (is (= (unchecked-inc-int (.-data-version (graphics.types/buffer-data initial)))
               (.-data-version buffer-data)))))))

;; Failed writes and invalid replacements must leave each index buffer flipped
;; at its last successful limit. Only a successful update advances its version.
(deftest scratch-index-buffer-replacement-test
  (ui/run-now
    (let [native (buffers/new-byte-buffer 16 :byte-order/native)

          swapped
          (buffers/new-byte-buffer
            16
            (if (= (ByteOrder/nativeOrder) ByteOrder/BIG_ENDIAN)
              :byte-order/little-endian
              :byte-order/big-endian))

          shorts (.asShortBuffer native)
          ints (.asIntBuffer native)]
      (doseq [[data-type ^Buffer storage invalid-buffers gl-type]
              [[:type-unsigned-short shorts
                [ints (ShortBuffer/allocate 4) (.asReadOnlyBuffer shorts) (.asShortBuffer swapped)]
                GL3/GL_UNSIGNED_SHORT]
               [:type-unsigned-int ints
                [shorts (IntBuffer/allocate 4) (.asReadOnlyBuffer ints) (.asIntBuffer swapped)]
                GL3/GL_UNSIGNED_INT]]]
        (let [initial
              (scratch/index-buffer! data-type :stream (constantly (.limit storage 2)))

              initial-version
              (.-data-version (graphics.types/buffer-data initial))]
          (doseq [invalid invalid-buffers]
            (is (thrown?
                  IllegalArgumentException
                  (scratch/index-buffer!
                    data-type
                    :stream
                    (fn [^Buffer buffer]
                      (.limit buffer 1)
                      invalid))))
            (is (= 2 (.limit storage))))

          (is (thrown-with-msg?
                ExceptionInfo
                #"Interrupted write"
                (scratch/index-buffer!
                  data-type
                  :stream
                  (fn [^Buffer buffer]
                    (doto buffer
                      (.clear)
                      (.position 3))
                    (throw (ex-info "Interrupted write" {}))))))
          (is (zero? (.position storage)))
          (is (= 2 (.limit storage)))
          (let [reused (scratch/index-buffer! data-type :stream identity)
                buffer-data (graphics.types/buffer-data reused)]
            (is (identical? storage (.-data buffer-data)))
            (is (= (unchecked-inc-int initial-version) (.-data-version buffer-data)))
            (is (= gl-type (attribute/index-buffer-gl-type reused)))))))))

;; A worker must be rejected before it can modify storage awaiting a draw.
(deftest scratch-buffers-require-ui-thread-test
  (let [layout
        [(graphics.types/make-element-type :vector-type-scalar :type-float false)]

        writer
        (fn unexpected-write [_storage]
          (throw (IllegalStateException. "Off-thread call reached the scratch buffer writer")))]
    @(future
       (is (thrown? AssertionError
                    (scratch/attribute-buffer! layout :stream writer)))
       (is (thrown? AssertionError
                    (scratch/index-buffer! :type-unsigned-short :stream writer))))))
