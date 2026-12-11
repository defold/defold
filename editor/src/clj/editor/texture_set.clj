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

(ns editor.texture-set
  (:require [editor.camera :as camera]
            [editor.colors :as colors]
            [editor.geom :as geom]
            [editor.gl :as gl]
            [editor.gl.shader :as shader]
            [editor.gl.vertex2 :as vtx]
            [editor.render-util :as render-util]
            [editor.shaders :as shaders]
            [editor.slice9 :as slice9]
            [util.coll :as coll :refer [pair]]
            [util.fn :as fn])
  (:import [com.google.protobuf ByteString]
           [com.jogamp.opengl GL3]
           [editor.gl.vertex2 VertexBuffer]
           [java.nio ByteOrder FloatBuffer]
           [javax.vecmath Matrix4d Point3d Vector3d]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(def ^:private flip-strategy->tex-coord-order
  [(vector-of :long 0 1 2 3)   ; no flip
   (vector-of :long 1 0 3 2)   ; flip v
   (vector-of :long 3 2 1 0)   ; flip h
   (vector-of :long 2 3 0 1)]) ; flip vh

(def ^:private flip-strategy->scale-factors
  [(vector-of :double 1.0 1.0)     ; no flip
   (vector-of :double 1.0 -1.0)    ; flip v
   (vector-of :double -1.0 1.0)    ; flip h
   (vector-of :double -1.0 -1.0)]) ; flip vh

(defn- ->uv-vertex
  [^long vert-index ^FloatBuffer tex-coords]
  (let [index (int (* vert-index 2))]
    (vector-of :double (.get tex-coords index) (.get tex-coords (inc index)))))

(defn- ->quad-tex-coords
  [^long quad-index tex-coords]
  (let [offset (* quad-index 4)]
    (mapv (fn [^long tex-coord-index]
            (->uv-vertex (+ offset tex-coord-index) tex-coords))
          (range 4))))

(defn- ->tex-dim
  [^long frame-index ^FloatBuffer tex-dims]
  (let [offset (int (* frame-index 2))
        width (.get tex-dims offset)
        height (.get tex-dims (inc offset))]
    {:width width :height height}))

(defn- double-vector->2d-points
  ([double-vector reverse]
   (double-vector->2d-points double-vector reverse 1.0 1.0))
  ([double-vector reverse ^double scale-x ^double scale-y]
   (mapv (fn [^long index]
           (let [^double x (double-vector index)
                 ^double y (double-vector (inc index))]
             (vector-of :double (* x scale-x) (* y scale-y))))
         (if reverse
           (range (- (count double-vector) 2) -2 -2)
           (range 0 (count double-vector) 2)))))

(defn- ->anim-data
  [{:keys [start end fps flip-horizontal flip-vertical playback]} frame-index->frame frame-indices geometries uv-transforms]
  {:pre [(contains? #{nil 0 1} flip-horizontal)
         (contains? #{nil 0 1} flip-vertical)]}
  (let [flip-horizontal (pos? (long (or flip-horizontal 0)))
        flip-vertical (pos? (long (or flip-vertical 0)))
        flip-strategy (+ (if flip-horizontal 2 0) (if flip-vertical 1 0))
        [scale-x scale-y] (flip-strategy->scale-factors flip-strategy)
        reverse (not= flip-horizontal flip-vertical)

        frames
        (coll/into-> (range start end) []
          (map
            (fn [index]
              (let [frame-index (frame-indices index)

                    frame
                    (assoc (frame-index->frame frame-index)
                      :flip-horizontal flip-horizontal
                      :flip-vertical flip-vertical)]
                (if-not (:use-geometries frame)
                  frame
                  (let [geometry (geometries frame-index)]
                    (assoc frame
                      :vertex-coords
                      (double-vector->2d-points (:vertices geometry) reverse scale-x scale-y)

                      :vertex-tex-coords
                      (double-vector->2d-points (:uvs geometry) reverse)

                      :indices
                      (:indices geometry))))))))]
    {:width (transduce (map :width) max 0 frames)
     :height (transduce (map :height) max 0 frames)
     :playback playback
     :fps fps
     :flip-horizontal flip-horizontal
     :flip-vertical flip-vertical
     :frames frames
     :uv-transforms (subvec uv-transforms start end)}))

(defn- geometry-uv-region
  [{:keys [center-x center-y width height rotated]} texture-width texture-height]
  ;; The runtime uses the original image bounds when mapping another texture's
  ;; trimmed mesh onto this image. Older frame providers only have quad UVs.
  (when (and center-x center-y width height
             (pos? (long (or texture-width 0)))
             (pos? (long (or texture-height 0))))
    (vector-of :double
      (/ (double center-x) (double texture-width))
      (- 1.0 (/ (double center-y) (double texture-height)))
      (/ (double (if rotated height width)) (double texture-width))
      (/ (double (if rotated width height)) (double texture-height)))))

(defn- make-frame-index->frame
  [{:keys [geometries height image-name-hashes page-indices use-geometries width] :as texture-set}]
  (let [use-geometries (= use-geometries 1)

        tex-coords
        (-> ^ByteString (:tex-coords texture-set)
            (.asReadOnlyByteBuffer)
            (.order ByteOrder/LITTLE_ENDIAN)
            (.asFloatBuffer))

        tex-dims
        (-> ^ByteString (:tex-dims texture-set)
            (.asReadOnlyByteBuffer)
            (.order ByteOrder/LITTLE_ENDIAN)
            (.asFloatBuffer))]
    ;; Animation frames store canonical quad UVs in Bob order,
    ;; before animation flips.
    ;; Apply the explicit flip flags when generating quad or slice-9
    ;; vertex data.
    (fn/memoize
      (fn frame-index->frame [frame-index]
        (let [geometry (geometries frame-index)

              trimmed
              (and use-geometries (not= :sprite-trim-mode-off (:trim-mode geometry)))

              dimensions
              (if trimmed
                geometry
                (->tex-dim frame-index tex-dims))]
          (cond-> {:image-name-hash (get image-name-hashes frame-index)
                   :page-index (page-indices frame-index)
                   :tex-coords (->quad-tex-coords frame-index tex-coords)
                   :geometry-uv-region (geometry-uv-region geometry width height)
                   :atlas-rotated (true? (:rotated geometry))
                   :texture-width width
                   :texture-height height
                   :width (:width dimensions)
                   :height (:height dimensions)
                   :pivot [(or (:pivot-x geometry) 0.0) (or (:pivot-y geometry) 0.0)]}
            trimmed
            (assoc :use-geometries true)))))))

(defn make-anim-data
  [{:keys [animations] :as texture-set} uv-transforms]
  (if (zero? (count animations))
    {}
    (let [{:keys [frame-indices geometries image-name-hashes]} texture-set
          frame-index->frame (make-frame-index->frame texture-set)

          ;; The runtime maps each image name (including aliases) through the
          ;; frame-indices table. The image can be outside the selected
          ;; animation.
          frame-index-by-image-name-hash-delay
          (delay (zipmap image-name-hashes frame-indices))

          image-name-hash->frame
          (fn image-name-hash->frame [image-name-hash]
            (when-let [index (get @frame-index-by-image-name-hash-delay image-name-hash)]
              (frame-index->frame index)))]
      (coll/into-> animations {}
        (map
          (fn [animation]
            (let [animation-data
                  (->anim-data animation frame-index->frame frame-indices geometries uv-transforms)]
              (pair (:id animation)
                    (assoc animation-data :image-name-hash->frame image-name-hash->frame)))))))))

;; vertex data

(def ^:private animation-overlay-shader shaders/basic-texture-paged-local-space)

(defn- gen-vertex
  [^Matrix4d world-transform x y u v page-index]
  (let [p (Point3d. x y 0.0)]
    (.transform world-transform p)
    (vector-of :double (.x p) (.y p) (.z p) u v page-index)))

(defn- corner-points [[^double width ^double height :as size] pivot]
  (let [[^double offset-x ^double offset-y] (geom/gui-pivot-offset pivot size)
        half-width (* 0.5 width)
        half-height (* 0.5 height)
        x0 (+ (- half-width) offset-x)
        y0 (+ (- half-height) offset-y)
        x1 (+ half-width offset-x)
        y1 (+ half-height offset-y)
        xynw (vector-of :double x0 y0 0.0 1.0)
        xyne (vector-of :double x1 y0 0.0 1.0)
        xysw (vector-of :double x0 y1 0.0 1.0)
        xyse (vector-of :double x1 y1 0.0 1.0)]
    [xynw xyne xysw xyse]))

(defn- corner-points->position-data [[xynw xyne xysw xyse]]
  [xynw xyne xysw xyne xyse xysw])

(defn- corner-points->line-data [[xynw xyne xysw xyse]]
  [xynw xyne xyne xyse xyse xysw xysw xynw])

(defn- offset-vertices [^double offset-x ^double offset-y vertices]
  ; Vertices is an array with arrays: [[x0 y0 u0 v0 ...] [x1 y1 u1 v1 ...] ...]
  (mapv (fn [vtx]
          (let [^double px (first vtx)
                ^double py (second vtx)
                x (- px offset-x)
                y (- py offset-y)]
            (assoc vtx 0 x 1 y)))
        vertices))

;; Affine from unit square (s,t) to atlas UV — same packing as engine ResolveAnimationData (mat3 column-major).
;; quad-unflipped must match Bob's tex_coord order for the quad: unrotated BL,TL,TR,BR; rotated TL,TR,BR,BL.
;; Animation flip is applied only to vertex UVs at runtime, not to this transform.
(defn- tex-coords->texture-transform-2d [quad-unflipped atlas-rotated]
  (if atlas-rotated
    (let [[tl tr br bl] quad-unflipped
          u-bl (double (nth bl 0))
          v-bl (double (nth bl 1))
          u-br (double (nth br 0))
          v-br (double (nth br 1))
          u-tl (double (nth tl 0))
          v-tl (double (nth tl 1))]
      (vector-of :double
        (- u-br u-bl) (- v-br v-bl) 0.0
        (- u-tl u-bl) (- v-tl v-bl) 0.0
        u-bl v-bl 1.0))
    (let [[bl tl tr br] quad-unflipped
          u-bl (double (nth bl 0))
          v-bl (double (nth bl 1))
          u-br (double (nth br 0))
          v-br (double (nth br 1))
          u-tl (double (nth tl 0))
          v-tl (double (nth tl 1))]
      (vector-of :double
        (- u-br u-bl) (- v-br v-bl) 0.0
        (- u-tl u-bl) (- v-tl v-bl) 0.0
        u-bl v-bl 1.0))))

(def ^:private texture-transform-identity
  (vector-of :double 1.0 0.0 0.0 0.0 1.0 0.0 0.0 0.0 1.0))

(defn- quad-uv-data [{:keys [tex-coords flip-horizontal flip-vertical]}]
  (let [flip-strategy (+ (if flip-horizontal 2 0) (if flip-vertical 1 0))
        [bl tl tr br] (flip-strategy->tex-coord-order flip-strategy)]
    [(tex-coords bl) (tex-coords br) (tex-coords tl)
     (tex-coords br) (tex-coords tr) (tex-coords tl)]))

(defn- frame-vertex-data [animation-frame size pivot]
  (let [use-geometries (:use-geometries animation-frame)
        corner-points (corner-points size pivot)
        line-data (corner-points->line-data corner-points)
        tex-coords (:tex-coords animation-frame)

        position-data
        (if use-geometries
          (let [[^double width ^double height] size
                [^double offset-x ^double offset-y] (geom/gui-pivot-offset pivot size)
                vertex-coords (:vertex-coords animation-frame)
                indices (:indices animation-frame)]
            (mapv (fn [i]
                    (let [[^double px ^double py] (vertex-coords i)
                          x (+ (* width px) offset-x)
                          y (+ (* height py) offset-y)]
                      (vector-of :double x y 0.0 1.0)))
                  indices))
          (corner-points->position-data corner-points))

        uv-data
        (if use-geometries
          (let [vertex-tex-coords (:vertex-tex-coords animation-frame)
                indices (:indices animation-frame)]
            (mapv vertex-tex-coords indices))
          (quad-uv-data animation-frame))

        ;; Material transforms describe the atlas region independently
        ;; of animation flips.
        texture-transform
        (tex-coords->texture-transform-2d tex-coords (true? (:atlas-rotated animation-frame)))]

    {:position-data position-data
     :uv-data uv-data
     :line-data line-data
     :texture-transform texture-transform}))

(def ^:private default-quad-uv-data
  [(vector-of :double 0.0 0.0)
   (vector-of :double 1.0 0.0)
   (vector-of :double 0.0 1.0)
   (vector-of :double 1.0 0.0)
   (vector-of :double 1.0 1.0)
   (vector-of :double 0.0 1.0)])

(defn- quad-vertex-data [size pivot]
  (let [corner-points (corner-points size pivot)
        position-data (corner-points->position-data corner-points)
        line-data (corner-points->line-data corner-points)]
    {:position-data position-data
     :uv-data default-quad-uv-data
     :line-data line-data
     :texture-transform texture-transform-identity}))

(defn vertex-data [animation-frame size-mode size slice9 pivot]
  (let [use-slice9 (and animation-frame
                        (= :size-mode-manual size-mode)
                        (slice9/sliced? slice9))

        out (-> (cond
                  (nil? animation-frame)
                  (quad-vertex-data size pivot)

                  use-slice9
                  (-> (slice9/vertex-data animation-frame size slice9 pivot)
                      (assoc :texture-transform
                        (tex-coords->texture-transform-2d (:tex-coords animation-frame) (true? (:atlas-rotated animation-frame)))))

                  :else
                  (frame-vertex-data animation-frame size pivot))
                (assoc :page-index (:page-index animation-frame 0)))]
    ;; The shared generator already applies the image pivot.
    (if use-slice9
      out
      ;; SpriteGeometry pivots use (0,0) at the image center, with +Y up.
      (let [[^double image-pivot-x ^double image-pivot-y] (or (:pivot animation-frame) [0.0 0.0])
            [^double width ^double height] (if (or (= :size-mode-manual size-mode) (nil? animation-frame))
                                             size
                                             [(:width animation-frame) (:height animation-frame)])
            image-pivot-x (* width image-pivot-x)
            image-pivot-y (* height image-pivot-y)]
        (assoc out
          :position-data (offset-vertices image-pivot-x image-pivot-y (:position-data out))
          :line-data (offset-vertices image-pivot-x image-pivot-y (:line-data out)))))))

(defn- geometry-uv-data
  [{:keys [indices vertex-coords flip-horizontal flip-vertical]}
   {:keys [atlas-rotated geometry-uv-region tex-coords]}]
  (let [[^double center-u ^double center-v ^double span-u ^double span-v]
        (or geometry-uv-region
            ;; Older frame providers only supply the four atlas corners.
            (let [[[^double u0 ^double v0] _ [^double u2 ^double v2]] tex-coords]
              [(* 0.5 (+ u0 u2)) (* 0.5 (+ v0 v2))
               (Math/abs (- u2 u0)) (Math/abs (- v2 v0))]))]
    ;; The driving geometry determines winding and positions for every sampler.
    ;; Undo its animation flip to recover the original normalized image point.
    (coll/into-> indices []
      (map
        (fn [index]
          (let [[^double x ^double y] (vertex-coords index)
                x (if flip-horizontal (- x) x)
                y (if flip-vertical (- y) y)]
            (vector-of :double
              (+ center-u
                 (* span-u
                    (if atlas-rotated y x)))
              (+ center-v
                 (* span-v
                    (if atlas-rotated (- x) y))))))))))

(defn secondary-texcoord-data
  "Returns one secondary sampler's attributes for the driving mesh."
  [primary-frame primary-vertex-data secondary-frame size-mode size slice9 pivot]
  (if-not secondary-frame
    ;; Keep a missing sampler in its slot and define every attribute for every
    ;; vertex. Scratch memory can still contain the previous draw's bytes.
    {:page-index 0
     :texture-transform (vector-of :double 0.0 0.0 0.0 0.0 0.0 0.0 0.0 0.0 0.0)
     :uv-data (mapv (constantly [0.0 0.0]) (:position-data primary-vertex-data))}
    (let [uv-data
          (cond
            (:use-geometries primary-frame)
            (geometry-uv-data primary-frame secondary-frame)

            (and primary-frame (= :size-mode-manual size-mode) (slice9/sliced? slice9))
            (:uv-data (slice9/vertex-data secondary-frame size slice9 pivot))

            :else
            (quad-uv-data secondary-frame))]
      {:page-index (:page-index secondary-frame 0)
       :texture-transform (tex-coords->texture-transform-2d (:tex-coords secondary-frame) (:atlas-rotated secondary-frame))
       :uv-data uv-data})))

;; animation

(defn- next-frame
  [frame playback frame-time ^long frame-count]
  (case playback
    :playback-none frame

    (:playback-once-forward :playback-loop-forward)
    (mod frame-time frame-count)

    (:playback-once-backward :playback-loop-backward)
    (- (dec frame-count) (long (mod frame-time frame-count)))

    (:playback-once-pingpong :playback-loop-pingpong)
    ;; Unwrap to frame-count + (frame-count - 2)
    (let [pingpong-frame-count (max (- (* frame-count 2) 2) 1)
          next-frame (long (mod frame-time pingpong-frame-count))]
      (if (< next-frame frame-count)
        next-frame
        (- (dec frame-count) (- next-frame frame-count) 1)))))

(defn step-animation
  [{:keys [^double t frame] :as state} ^double dt anim-data]
  (let [t' (+ t dt)
        time-per-frame (/ 1.0 (double (:fps anim-data)))
        frame-time (long (+ 0.5 (/ t' time-per-frame)))
        frame' (next-frame frame (:playback anim-data) frame-time (count (:frames anim-data)))]
    (assoc state :t t' :frame frame')))

(defn make-animation-updatable
  [node-id name anim-data]
  (when (seq anim-data)
    {:node-id       node-id
     :name          name
     :update-fn     (fn [state {:keys [dt]}]
                      (step-animation state dt anim-data))
     :initial-state {:t         0
                     :frame     0}}))

;; rendering

(def ^:const animation-preview-offset 40.0)

(defn animation-preview-size
  [camera viewport ^double image-width ^double image-height]
  (let [[sx sy _] (camera/scale-factor camera viewport)
        sx (double sx)
        sy (double sy)
        scaled-width (/ image-width sx)
        scaled-height (/ image-height sy)
        max-width (max 0.0 (- (double (:right viewport))
                              (double (:left viewport))
                              (* 2.0 animation-preview-offset)))
        max-height (max 0.0 (- (double (:bottom viewport))
                               (double (:top viewport))
                               (* 2.0 animation-preview-offset)))
        scale (min 1.0
                   (/ max-width scaled-width)
                   (/ max-height scaled-height))]
    [(* scaled-width scale) (* scaled-height scale)]))

(defn- animation-frame->vertex-floats
  [animation-frame world-transform]
  (let [size [(:width animation-frame)
              (:height animation-frame)]
        frame-vertex-data (frame-vertex-data animation-frame size :pivot-center)
        page-index (:page-index animation-frame 0)]
    (mapv (fn [positions uvs]
            (let [x (get positions 0)
                  y (get positions 1)
                  u (get uvs 0)
                  v (get uvs 1)]
              (gen-vertex world-transform x y u v page-index)))
          (:position-data frame-vertex-data)
          (:uv-data frame-vertex-data))))

(defn- anim-data->vbuf
  [anim-data frame-index world-transform]
  (let [animation-data (get-in anim-data [:frames frame-index])
        animation-vertices (animation-frame->vertex-floats animation-data world-transform)
        vertex-description (shaders/vertex-description animation-overlay-shader)
        ^VertexBuffer vbuf (vtx/make-vertex-buffer vertex-description :stream (count animation-vertices))
        buf (.buf vbuf)]
    (doseq [vertex animation-vertices]
      (vtx/buf-push-floats! buf vertex))
    (vtx/flip! vbuf)))

(defn- anim-data->vertex-count
  [anim-data frame-index]
  (let [anim-frame (get-in anim-data [:frames frame-index])]
    (if (:use-geometries anim-frame)
      (count (:indices anim-frame))
      6)))

(defn render-animation-overlay
  [^GL3 gl render-args renderables]
  (let [{:keys [camera viewport]} render-args
        world-pos (Vector3d. animation-preview-offset (- (double (:bottom viewport)) animation-preview-offset) 0.0)]
    (doseq [renderable renderables]
      (let [state (-> renderable :updatable :state)]
        (when-let [frame (:frame state)]
          (let [user-data (:user-data renderable)
                anim-data (:anim-data user-data)
                image-width (double (:width anim-data))
                image-height (double (:height anim-data))
                [scaled-width scaled-height] (animation-preview-size camera viewport image-width image-height)
                scaled-width (double scaled-width)
                scaled-height (double scaled-height)
                scale-m (doto (Matrix4d.)
                          (.setIdentity)
                          (.setM00 (/ scaled-width image-width))
                          (.setM11 (- (/ scaled-height image-height)))) ; flip
                world-transform (doto (Matrix4d.)
                                  (.setIdentity)
                                  (.setTranslation (Vector3d. (+ (.x world-pos) (* 0.5 scaled-width))
                                                              (- (.y world-pos) (* 0.5 scaled-height))
                                                              0.0))
                                  (.mul scale-m))
                vertex-count (anim-data->vertex-count anim-data frame)
                vbuf (anim-data->vbuf anim-data frame world-transform)]
            (when vbuf
              (let [vertex-binding (vtx/use-with ::animation vbuf animation-overlay-shader)
                    gpu-texture (:gpu-texture user-data)
                    x0 (.x world-pos)
                    y0 (.y world-pos)
                    x1 (+ x0 scaled-width)
                    y1 (- y0 scaled-height)
                    positions [[x0 y0]
                               [x0 y1]
                               [x1 y1]
                               [x1 y0]]]
                (render-util/render-color-quad! gl render-args ::animation-background colors/scene-background positions)
                (render-util/render-color-line-loop! gl render-args ::animation-outline colors/outline-color positions)
                (gl/with-gl-bindings gl render-args [animation-overlay-shader vertex-binding gpu-texture]
                  (shader/set-samplers-by-index animation-overlay-shader gl 0 (:texture-units gpu-texture))
                  (gl/gl-draw-arrays gl GL3/GL_TRIANGLES 0 vertex-count))))))))))
