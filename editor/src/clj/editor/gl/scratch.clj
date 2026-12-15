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
            [editor.graphics.types :as graphics.types]
            [util.coll :refer [pair]])
  (:import [editor.buffers BufferData]
           [java.nio Buffer ByteBuffer]
           [javafx.application Platform]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Scene views draw sequentially on the UI thread and upload each batch before
;; reusing its CPU storage. GPU objects remain per GL context.
(defonce ^:private shared-attribute-buffer-data
  (volatile!
    (buffers/make-buffer-data
      (buffers/new-byte-buffer 0 :byte-order/native)
      0)))

(defonce ^:private index-buffers (volatile! {}))

(defn prepare-vertex-buffer!
  "Prepares a scratch ByteBuffer for writing up to vertex-capacity vertices.

  Reuses the buffer supplied by attribute-buffer if the vertices fit. Flip
  the returned buffer after writing to upload only the vertices emitted."
  ^ByteBuffer [^ByteBuffer buffer vertex-description vertex-capacity]
  (let [byte-size (* (long (:size vertex-description)) (long vertex-capacity))]
    (if (< (.capacity buffer) byte-size)
      (buffers/new-byte-buffer byte-size :byte-order/native)
      (doto buffer
        (.clear)
        (.limit byte-size)))))

(defn attribute-buffer
  "Supplies scratch storage for the requested vertex layout to update-data-fn.

  All layouts and usages share one writable, direct ByteBuffer in native byte
  order. Calls update-data-fn with that buffer followed by args. The function
  may fill it in place or return a replacement with the same storage properties.
  The returned buffer must be flipped and contain whole vertices for the layout.

  Request and bind the returned AttributeBufferLifecycle on the UI thread before
  the next scratch attribute request, including draws in other GL contexts."
  [element-types usage update-data-fn & args]
  {:pre [(Platform/isFxApplicationThread)]}
  (let [^BufferData previous-buffer-data @shared-attribute-buffer-data
        ^ByteBuffer storage (.-data previous-buffer-data)
        previous-limit (.limit storage)
        previous-order (.order storage)]
    (try
      (let [^BufferData buffer-data
            (apply buffers/update-buffer-data previous-buffer-data update-data-fn args)

            ^ByteBuffer data (.-data buffer-data)]
        (when-not (and (instance? ByteBuffer data)
                       (.isDirect data)
                       (not (.isReadOnly data))
                       (buffers/native-byte-order? data))
          (throw (IllegalArgumentException.
                   "Expected a writable direct ByteBuffer in native byte order")))
        (let [request-id (pair element-types usage)

              attribute-buffer
              (gl.attribute/make-attribute-buffer request-id buffer-data element-types usage)]
          (vreset! shared-attribute-buffer-data buffer-data)
          attribute-buffer))
      (catch Throwable error
        ;; An in-place writer may have changed the cursor or byte order.
        (doto storage
          (.clear)
          (.limit previous-limit)
          (.order previous-order))
        (throw error)))))

(defn- make-empty-index-buffer [[data-type usage :as request-id]]
  (let [byte-buffer (buffers/new-byte-buffer 0 :byte-order/native)

        data
        (case data-type
          :type-unsigned-short (.asShortBuffer byte-buffer)
          :type-unsigned-int (.asIntBuffer byte-buffer))]
    (gl.attribute/make-index-buffer request-id
                                    (buffers/make-buffer-data data 0)
                                    usage)))

(defn index-buffer
  "Supplies scratch storage of the requested index type to update-data-fn.

  Calls update-data-fn with the current index buffer followed by args. The first
  call for a given data-type and usage starts with an empty direct ShortBuffer
  for :type-unsigned-short or an empty direct IntBuffer for :type-unsigned-int,
  both in native byte order. The function may fill that buffer in place or
  return a writable, direct replacement of the same class in native byte order.
  It must return the buffer flipped so its limit is the number of indices to
  draw. If an update to a cached buffer fails, the next writer gets that buffer
  flipped at its last successful limit. It must rewrite any indices the failed
  writer may have overwritten.

  Request and bind the returned IndexBufferLifecycle on the UI thread before
  the next scratch index request with the same data-type and usage, including
  draws in other GL contexts."
  [data-type usage update-data-fn & args]
  {:pre [(Platform/isFxApplicationThread)]}
  (let [request-id (pair data-type usage)

        previous-index-buffer
        (or (get @index-buffers request-id)
            (make-empty-index-buffer request-id))

        ^Buffer storage
        (.-data (graphics.types/buffer-data previous-index-buffer))

        previous-limit (.limit storage)]
    (try
      (let [index-buffer
            (apply gl.attribute/update-index-buffer previous-index-buffer update-data-fn args)

            ^Buffer data (.-data (graphics.types/buffer-data index-buffer))]
        ;; A typed view's byte order and writability are fixed at creation.
        (when-not (or (identical? storage data)
                      (and (.isDirect data)
                           (not (.isReadOnly data))
                           (buffers/native-byte-order? data)))
          (throw (IllegalArgumentException.
                   "Expected a writable direct index buffer in native byte order")))
        (vswap! index-buffers assoc request-id index-buffer)
        index-buffer)
      (catch Throwable error
        (doto storage
          (.clear)
          (.limit previous-limit))
        (throw error)))))
