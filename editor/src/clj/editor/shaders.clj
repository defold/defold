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

(ns editor.shaders
  (:require [editor.gl.shader :as shader]
            [editor.graphics.types :as graphics.types]
            [util.coll :as coll]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn vertex-description [editor-shader]
  {:post [(graphics.types/vertex-description? %)]}
  (::vertex-description editor-shader))

(defn- editor-shader
  "Creates a classpath shader with a vertex description.

  The optional :attributes map is keyed by GLSL attribute name. Each entry
  can override :data-type and :normalize for the vertex data while preserving
  the shader's reflected input type, location and component count."
  [{:keys [attributes] :as opts} & shader-paths]
  (let [shader-opts (dissoc opts :attributes)
        shader (apply shader/classpath-shader shader-opts shader-paths)
        attribute-reflection-infos (shader/attribute-reflection-infos shader)]
    (doseq [[attribute-name settings] attributes]
      (assert (coll/any? #(= attribute-name (:name %)) attribute-reflection-infos))
      (assert (coll/every? #{:data-type :normalize} (coll/keys settings))))
    (let [attribute-infos
          (if-not attributes
            attribute-reflection-infos
            (mapv #(coll/merge % (get attributes (:name %)))
                  attribute-reflection-infos))

          vertex-description
          (graphics.types/make-vertex-description attribute-infos)]
      (assoc shader ::vertex-description vertex-description))))

(def basic-color-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-color.vp"
    "shaders/basic-color.fp"))

(def basic-color-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-color.vp"
    "shaders/basic-color.fp"))

(def basic-color-straight-alpha-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-color-straight-alpha.vp"
    "shaders/basic-color.fp"))

(def basic-color-straight-alpha-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-color-straight-alpha.vp"
    "shaders/basic-color.fp"))

(def basic-texture-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-texture.vp"
    "shaders/basic-texture.fp"))

(def basic-texture-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture.vp"
    "shaders/basic-texture.fp"))

(def basic-texture-tone-mapped-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture.vp"
    "shaders/basic-texture-tone-mapped.fp"))

(def basic-texture-color-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-texture-color.vp"
    "shaders/basic-texture-color.fp"))

(def basic-texture-color-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture-color.vp"
    "shaders/basic-texture-color.fp"))

(def basic-texture-color-straight-alpha-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-texture-color-straight-alpha.vp"
    "shaders/basic-texture-color.fp"))

(def basic-texture-color-straight-alpha-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture-color-straight-alpha.vp"
    "shaders/basic-texture-color.fp"))

(def basic-texture-paged-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-texture-paged.vp"
    "shaders/basic-texture-paged.fp"))

(def basic-texture-paged-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture-paged.vp"
    "shaders/basic-texture-paged.fp"))

(def basic-texture-paged-color-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/basic-texture-paged-color.vp"
    "shaders/basic-texture-paged-color.fp"))

(def basic-texture-paged-color-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/basic-texture-paged-color.vp"
    "shaders/basic-texture-paged-color.fp"))

(def cubemap-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_view_proj" :view-proj
                "mtx_world" :world
                "camera_position" :camera-position}}
    "shaders/cubemap.vp"
    "shaders/cubemap.fp"))

(def infinity-grid-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj
                "mtx_world_view" :world-view
                "fog_color" :fog-color
                "fog_parameters" :fog-parameters}}
    "shaders/infinity-grid.vp"
    "shaders/infinity-grid.fp"))

(def infinity-grid-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj
                "mtx_world_view" :view
                "fog_color" :fog-color
                "fog_parameters" :fog-parameters}}
    "shaders/infinity-grid.vp"
    "shaders/infinity-grid.fp"))

(def infinity-grid-plane
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj
                "mtx_world_view" :world-view
                "grid_color" :grid-color
                "grid_small" :grid-small
                "grid_large" :grid-large
                "fog_color" :fog-color
                "fog_parameters" :fog-parameters}}
    "shaders/infinity-grid-plane.vp"
    "shaders/infinity-grid-plane.fp"))

(def mesh-preview-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_view" :view
                "mtx_proj" :projection}}
    "shaders/mesh-preview.vp"
    "shaders/mesh-preview.fp"))

(def scene-shape-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/scene-shape.vp"
    "shaders/uniform-color.fp"))

(def ^:private selection-attributes
  {"id_color" {:data-type :type-unsigned-byte
               :normalize true}})

(def selection-attribute-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :attributes selection-attributes
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/selection-attribute.vp"
    "shaders/selection-attribute.fp"))

(def selection-attribute-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :attributes selection-attributes
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/selection-attribute.vp"
    "shaders/selection-attribute.fp"))

(def selection-attribute-paged-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :attributes selection-attributes
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/selection-attribute-paged.vp"
    "shaders/selection-attribute-paged.fp"))

(def selection-attribute-paged-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :attributes selection-attributes
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/selection-attribute-paged.vp"
    "shaders/selection-attribute-paged.fp"))

(def selection-color-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj
                "color" :id-color}}
    "shaders/uniform-color.vp"
    "shaders/uniform-color.fp"))

(def selection-instance-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :attributes selection-attributes
     :uniforms {"mtx_view_proj" :view-proj}}
    "shaders/selection-instance.vp"
    "shaders/selection-instance.fp"))

(def selection-instance-paged-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :attributes selection-attributes
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_view_proj" :view-proj}}
    "shaders/selection-instance-paged.vp"
    "shaders/selection-instance-paged.fp"))

(def selection-uniform-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj
                "id_color" :id-color}}
    "shaders/selection-uniform.vp"
    "shaders/selection-uniform.fp"))

(def selection-uniform-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj
                "id_color" :id-color}}
    "shaders/selection-uniform.vp"
    "shaders/selection-uniform.fp"))

(def selection-uniform-paged-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :world-view-proj
                "id_color" :id-color}}
    "shaders/selection-uniform-paged.vp"
    "shaders/selection-uniform-paged.fp"))

(def selection-uniform-paged-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :max-page-count shader/max-array-samplers
     :uniforms {"mtx_world_view_proj" :view-proj
                "id_color" :id-color}}
    "shaders/selection-uniform-paged.vp"
    "shaders/selection-uniform-paged.fp"))

(def uniform-color-local-space
  (editor-shader
    {:coordinate-space :coordinate-space-local
     :uniforms {"mtx_world_view_proj" :world-view-proj}}
    "shaders/uniform-color.vp"
    "shaders/uniform-color.fp"))

(def uniform-color-world-space
  (editor-shader
    {:coordinate-space :coordinate-space-world
     :uniforms {"mtx_world_view_proj" :view-proj}}
    "shaders/uniform-color.vp"
    "shaders/uniform-color.fp"))
