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

(ns editor.label
  (:require [dynamo.graph :as g]
            [editor.build-target :as bt]
            [editor.colors :as colors]
            [editor.defold-project :as project]
            [editor.font :as font]
            [editor.geom :as geom]
            [editor.gl :as gl]
            [editor.gl.light :as light]
            [editor.gl.pass :as pass]
            [editor.gl.shader :as shader]
            [editor.gl.texture :as texture]
            [editor.gl.vertex2 :as vtx]
            [editor.graph-util :as gu]
            [editor.localization :as localization]
            [editor.material :as material]
            [editor.properties :as properties]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.scene :as scene]
            [editor.scene-picking :as scene-picking]
            [editor.shaders :as shaders]
            [editor.types :as types]
            [editor.validation :as validation]
            [editor.workspace :as workspace]
            [util.coll :as coll :refer [pair]]
            [util.murmur :as murmur])
  (:import [com.dynamo.gamesys.proto Label$LabelDesc Label$LabelDesc$BlendMode Label$LabelDesc$Pivot]
           [com.jogamp.opengl GL GL3]
           [editor.gl.shader ShaderLifecycle]))

(set! *warn-on-reflection* true)

(def label-icon "icons/32/Icons_39-GUI-Text-node.png")
(def ^:private font-message (properties/label-message :label :font))
(def ^:private material-message (properties/label-message :material))

; Render assets

(vtx/defvertex color-vtx
  (vec3 position)
  (vec4 color))

(def shader shaders/basic-color-straight-alpha-world-space)

(def line-shader shader)

(def id-shader shaders/uniform-color-world-space)

; Vertex generation

(defn- gen-lines-vb
  [renderables]
  (let [vcount (transduce (map (fn [{:keys [user-data selected]}]
                                 (count (or (when selected (:selected-line-data user-data)) (:line-data user-data)))))
                          + renderables)]
    (when (pos? vcount)
      (vtx/flip! (reduce (fn [vb {:keys [world-transform user-data selected] :as renderable}]
                           (let [line-data (or (when selected (:selected-line-data user-data)) (:line-data user-data))
                                 line-color (:line-color user-data)
                                 [r g b a] (or line-color (colors/renderable-outline-color renderable))]
                             (reduce (fn [vb [x y z]]
                                       (color-vtx-put! vb x y z r g b a))
                                     vb
                                     (geom/transf-p world-transform line-data))))
                         (->color-vtx vcount)
                         renderables)))))

(defn render-lines [^GL3 gl render-args renderables rcount]
  (when-let [vb (gen-lines-vb renderables)]
    (let [vertex-binding (vtx/use-with ::lines vb line-shader)]
      (gl/with-gl-bindings gl render-args [line-shader vertex-binding]
        (gl/gl-draw-arrays gl GL/GL_LINES 0 (count vb))))))

