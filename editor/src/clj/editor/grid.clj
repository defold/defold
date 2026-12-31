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

(ns editor.grid
  (:require [dynamo.graph :as g]
            [editor.camera :as c]
            [editor.colors :as colors]
            [editor.geom :as geom]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.vertex2 :as vtx]
            [editor.math :as math]
            [editor.prefs :as prefs]
            [editor.shaders :as shaders]
            [editor.types :as types]
            [editor.ui.settings-popup :as settings-popup]
            [util.array :as array]
            [util.coll :as coll])
  (:import [com.jogamp.opengl GL3]
           [editor.types AABB Camera]
           [java.util List]
           [javafx.scene Parent]
           [javax.vecmath Matrix3d Matrix4d Point3d Vector4d]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defonce ^List axes [:x :y :z])

(def x-axis-color colors/scene-grid-x-axis)
(def y-axis-color colors/scene-grid-y-axis)
(def z-axis-color colors/scene-grid-z-axis)

(def ^:private plane-shader shaders/infinity-grid-plane)

(def ^:private axes-shader shaders/infinity-grid-world-space)

(defn- plane-transform
  "Returns the transform from grid-local to world coordinates.

  In grid-local coordinates, x and y span the plane and z is its normal."
  ^Matrix4d [^long fixed-axis]
  (let [u-axis (long (mod (inc fixed-axis) 3))
        v-axis (long (mod (inc u-axis) 3))
        transform (Matrix4d.)]
    (.setElement transform u-axis 0 1.0)
    (.setElement transform v-axis 1 1.0)
    (.setElement transform fixed-axis 2 1.0)
    (.setElement transform 3 3 1.0)
    transform))

(defn- plane-bounds
  "Returns the AABB's [u-min v-min u-max v-max] in grid-local coordinates."
  [^AABB aabb ^long fixed-axis]
  (let [u-axis (long (mod (inc fixed-axis) 3))
        v-axis (long (mod (inc u-axis) 3))
        min-values (geom/as-array (types/min-p aabb))
        max-values (geom/as-array (types/max-p aabb))]
    [(aget min-values u-axis)
     (aget min-values v-axis)
     (aget max-values u-axis)
     (aget max-values v-axis)]))

(defn- plane-spacing
  "Returns [u-size v-size], the line spacing along both grid plane axes."
  [size-map ^long fixed-axis]
  (let [u-axis (long (mod (inc fixed-axis) 3))
        v-axis (long (mod (inc u-axis) 3))]
    [(get size-map (nth axes u-axis))
     (get size-map (nth axes v-axis))]))

(defn- plane-vertex-data
  "Returns a quad padded by one grid cell on every side.

  The padding lets the shader draw the full width of the outer lines."
  [[u-min v-min u-max v-max] [u-size v-size]]
  (let [u-size (double u-size)
        v-size (double v-size)
        u-min (- (double u-min) u-size)
        v-min (- (double v-min) v-size)
        u-max (+ (double u-max) u-size)
        v-max (+ (double v-max) v-size)]
    [[u-min v-min 0.0] [u-max v-min 0.0] [u-max v-max 0.0]
     [u-min v-min 0.0] [u-max v-max 0.0] [u-min v-max 0.0]]))

(defn- into-colored-vertices!
  [vertices positions color]
  (let [[r g b a] color]
    (reduce (fn [vertices [x y z]]
              (conj! vertices [x y z r g b a]))
            vertices
            positions)))

(defn- primary-axis-vertex-data
  [^AABB aabb options]
  (let [{:keys [axes-colors active-plane]} options
        min-p (types/min-p aabb)
        max-p (types/max-p aabb)]
    (persistent!
      (cond-> (transient [])
        (not= active-plane :x)
        (into-colored-vertices! [[(.x min-p) 0.0 0.0]
                                 [(.x max-p) 0.0 0.0]]
                                (or (:x axes-colors) x-axis-color))

        (not= active-plane :y)
        (into-colored-vertices! [[0.0 (.y min-p) 0.0]
                                 [0.0 (.y max-p) 0.0]]
                                (or (:y axes-colors) y-axis-color))

        (not= active-plane :z)
        (into-colored-vertices! [[0.0 0.0 (.z min-p)]
                                 [0.0 0.0 (.z max-p)]]
                                (or (:z axes-colors) z-axis-color))))))

