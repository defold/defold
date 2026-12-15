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

(ns editor.scene-async-test
  (:require [clojure.test :refer [deftest is testing]]
            [editor.scene-async :as scene-async])
  (:import [com.jogamp.opengl GL3]
           [java.nio ByteBuffer]
           [javafx.util Callback]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Verifies pixel buffer sizing and image reuse for fractional initial sizes and
;; resizes, guarding against the BufferOverflowException in #13906.
(deftest fractional-resize-with-cached-image-test
  (let [spare-images-atom @#'scene-async/spare-images-atom
        spare-images @spare-images-atom
        source-buffer-atom (atom nil)

        ;; Capture the actual allocation size without an OpenGL context.
        gl
        (proxy [GL3] []
          (glBufferData [_target byte-size _data _usage]
            (reset! source-buffer-atom (ByteBuffer/allocateDirect byte-size)))
          (glDeleteBuffers [_count _buffers _offset]))]
    (try
      (doseq [width [2.0 2.5]
              height [2.0 2.5]]
        (testing (str "Resize to " width " x " height " with a cached 2 x 2 image")
          (reset! spare-images-atom [])
          (let [spare-state (scene-async/make-async-copy-state 2.0 2.0)
                active-state (scene-async/make-async-copy-state 4.5 4.5)

                ^ByteBuffer initial-buffer
                (get-in active-state [:images 0 :byte-buffer])]

            ;; Floor 4.5 x 4.5 to 4 x 4 pixels, then multiply by 4 BGRA bytes
            ;; per pixel: 64 bytes, instead of 4.5 x 4.5 x 4 = 81 bytes.
            (is (= 64 (.capacity initial-buffer)))
            (scene-async/dispose! spare-state gl)

            (let [resized-state
                  (-> active-state
                      (scene-async/request-resize width height)
                      (#'scene-async/resize-pbo! gl)
                      (#'scene-async/resize-image-to-pbo!))

                  pixel-buffer
                  (get-in resized-state
                          [:images (:current-image resized-state) :pixel-buffer])

                  ^Callback callback
                  (scene-async/->PixelWriteCallback @source-buffer-atom)]

              (is (identical? (scene-async/image resized-state)
                              (scene-async/image
                                (#'scene-async/resize-image-to-pbo! resized-state))))

              ;; Call the real pixel copy without a JavaFX event loop.
              (is (nil? (.call callback pixel-buffer)))))))
      (finally
        (reset! spare-images-atom spare-images)))))
