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

(ns editor.gl.scratch
  (:require [editor.buffers :as buffers]
            [editor.gl.attribute :as gl.attribute]
            [util.coll :refer [pair]]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Scene views draw sequentially and upload each batch before reusing its CPU
;; buffer. GPU objects remain per GL context. Use scratch buffers only within
;; the current draw, since another draw with the same key can overwrite them.
(defonce ^:private attribute-buffers-atom (atom {}))
(defonce ^:private index-buffers-atom (atom {}))

(defn attribute-buffer
  "Supplies scratch storage for the requested vertex layout to update-data-fn.

  Calls update-data-fn with the current java.nio.Buffer followed by args. The
  first call for a given element-types vector and usage starts with an empty
  direct ByteBuffer in native byte order. The function may fill that buffer in
  place or return a replacement. The returned buffer must be flipped, must be
  suitable for OpenGL, and must contain a whole number of vertices in the
  layout specified by element-types.

  Bind the returned AttributeBufferLifecycle for the current draw. The next
  call with the same element-types and usage can overwrite the same storage,
  even when it draws in another OpenGL context."
  [element-types usage update-data-fn & args]
  (let [key (pair element-types usage)

        buffers-by-key
        (swap! attribute-buffers-atom update key
               (fn [attribute-buffer]
                 (let [attribute-buffer
                       (or attribute-buffer
                           (gl.attribute/make-attribute-buffer
                             key
                             (buffers/make-buffer-data (buffers/new-byte-buffer 0 :byte-order/native) 0)
                             element-types
                             usage))]
                   (apply gl.attribute/update-attribute-buffer attribute-buffer update-data-fn args))))]
    (get buffers-by-key key)))

(defn index-buffer
  "Supplies scratch storage of the requested index type to update-data-fn.

  Calls update-data-fn with the current index buffer followed by args. The first
  call for a given data-type and usage starts with an empty direct ShortBuffer
  for :type-unsigned-short or an empty direct IntBuffer for :type-unsigned-int,
  both in native byte order. The function may fill that buffer in place or
  return a replacement of the same class with whatever capacity it needs.
  It must return the buffer flipped so its limit is the number of indices
  to draw.

  Bind the returned IndexBufferLifecycle for the current draw. The next call
  with the same data-type and usage can overwrite the same storage, even when
  it draws in another OpenGL context."
  [data-type usage update-data-fn & args]
  (let [key (pair data-type usage)

        buffers-by-key
        (swap! index-buffers-atom update key
               (fn [index-buffer]
                 (let [index-buffer
                       (or index-buffer
                           (let [byte-buffer
                                 (buffers/new-byte-buffer 0 :byte-order/native)

                                 data
                                 (case data-type
                                   :type-unsigned-short (.asShortBuffer byte-buffer)
                                   :type-unsigned-int (.asIntBuffer byte-buffer))]
                             (gl.attribute/make-index-buffer
                               key
                               (buffers/make-buffer-data data 0)
                               usage)))]
                   (apply gl.attribute/update-index-buffer index-buffer update-data-fn args))))]
    (get buffers-by-key key)))