(defn- make-grid-vertex-buffer
  [shader vertex-data]
  (let [vertex-description (shaders/vertex-description shader)

        vertex-buffer
        (vtx/make-vertex-buffer vertex-description :stream (count vertex-data))

        byte-buffer (vtx/buf vertex-buffer)
        float-buffer (.asFloatBuffer byte-buffer)]
    (doseq [vertex vertex-data]
      (.put float-buffer (float-array vertex)))
    (.position byte-buffer (* (.position float-buffer) Float/BYTES))
    (vtx/flip! vertex-buffer)))

(def ^:private ^:const fade-start-scale 3.0)

(def ^:private ^:const fade-end-scale 5.0)

(defn- focus-distance
  ^double [camera]
  (let [^Vector4d focus (:focus-point camera)
        ^Point3d position (:position camera)]
    (.distance position (Point3d. (.x focus) (.y focus) (.z focus)))))

(defn grid-fog-parameters
  "Returns the perspective grid's fade distances, scaled by the focus distance."
  ^floats [camera]
  (if (= :perspective (:type camera))
    (let [distance (focus-distance camera)]
      (array/of-floats (* fade-start-scale distance) (* fade-end-scale distance) 1.0 0.0))
    (array/of-floats 0.0 1.0 0.0 0.0)))

(defn- perspective-grid-aabb
  "Returns the camera-centered box containing the perspective grid's fade area."
  [camera]
  (let [^Point3d position (:position camera)
        radius (* fade-end-scale (focus-distance camera))]
    (types/->AABB (Point3d. (- (.x position) radius) (- (.y position) radius) (- (.z position) radius))
                  (Point3d. (+ (.x position) radius) (+ (.y position) radius) (+ (.z position) radius)))))

(defn- grid-tier-alpha
  ^double [^double view-alignment ^double ratio options is-2d]
  (let [{:keys [^double opacity auto-scale]} options
        alignment (Math/abs view-alignment)
        alignment (cond-> alignment (not is-2d) (max 0.5))
        lod-fade (min 1.0 (* 2.0 ratio))]
    (cond-> opacity auto-scale (* lod-fade alignment))))

(defn- grid-tier-uniform
  "Packs the line spacing along both plane axes and the tier opacity."
  ^floats [[u-size v-size] alpha]
  (array/of-floats (float u-size) (float v-size) (float alpha) 0.0))

(defn- grid-bounds-uniform
  ^floats [[u-min v-min u-max v-max]]
  (array/of-floats (float u-min) (float v-min) (float u-max) (float v-max)))