(defn- gen-render-data [^GL3 gl renderables render-args material-shader]
  (let [user-data (get-in renderables [0 :user-data])
        font-data (get-in user-data [:text-data :font-data])

        text-entries
        (mapv (fn [renderable]
                (let [text-data (get-in renderable [:user-data :text-data])
                      alpha (get-in text-data [:color 3])

                      animation-time
                      (get-in renderable [:updatable :state :t] 0.0)]
                  (-> text-data
                      (assoc :world-transform (:world-transform renderable)
                             :animation-time animation-time)
                      (update-in [:outline 3] * alpha)
                      (update-in [:shadow 3] * alpha))))
              renderables)

        node-ids (into #{} (map :node-id) renderables)]
    (when font-data
      (font/request-render-data gl node-ids font-data text-entries render-args material-shader))))

(defn render-tris [^GL3 gl render-args renderables rcount]
  (let [renderable (first renderables)
        user-data (:user-data renderable)
        font-data (get-in user-data [:text-data :font-data])
        gpu-texture (or (get user-data :gpu-texture) @texture/white-pixel)
        render-pass (:pass render-args)
        material-shader (or (:material-shader user-data) shader)
        {vb :vertex-buffer effect-texture :effect-texture} (gen-render-data gl renderables render-args material-shader)
        vcount (count vb)]
    (when (> vcount 0)
      (condp = render-pass
        pass/transparent
        (let [blend-mode (get user-data :blend-mode)
              shader material-shader
              vertex-binding (vtx/use-with ::tris vb shader)]
          (gl/with-gl-bindings gl render-args (into [shader vertex-binding gpu-texture effect-texture] (:vector-textures font-data))
            (when effect-texture
              (shader/set-samplers-by-name shader gl "font_effects" (:texture-units effect-texture)))
            (light/bind-preview-lights-for-shader! gl shader render-args)
            (gl/set-blend-mode gl blend-mode)
            (gl/gl-draw-arrays gl GL/GL_TRIANGLES 0 vcount)
            (.glBlendFunc gl GL/GL_SRC_ALPHA GL/GL_ONE_MINUS_SRC_ALPHA)))

        pass/selection
        (let [id-shader (or (:selection-shader font-data) id-shader)
              vertex-binding (vtx/use-with ::tris-selection vb id-shader)]
          (gl/with-gl-bindings gl (assoc render-args :id (scene-picking/renderable-picking-id-uniform renderable)) (into [id-shader vertex-binding gpu-texture] (:vector-textures font-data))
            (when-not (:vector? font-data)
              (shader/set-uniform id-shader gl "color" (scene-picking/renderable-picking-id-uniform renderable)))
            (gl/gl-draw-arrays gl GL/GL_TRIANGLES 0 vcount)))))))

; Node defs

(defn- pivot->h-align [pivot]
  (case pivot
    (:pivot-e :pivot-ne :pivot-se) :right
    (:pivot-center :pivot-n :pivot-s) :center
    (:pivot-w :pivot-nw :pivot-sw) :left))

(defn- pivot->v-align [pivot]
  (case pivot
    (:pivot-ne :pivot-n :pivot-nw) :top
    (:pivot-e :pivot-center :pivot-w) :middle
    (:pivot-se :pivot-s :pivot-sw) :bottom))

(defn- pivot-offset [pivot size]
  (let [h-align (pivot->h-align pivot)
        v-align (pivot->v-align pivot)
        xs (case h-align
             :right -1.0
             :center -0.5
             :left 0.0)
        ys (case v-align
             :top -1.0
             :middle -0.5
             :bottom 0.0)]
    (mapv * size [xs ys 1])))

(g/defnk produce-save-value [text size color outline shadow leading tracking pivot blend-mode line-break font material font-size style
                             arc-radius arc-angle]
  (protobuf/make-map-without-defaults Label$LabelDesc
    :text text
    :style style
    :size (protobuf/vector3->vector4-zero size)
    :color color
    :outline outline
    :shadow shadow
    :leading leading
    :tracking tracking
    :arc-radius arc-radius
    :arc-angle arc-angle
    :pivot pivot
    :blend-mode blend-mode
    :line-break line-break
    :font (resource/resource->proj-path font)
    :material (resource/resource->proj-path material)
    :font-size font-size))

(g/defnk produce-scene
  [_node-id aabb size gpu-texture material-shader blend-mode pivot text-data arc-data arc-active]
  (let [scene
        {:node-id _node-id
         :aabb aabb
         :updatable (font/make-text-animation-updatable
                      _node-id "Label" (:text-layout text-data))}

        font-map (get-in text-data [:font-data :font-map])
        material-shader (cond-> material-shader
                          (get-in text-data [:font-data :vector?]) font/with-vector-samplers)
        texture-recip-uniform (some-> font-map font/get-texture-recip-uniform)
        material-shader (assoc-in material-shader [:uniforms "texture_size_recip"] texture-recip-uniform)]
    (if text-data
      (let [[w h _] size
            offset (pivot-offset pivot size)
            lines (if arc-active
                    (:line-data arc-data)
                    (mapv conj (apply concat (take 4 (partition 2 1 (cycle (geom/transl offset [[0 0] [w 0] [w h] [0 h]]))))) (repeat 0)))]
        (assoc scene :renderable {:render-fn render-tris
                                  :tags #{:text}
                                  :batch-key {:blend-mode blend-mode :gpu-texture gpu-texture :material-shader material-shader}
                                  :select-batch-key _node-id
                                  :user-data {:material-shader material-shader
                                              :blend-mode blend-mode
                                              :gpu-texture gpu-texture
                                              :line-data lines
                                              :text-data text-data}
                                  :passes [pass/transparent pass/selection]}
               :children [(cond-> {:node-id _node-id
                                   :aabb aabb
                                   :renderable {:render-fn render-lines
                                                :tags #{:text :outline}
                                                :batch-key ::outline
                                                :user-data {:line-data lines
                                                            :selected-line-data (:selected-line-data arc-data)}
                                                :passes [pass/outline]}}
                            arc-active
                            (assoc :selection-id _node-id))]))
      scene)))

(defn- build-label [resource dep-resources user-data]
  (let [pb (:proto-msg user-data)
        pb (reduce #(assoc %1 (first %2) (second %2)) pb (map (fn [[label res]] [label (resource/proj-path (get dep-resources res))]) (:dep-resources user-data)))]
    {:resource resource :content (protobuf/map->bytes Label$LabelDesc pb)}))

(defn- font-size-error [node-id font-style-info font-size]
  (when (:vector? font-style-info)
    (validation/prop-error :fatal node-id :font-size validation/prop-zero-or-below? font-size (properties/label-message :label :font-size))))

(g/defnk produce-build-targets [_node-id resource font material save-value dep-build-targets font-style-info ^:try markup-error style font-size arc-error]
  (or arc-error
      (font-size-error _node-id font-style-info font-size)
      (font/style-error _node-id font-style-info style)
      (when (g/error-fatal? markup-error) markup-error)
      (when-let [errors (->> [[font :font font-message]
                              [material :material material-message]]
                             (keep (fn [[v prop-kw name]]
                                     (validation/prop-error :fatal _node-id prop-kw validation/prop-nil? v name)))
                             not-empty)]
        (g/error-aggregate errors))
      (let [dep-build-targets (into [] coll/flatten-xf dep-build-targets)
            deps-by-source (into {}
                                 (map #(let [res (:resource %)]
                                         (pair (:resource res) res)))
                                 dep-build-targets)
            dep-resources (mapv (fn [[label resource]]
                                  (pair label (get deps-by-source resource)))
                                [[:font font] [:material material]])]
        [(bt/with-content-hash
           {:node-id _node-id
            :resource (workspace/make-build-resource resource)
            :build-fn build-label
            :user-data {:proto-msg (assoc save-value :style-hash (if (= "" style) 0 (murmur/hash64 style)))
                        :dep-resources dep-resources}
            :deps dep-build-targets})])))

(g/defnode LabelNode
  (inherits resource-node/ResourceNode)

  ;; Stop applying the old scale to new components after a successful save.
  (property legacy-scale types/Vec3 ; Nil is valid default.
            (value (g/fnk [legacy-scale source-value]
                     ;; Non-editable nodes release their source-value after a
                     ;; successful load. Keep the legacy scale available to
                     ;; components loaded later until a saved source-value
                     ;; confirms that the scale has been removed.
                     (when (or (nil? source-value) (:scale source-value))
                       legacy-scale)))
            (dynamic visible (g/constantly false)))

  (property text g/Str (default (protobuf/default Label$LabelDesc :text))
            (dynamic edit-type (g/constantly {:type :multi-line-text}))
            (dynamic error (g/fnk [markup-error] markup-error))
            (dynamic label (properties/label-dynamic :label :text))
            (dynamic tooltip (properties/tooltip-dynamic :label :text)))
  (property size types/Vec3 ; Required protobuf field.
            (dynamic read-only? (g/fnk [arc-active] arc-active))
            (dynamic label (properties/label-dynamic :label :size))
            (dynamic tooltip (properties/tooltip-dynamic :label :size)))
  (property arc-radius g/Num (default (protobuf/default Label$LabelDesc :arc-radius))
            (dynamic error (g/fnk [_node-id arc-radius] (font/arc-property-error _node-id :arc-radius arc-radius [(- Float/MAX_VALUE) Float/MAX_VALUE])))
            (dynamic label (properties/label-dynamic :label :arc-radius))
            (dynamic tooltip (properties/tooltip-dynamic :label :arc-radius)))
  (property arc-angle g/Num (default (protobuf/default Label$LabelDesc :arc-angle))
            (dynamic edit-type (g/constantly font/arc-angle-edit-type))
            (dynamic error (g/fnk [_node-id arc-angle] (font/arc-property-error _node-id :arc-angle arc-angle [0.0 360.0])))
            (dynamic label (properties/label-dynamic :label :arc-angle))
            (dynamic tooltip (properties/tooltip-dynamic :label :arc-angle)))
  (property font-size g/Num (default (protobuf/default Label$LabelDesc :font-size))
            (dynamic visible (g/fnk [^:try font-style-info]
                               (and (not (g/error-value? font-style-info))
                                    (boolean (:vector? font-style-info)))))
            (dynamic error (g/fnk [_node-id font-size font-style-info]
                             (font-size-error _node-id font-style-info font-size)))
            (dynamic label (properties/label-dynamic :label :font-size)))
  (property color types/Color (default (protobuf/default Label$LabelDesc :color))
            (dynamic label (properties/label-dynamic :label :color))
            (dynamic tooltip (properties/tooltip-dynamic :label :color)))
  (property outline types/Color (default (protobuf/default Label$LabelDesc :outline))
            (dynamic read-only? (g/fnk [^:try font-style-info]
                                  (or (g/error-value? font-style-info)
                                      (not (font/supports-effect? font-style-info :outline)))))
            (dynamic label (properties/label-dynamic :label :outline))
            (dynamic tooltip (properties/tooltip-dynamic :label :outline)))
  (property shadow types/Color (default (protobuf/default Label$LabelDesc :shadow))
            (dynamic read-only? (g/fnk [^:try font-style-info]
                                  (or (g/error-value? font-style-info)
                                      (not (font/supports-effect? font-style-info :shadow)))))
            (dynamic label (properties/label-dynamic :label :shadow))
            (dynamic tooltip (properties/tooltip-dynamic :label :shadow)))
  (property leading g/Num (default (protobuf/default Label$LabelDesc :leading))
            (dynamic label (properties/label-dynamic :label :leading))
            (dynamic tooltip (properties/tooltip-dynamic :label :leading)))
  (property tracking g/Num (default (protobuf/default Label$LabelDesc :tracking))
            (dynamic label (properties/label-dynamic :label :tracking))
            (dynamic tooltip (properties/tooltip-dynamic :label :tracking)))
  (property pivot g/Keyword (default (protobuf/default Label$LabelDesc :pivot))
            (dynamic edit-type (g/constantly (properties/->pb-choicebox Label$LabelDesc$Pivot)))
            (dynamic label (properties/label-dynamic :label :pivot))
            (dynamic tooltip (properties/tooltip-dynamic :label :pivot)))
  (property blend-mode g/Any (default (protobuf/default Label$LabelDesc :blend-mode))
            (dynamic edit-type (g/constantly (properties/->pb-choicebox Label$LabelDesc$BlendMode))))
  (property line-break g/Bool (default (protobuf/default Label$LabelDesc :line-break))
            (dynamic label (properties/label-dynamic :label :line-break))
            (dynamic tooltip (properties/tooltip-dynamic :label :line-break)))

  (property style g/Str (default "default")
            (dynamic label (properties/label-dynamic :font :style))
            (dynamic tooltip (properties/tooltip-dynamic :font :style))
            (dynamic edit-type (g/fnk [^:try font-style-info]
                                 (font/style-choices
                                   (when-not (g/error-value? font-style-info)
                                     font-style-info))))
            (dynamic error (g/fnk [_node-id font-style-info style]
                             (font/style-error _node-id font-style-info style))))
  (property font resource/Resource ; Always assigned in load-fn.
            (value (gu/passthrough font-resource))
            (set (fn [evaluation-context self old-value new-value]
                   (project/resource-setter evaluation-context self old-value new-value
                                            [:resource :font-resource]
                                            [:gpu-texture :gpu-texture]
                                            [:font-map :font-map]
                                            [:font-style-info :font-style-info]
                                            [:font-data :font-data]
                                            [:build-targets :dep-build-targets])))
            (dynamic error (g/fnk [_node-id font]
                             (or (validation/prop-error :info _node-id :font validation/prop-nil? font font-message)
                                 (validation/prop-error :fatal _node-id :font validation/prop-resource-not-exists? font font-message))))
            (dynamic edit-type (g/constantly
                                 {:type resource/Resource
                                  :ext ["font"]}))
            (dynamic label (properties/label-dynamic :label :font))
            (dynamic tooltip (properties/tooltip-dynamic :label :font)))
  (property material resource/Resource ; Always assigned in load-fn.
            (value (gu/passthrough material-resource))
            (set (fn [evaluation-context self old-value new-value]
                   (project/resource-setter evaluation-context self old-value new-value
                                            [:resource :material-resource]
                                            [:shader :material-shader]
                                            [:samplers :material-samplers]
                                            [:build-targets :dep-build-targets])))
            (dynamic error (g/fnk [_node-id material]
                             (or (validation/prop-error :info _node-id :material validation/prop-nil? material material-message)
                                 (validation/prop-error :fatal _node-id :material validation/prop-resource-not-exists? material material-message))))
            (dynamic edit-type (g/constantly
                                 {:type resource/Resource
                                  :ext ["material"]})))

  (input font-resource resource/Resource)
  (input material-resource resource/Resource)
  (input dep-build-targets g/Any :array)
  (input gpu-texture g/Any)
  (input font-map g/Any)
  (input font-style-info g/Any)
  (input font-data font/FontData)
  (input material-shader ShaderLifecycle)
  (input material-samplers g/Any)

  (output arc-error g/Any (g/fnk [_node-id arc-radius arc-angle]
                            (font/arc-error _node-id arc-radius arc-angle)))
  (output arc-active g/Bool (g/fnk [arc-angle ^:try arc-error]
                              (and (not (g/error-value? arc-error))
                                   (not (zero? (double arc-angle))))))
  (output save-value g/Any :cached produce-save-value)
  (output markup-error g/Any :cached (g/fnk [_node-id ^:try font-style-info text]
                                       (when-not (g/error-value? font-style-info)
                                         (font/markup-error _node-id :text font-style-info text))))
  (output text-layout g/Any :cached (g/fnk [size font-map font-data font-size text line-break leading tracking style arc-radius arc-angle ^:try arc-error]
                                      (font/layout-text (some-> font-map
                                                                (assoc :style style)
                                                                (font/with-arc-properties arc-radius arc-angle arc-error))
                                                        text line-break (first size) tracking leading
                                                        (when (:vector? font-data) font-size))))
  (output text-data g/KeywordMap (g/fnk [text-layout font-data font-size color outline shadow pivot size arc-radius arc-angle arc-active ^:try arc-error]
                                   (-> {:text-layout text-layout
                                        :font-data font-data
                                        :color color
                                        :outline outline
                                        :shadow shadow
                                        :font-size (when (:vector? font-data) font-size)
                                        :align (pivot->h-align pivot)}
                                       (cond-> font-data
                                         (assoc :box-height (second size)
                                                :offset (if arc-active [0.0 0.0] (pivot-offset pivot size))
                                                :vertical-align (pivot->v-align pivot)))
                                       (font/with-arc-properties arc-radius arc-angle arc-error))))
  (output arc-data g/Any :cached (g/fnk [font-map text-data]
                                   (font/arc-data font-map text-data)))
  (output aabb g/Any :cached (g/fnk [pivot size arc-data arc-active]
                               (if arc-active
                                 (or (:aabb arc-data) geom/empty-bounding-box)
                                 (let [[min-x min-y] (pivot-offset pivot size)
                                       [width height] size]
                                   (geom/coords->aabb [min-x min-y 0.0]
                                                      [(+ (double min-x) (double width))
                                                       (+ (double min-y) (double height))
                                                       0.0])))))
  (output scene g/Any :cached produce-scene)
  (output build-targets g/Any :cached produce-build-targets)
  (output tex-params g/Any :cached (g/fnk [material-samplers]
                                     (some-> material-samplers first material/sampler->tex-params)))
  (output gpu-texture g/Any :cached (g/fnk [_node-id gpu-texture tex-params]
                                      (texture/set-params gpu-texture tex-params))))

(defn load-label [{:keys [resolve-resource-fn]} {:keys [owner-resource] self :node-id label :source-value}]
  {:pre [(map? label)]} ; Label$LabelDesc in map format.
  (let [resolve-resource #(resolve-resource-fn owner-resource %)]
    (gu/set-properties-from-pb-map self Label$LabelDesc label
      text :text
      style :style
      size (protobuf/vector4->vector3 :size)
      font-size :font-size
      legacy-scale (protobuf/vector4->vector3 :scale) ; Legacy field. Migrated to ComponentDesc or EmbeddedComponentDesc in PrototypeDesc when saving.
      color :color
      outline :outline
      shadow :shadow
      leading :leading
      tracking :tracking
      arc-radius :arc-radius
      arc-angle :arc-angle
      pivot :pivot
      blend-mode :blend-mode
      line-break :line-break
      font (resolve-resource :font)
      material (resolve-resource :material))))

(defn- sanitize-label [_read-opts _owner-resource label-desc]
  (let [legacy-scale-v3 (some-> label-desc :scale protobuf/vector4->vector3)
        sanitized-label (protobuf/sanitize label-desc :size protobuf/sanitize-required-vector4-zero-as-vector3)
        sanitized-label (if (scene/significant-scale? legacy-scale-v3)
                          (assoc sanitized-label :scale (protobuf/vector3->vector4-one legacy-scale-v3))
                          (dissoc sanitized-label :scale))]
    sanitized-label))

(defn- sanitize-embedded-label-component [embedded-component-desc label-desc]
  (let [sanitized-embedded-component-desc
        (if (scene/significant-scale? (:scale embedded-component-desc))
          embedded-component-desc
          (let [label-legacy-scale-v3 (some-> label-desc :scale protobuf/vector4->vector3)]
            (if (scene/significant-scale? label-legacy-scale-v3)
              (assoc embedded-component-desc :scale label-legacy-scale-v3)
              (dissoc embedded-component-desc :scale))))
        sanitized-label-desc (dissoc label-desc :scale)]
    (pair sanitized-embedded-component-desc
          sanitized-label-desc)))

(defn- migrate-legacy-scale-to-component?
  [{:keys [resolve-proj-path-fn]} referencer-resource referencer-source-value label-proj-path]
  ;; A file can use the same label more than once. Only components without
  ;; their own significant scale need the legacy value.
  (let [needs-scale?
        (fn needs-scale? [{:keys [component scale]}]
          (and (not (scene/significant-scale? scale))
               (not (coll/empty? component))
               (= label-proj-path (resolve-proj-path-fn referencer-resource component))))]
    (case (resource/type-ext referencer-resource)
      "go" (coll/any? needs-scale? (:components referencer-source-value))
      "collection" (coll/any? #(coll/any? needs-scale? (get-in % [:data :components]))
                              (:embedded-instances referencer-source-value))
      true)))

(defn- label-migration-info [source-value save-value]
  ;; After sanitation, we only retain significant legacy scale values. If the
  ;; source-value had a significant scale value and the save-value hasn't, the
  ;; scale needs to move from our LabelDesc into referencing ComponentDescs.
  (when (and (:scale source-value)
             (nil? (:scale save-value)))
    {:referencer-needs-migration? migrate-legacy-scale-to-component?
     :description (localization/message "migration.description.label.scale"
                                        {"scale" (str (protobuf/vector4->vector3 (:scale source-value)))})}))

(defn- replace-default-scale-with-label-legacy-scale [evaluation-context referenced-component-scale referenced-component-node-id label-node-id]
  ;; The scale used to be stored in the LabelDesc before we had scale on the
  ;; ComponentDesc. Here we transfer the scale value from the LabelDesc to the
  ;; ComponentDesc if the ComponentDesc does not already have a significant
  ;; scale value, and the LabelDesc does.
  (if (= scene/default-scale referenced-component-scale)
    (let [label-legacy-scale (g/node-value label-node-id :legacy-scale evaluation-context)]
      (if (scene/significant-scale? label-legacy-scale)
        (do
          (g/flag-nodes-as-migrated! evaluation-context [referenced-component-node-id label-node-id])
          label-legacy-scale)
        referenced-component-scale))
    referenced-component-scale))

(defn- alter-referenced-label-component [referenced-component-node-id label-node-id]
  ;; The Label scale value has been moved to the GameObject$ComponentDesc or
  ;; GameObject$EmbeddedComponentDesc to reside alongside the existing position
  ;; and rotation values.
  ;;
  ;; We still retain the legacy scale value in the legacy-scale property of the
  ;; LabelNode so that it can be transferred to the ReferencedComponent node as
  ;; it references a `.label` resource at load time, but we don't include the
  ;; legacy scale value in the LabelNode save-data. Each transfer marks both
  ;; files as migrated. Before saving, the editor uses label-migration-info
  ;; to find the other .go and .collection files that need the scale and
  ;; load them even if they have never been opened.
  ;;
  ;; You might think we should use the established sanitation-mechanism to
  ;; perform the migration - and we do for embedded components where all the
  ;; migrated data is confined to a single file - but we can't do that for
  ;; migrations that span multiple files.
  ;;
  ;; If we do not force all the files involved to be saved, we could end up in a
  ;; "partial migration" scenario where we strip the legacy scale value from the
  ;; `.label` resource but do not save it to the `.go` or `.collection` file
  ;; that hosts the ComponentDesc. This can happen if the user edits the
  ;; `.label` but not the `.go` or `.collection` file and saves the project.
  (g/update-property-ec referenced-component-node-id :scale replace-default-scale-with-label-legacy-scale referenced-component-node-id label-node-id))

(defn register-resource-types [workspace]
  (resource-node/register-ddf-resource-type workspace
    :label (localization/message "resource.type.label")
    :ext "label"
    :potential-dependencies {:dependency #{"font" "material"}}
    :node-type LabelNode
    :ddf-type Label$LabelDesc
    :load-fn load-label
    :sanitize-fn sanitize-label
    :migration-info-fn label-migration-info
    :icon label-icon
    :icon-class :design
    :category (localization/message "resource.category.components")
    :view-types [:scene :text]
    :tags #{:component}
    :tag-opts {:component {:transform-properties #{:position :rotation :scale}
                           :alter-referenced-component-fn alter-referenced-label-component
                           :sanitize-embedded-component-fn sanitize-embedded-label-component}}))
