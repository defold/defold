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
            [editor.gl.attribute :as attribute]
            [editor.gl.scratch :as scratch]
            [editor.graphics.types :as graphics.types])
  (:import [clojure.lang ExceptionInfo]
           [com.jogamp.opengl GL3]
           [java.nio ByteBuffer ShortBuffer]))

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
    (is (= 7 (:base-location texcoord-binding)))
    (is (= [12] (:byte-offsets texcoord-binding)))))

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

;; Scratch buffers start empty. Replacements must contain complete vertices in
;; GL-compatible storage, just like the initial buffer.
(deftest update-attribute-buffer-test
  (let [element-type
        (graphics.types/make-element-type :vector-type-vec3 :type-float false)

        allocate #(buffers/new-byte-buffer % :byte-order/native)

        empty-buffer
        (attribute/make-attribute-buffer ::resize (buffers/make-buffer-data (allocate 0) 10) [element-type] :stream)

        replacement (allocate 24)

        updated
        (attribute/update-attribute-buffer empty-buffer (constantly replacement))]
    (is (= 2 (graphics.types/element-count updated)))
    (is (= (buffers/make-buffer-data replacement 11) (graphics.types/buffer-data updated)))
    (is (identical? replacement (.-data (graphics.types/buffer-data updated))))
    (is (thrown-with-msg? ExceptionInfo #"must be divisible"
                          (attribute/update-attribute-buffer updated (constantly (allocate 13)))))
    (is (thrown? IllegalArgumentException
                 (attribute/update-attribute-buffer updated (constantly (.asReadOnlyBuffer (ByteBuffer/allocate 12))))))))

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
            (attribute/make-index-buffer ::indices (buffers/make-buffer-data initial 10) :stream)

            updated
            (attribute/update-index-buffer original (constantly replacement))]
        (is (= expected-count (graphics.types/element-count updated)))
        (is (= gl-type (attribute/index-buffer-gl-type updated)))
        (is (identical? replacement (.-data (graphics.types/buffer-data updated))))
        (is (= (buffers/make-buffer-data replacement 11) (graphics.types/buffer-data updated)))
        (is (thrown? IllegalArgumentException
                     (attribute/update-index-buffer updated (constantly wrong-width))))))))

;; Reusing scratch storage after a rejected replacement must still give the
;; next writer the last successful buffer and advance its upload version once.
(deftest scratch-index-buffer-replacement-test
  (let [shorts (.asShortBuffer (buffers/new-byte-buffer 8 :byte-order/native))

        initial
        (scratch/index-buffer :type-unsigned-short :stream (constantly shorts))

        initial-version (.-data-version (graphics.types/buffer-data initial))]
    (is (thrown? IllegalArgumentException
                 (scratch/index-buffer :type-unsigned-short :stream (constantly (ShortBuffer/allocate 4)))))
    (let [reused (scratch/index-buffer :type-unsigned-short :stream identity)
          buffer-data (graphics.types/buffer-data reused)]
      (is (identical? shorts (.-data buffer-data)))
      (is (= (unchecked-inc-int initial-version) (.-data-version buffer-data)))
      (is (= GL3/GL_UNSIGNED_SHORT (attribute/index-buffer-gl-type reused))))))