(defn render-scaled-grids
  [^GL3 gl render-args renderables _count]
  (let [renderable (first renderables)
        {:keys [camera grids options]} (:user-render-data renderable)
        {:keys [aabbs ratios sizes]} grids
        fixed-axis (long (:plane grids))
        [r g b] (:color options)
        ^Matrix4d view-matrix (:view render-args)
        view-alignment (.getElement view-matrix 2 (int fixed-axis))
        is-2d (c/mode-2d? camera)

        fade-aabb
        (when (= :perspective (:type camera))
          (perspective-grid-aabb camera))

        render-args
        (cond-> (assoc render-args
                  :grid-color (array/of-floats (float r) (float g) (float b) 1.0)
                  :fog-parameters (grid-fog-parameters camera))

          (not is-2d)
          (merge (math/derive-render-transforms (plane-transform fixed-axis)
                                                view-matrix
                                                (c/camera-projection-matrix camera)
                                                geom/Identity4d)))

        axes-aabb (or fade-aabb (apply geom/aabb-union aabbs))
        axes-data (primary-axis-vertex-data axes-aabb options)
        axes-buffer (make-grid-vertex-buffer axes-shader axes-data)
        axes-binding (vtx/use-with ::grid-axes axes-buffer axes-shader)]
    (when-not is-2d
      (gl/gl-enable gl GL3/GL_DEPTH_TEST)
      (.glDepthFunc gl GL3/GL_LEQUAL)
      (gl/gl-enable gl GL3/GL_DEPTH_CLAMP)
      (gl/gl-enable gl GL3/GL_POLYGON_OFFSET_FILL)
      (.glPolygonOffset gl -1.0 -4.0))
    (try
      (doseq [[tier-index request-id] [[0 ::grid-plane-small] [1 ::grid-plane-large]]
              :let [size-map (nth sizes tier-index)]
              :when size-map]
        (let [ratio (nth ratios tier-index)
              alpha (grid-tier-alpha view-alignment ratio options is-2d)
              aabb (or fade-aabb (nth aabbs tier-index))
              bounds (plane-bounds aabb fixed-axis)
              [^double u-min ^double v-min ^double u-max ^double v-max] bounds]
          (when (and (pos? alpha) (< u-min u-max) (< v-min v-max))
            (let [spacing (plane-spacing size-map fixed-axis)

                  tier-render-args
                  (assoc render-args
                    :grid-tier (grid-tier-uniform spacing alpha)
                    :grid-bounds (grid-bounds-uniform bounds))

                  plane-data (plane-vertex-data bounds spacing)
                  plane-buffer (make-grid-vertex-buffer plane-shader plane-data)

                  plane-binding
                  (vtx/use-with request-id plane-buffer plane-shader)]
              (gl/with-gl-bindings gl tier-render-args [plane-shader plane-binding]
                (gl/gl-draw-arrays gl GL3/GL_TRIANGLES 0 (count plane-buffer)))))))
      (gl/with-gl-bindings gl render-args [axes-shader axes-binding]
        (gl/gl-draw-arrays gl GL3/GL_LINES 0 (count axes-buffer)))
      (finally
        (when-not is-2d
          (gl/gl-disable gl GL3/GL_POLYGON_OFFSET_FILL)
          (gl/gl-disable gl GL3/GL_DEPTH_CLAMP)
          (.glDepthFunc gl GL3/GL_LESS)
          (gl/gl-disable gl GL3/GL_DEPTH_TEST))))))

(g/defnk produce-renderable
  [camera grids merged-options]
  {pass/infinity-grid ; Grid lines stretching to infinity. Not depth-clipped to frustum.
   [{:world-transform (plane-transform (:plane grids))
     :tags #{:grid}
     :render-fn render-scaled-grids
     :user-render-data {:camera camera
                        :grids grids
                        :options merged-options}}]})

(defn frustum-plane-projection
  [^Vector4d plane1 ^Vector4d plane2 plane]
  (let [nx (if (= plane 0) 1.0 0.0)
        ny (if (= plane 1) 1.0 0.0)
        nz (if (= plane 2) 1.0 0.0)
        m (Matrix3d. nx          ny          nz
                     (.x plane1) (.y plane1) (.z plane1)
                     (.x plane2) (.y plane2) (.z plane2))
        v (Point3d. 0.0 (- (.w plane1)) (- (.w plane2)))
        det (.determinant m)]
    (if (< (Math/abs det) 1e-10)
      (Point3d. 0.0 0.0 0.0)
      (do (.invert m)
          (.transform m v)
          v))))

(defn orthographic-aabb
  [planes plane]
  (-> geom/null-aabb
      (geom/aabb-incorporate (frustum-plane-projection (nth planes 0) (nth planes 2) plane))
      (geom/aabb-incorporate (frustum-plane-projection (nth planes 0) (nth planes 3) plane))
      (geom/aabb-incorporate (frustum-plane-projection (nth planes 1) (nth planes 2) plane))
      (geom/aabb-incorporate (frustum-plane-projection (nth planes 1) (nth planes 3) plane))))

(defn grid-ratio [extent]
  (if-not (pos? ^double extent)
    1.0
    (let [exp (Math/log10 extent)]
      (- 1.0 (- exp (Math/floor exp))))))

(defn- normalize ^double
  [^double v ^double scale] ^double
  (Math/pow 10 (- (Math/floor (Math/log10 v)) scale)))

(defn small-grid-axis-size [^double extent ^double size] (* (/ size (normalize size 1)) (normalize extent 2)))
(defn large-grid-axis-size [^double extent ^double size] (* (/ size (normalize size 1)) (normalize extent 1)))

(defn grid-snap-down [^double a ^double sz] (* sz (Math/floor (/ a sz))))
(defn grid-snap-up   [^double a ^double sz] (* sz (Math/ceil  (/ a sz))))

(defn grid-size
  [size auto-scale extent grid-axis-size-fn]
  (into {}
        (map (fn [[k ^double v]]
               [k (max v (cond->> v auto-scale ^double (grid-axis-size-fn extent)))])
             size)))

(defn snap-out-to-grid
  [^AABB aabb size]
  (types/->AABB (Point3d. (grid-snap-down (-> aabb types/min-p .x) (:x size))
                          (grid-snap-down (-> aabb types/min-p .y) (:y size))
                          (grid-snap-down (-> aabb types/min-p .z) (:z size)))
                (Point3d. (grid-snap-up (-> aabb types/max-p .x) (:x size))
                          (grid-snap-up (-> aabb types/max-p .y) (:y size))
                          (grid-snap-up (-> aabb types/max-p .z) (:z size)))))

(defn fov->grid-size
  ^double [^double fov]
  (-> fov
      (min 175.0)
      (* 0.5)
      (math/deg->rad)
      (Math/tan)))

(defn perspective-aabb
  [camera]
  (let [^Point3d focus-position (c/camera-focus-point camera)
        distance (.distance focus-position (:position camera))
        width (* 2.0 distance (fov->grid-size (:fov-x camera)))
        height (* 2.0 distance (fov->grid-size (:fov-y camera)))
        x (.x focus-position)
        y (.y focus-position)
        z (.z focus-position)]
    (types/->AABB (Point3d. (- x width) (- y height) (- z width))
                  (Point3d. (+ x width) (+ y height) (+ z width)))))

(def ^:private ^:const perspective-lod-scale 1.5)

(g/defnk produce-grids
  [camera merged-options]
  (let [{:keys [size active-plane auto-scale]} merged-options
        plane (.indexOf axes active-plane)
        perspective (= :perspective (:type camera))

        aabb
        (if perspective
          (perspective-aabb camera)
          (orthographic-aabb (c/viewproj-frustum-planes camera) plane))

        extent (geom/as-array (geom/aabb-extent aabb))
        _ (aset-double extent plane Double/POSITIVE_INFINITY)

        smallest-extent
        (cond-> (double (reduce min extent))
          perspective (* perspective-lod-scale))

        first-grid-ratio (grid-ratio smallest-extent)

        grid-size-small
        (grid-size size auto-scale smallest-extent small-grid-axis-size)

        grid-size-large
        (when auto-scale
          (grid-size size auto-scale smallest-extent large-grid-axis-size))]
    {:ratios [first-grid-ratio (- 1.0 ^double first-grid-ratio)]
     :sizes [grid-size-small grid-size-large]
     :aabbs (cond-> [(snap-out-to-grid aabb grid-size-small)]
              grid-size-large
              (conj (snap-out-to-grid aabb grid-size-large)))
     :plane plane}))

(defn- grid-mode
  "Returns :grid-2d or :grid-3d depending on camera projection mode"
  [camera]
  (if (c/mode-2d? camera) :grid-2d :grid-3d))

(defn- get-grid-pref [prefs camera path]
  (prefs/get prefs (into [:scene (grid-mode camera)] path)))

(defn- set-grid-pref! [prefs camera path value]
  (prefs/set! prefs (into [:scene (grid-mode camera)] path) value))

(g/defnk produce-merged-options
  [prefs camera active-planes options]
  (merge (if prefs (get-grid-pref prefs camera []) {})
         (some->> (get active-planes (grid-mode camera)) (hash-map :active-plane))
         {:auto-scale true}
         options))

(g/defnode Grid
  (property prefs g/Any)
  (property active-planes g/Any)

  (input camera Camera)

  (output options g/Any (g/constantly nil))
  (output merged-options g/Any produce-merged-options)
  (output grids g/Any :cached produce-grids)
  (output renderable pass/RenderData :cached produce-renderable))

(defn- set-active-plane! [grid-id camera active-plane]
  (g/transact
    {:undoable false}
    (if active-plane
      (g/update-property grid-id :active-planes assoc (grid-mode camera) active-plane)
      (g/update-property grid-id :active-planes dissoc (grid-mode camera)))))

(defn sync-active-plane!
  [grid-id plane]
  (g/let-ec [prefs (g/node-value grid-id :prefs evaluation-context)
             camera (g/node-value grid-id :camera evaluation-context)
             options (g/node-value grid-id :options evaluation-context)]
    (when (and (not (c/mode-2d? camera))
               (not (contains? options :active-plane))
               (get-grid-pref prefs camera [:sync-plane-to-view]))
      (set-active-plane! grid-id camera plane))))

(defn- invalidate-grids! [app-view]
  (g/let-ec [scene-view-id (g/node-value app-view :active-view evaluation-context)
             grid-id (g/node-value scene-view-id :grid evaluation-context)]
    (g/transact
      {:undoable false}
      (g/invalidate-output grid-id :grids))))

(defn show-settings! [^Parent owner app-view prefs keymap localization]
  (g/let-ec [scene-view-id (g/node-value app-view :active-view evaluation-context)
             grid (g/node-value scene-view-id :grid evaluation-context)
             camera (g/node-value grid :camera evaluation-context)
             ignored-keys (set (coll/keys (g/node-value grid :options evaluation-context)))
             active-plane (:active-plane (g/node-value grid :merged-options evaluation-context))]
    (let [value-changed-fn (fn [k v]
                             (set-grid-pref! prefs camera [k] v)
                             (invalidate-grids! app-view))

          all-descriptors
          [{:type :reset-all
            :on-reset (fn [swap-state]
                        (prefs/reset-path! prefs [:scene (grid-mode camera)])
                        (set-active-plane! grid camera nil)
                        (swap-state merge (get-grid-pref prefs camera []))
                        (invalidate-grids! app-view))}
           {:key :size :type :vec3-floats
            :value (get-grid-pref prefs camera [:size])
            :on-value-changed (partial value-changed-fn :size)}
           {:key :active-plane :type :vec3-toggle :label "scene-popup.grid.plane"
            :value active-plane
            :on-value-changed (fn on-active-plane-changed [v]
                                (set-grid-pref! prefs camera [:active-plane] v)
                                (set-active-plane! grid camera v))}
           (when-not (or (c/mode-2d? camera) (contains? ignored-keys :active-plane))
             {:key :sync-plane-to-view :type :toggle :label "scene-popup.grid.sync-plane-to-view"
              :value (get-grid-pref prefs camera [:sync-plane-to-view])
              :on-value-changed #(set-grid-pref! prefs camera [:sync-plane-to-view] %)})
           {:key :color :type :color :label "scene-popup.grid.color"
            :value (get-grid-pref prefs camera [:color])
            :on-value-changed (partial value-changed-fn :color)}
           {:key :opacity :type :slider :label "scene-popup.grid.opacity" :min 0.0 :max 1.0
            :value (get-grid-pref prefs camera [:opacity])
            :on-value-changed (partial value-changed-fn :opacity)
            :slider-value->string (fn [^double v]
                                    (str (Math/round (* v 100)) "%"))}]

          descriptors (filterv #(and % (not (contains? ignored-keys (:key %)))) all-descriptors)

          initial-state (into {} (keep #(when-let [k (:key %)] [k (:value %)])) descriptors)]
      (settings-popup/show! owner keymap localization initial-state 240 descriptors))))
