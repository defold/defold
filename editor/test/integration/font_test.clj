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

(ns integration.font-test
  (:require [clojure.java.io :as io]
            [clojure.string :as s]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.buffers :as buffers]
            [editor.build :as build]
            [editor.code.data :as code.data]
            [editor.defold-project :as project]
            [editor.font :as font]
            [editor.form :as form]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.shader :as shader]
            [editor.gl.texture :as texture]
            [editor.gl.vertex2 :as vtx]
            [editor.input :as input]
            [editor.properties :as properties]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.scene :as scene]
            [editor.scene-cache :as scene-cache]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.gl-support :as gl-support]
            [util.coll :as coll])
  (:import [ch.qos.logback.classic Logger]
           [ch.qos.logback.core.read ListAppender]
           [com.dynamo.bob.font FontRenderer$GlyphBank FontRenderer$Params FontRenderer$Properties FontRenderer$Style FontStyles]
           [com.dynamo.font.proto GlyphBankProto$GlyphBank]
           [com.dynamo.render.proto Font$FontDesc Font$FontMap]
           [com.google.protobuf ByteString]
           [com.jogamp.opengl.util.texture TextureData]
           [editor.gl.texture TextureRequestData]
           [java.nio.file Files]
           [javax.vecmath Matrix4d]
           [org.slf4j LoggerFactory]))

(defn- prop [node-id label]
  (get-in (g/node-value node-id :_properties) [:properties label :value]))

(defn- prop! [node-id label val]
  (g/transact {:undoable false}
    (g/set-property node-id label val)))

(deftest preview-text-respects-glyph-cache-capacity
  (let [font-map {:cache-width 20
                  :cache-height 20
                  :cache-cell-width 10
                  :cache-cell-height 10
                  :glyphs (mapv (fn [character]
                                  {:character character
                                   :width 5
                                   :advance 10.0})
                                (range (int \A) (inc (int \F))))}]
    (is (= "AB\nCD" ((ns-resolve 'editor.font 'produce-preview-text)
                     {:font-map font-map})))))

(deftest effective-sdf-scale-test
  (let [effective-sdf-scale (ns-resolve 'editor.font 'effective-sdf-scale)
        identity-transform (doto (Matrix4d.)
                             (.setIdentity))
        scaled-transform (doto (Matrix4d.)
                           (.setIdentity)
                           (.setScale 2.0))]
    (testing "uses the projected screen scale when available"
      (is (= 0.5 (effective-sdf-scale 0.25 identity-transform)))
      (is (= 2.0 (effective-sdf-scale 2.0 identity-transform))))
    (testing "falls back to the local transform scale when projection is invalid"
      (is (= 1.0 (effective-sdf-scale 0.0 identity-transform)))
      (is (= 2.0 (effective-sdf-scale 0.0 scaled-transform))))))

;; Verifies rich-text alpha remains separate from the font's base shadow alpha.
(deftest native-entry-preserves-rich-effect-alpha
  (let [make-native-entry-state (ns-resolve 'editor.font 'make-native-entry-state)
        identity-transform (doto (Matrix4d.)
                             (.setIdentity))
        font-map {:alpha 1.0
                  :outline-alpha 0.0
                  :shadow-alpha 0.0}
        entry {:color [1.0 1.0 1.0 1.0]
               :outline [0.0 0.0 0.0 0.5]
               :shadow [0.0 0.0 0.0 0.5]
               :text-layout {:layout-width 100.0
                             :line-break false
                             :max-ascent 20.0
                             :native-text "A"
                             :text-leading 1.0
                             :text-tracking 0.0
                             :use-rich-text true}
               :world-transform identity-transform}
        rich-entry-state (make-native-entry-state font-map entry false)
        legacy-entry-state (make-native-entry-state font-map (assoc-in entry [:text-layout :use-rich-text] false) false)
        ^FontRenderer$Properties rich-properties (:properties rich-entry-state)
        ^FontRenderer$Properties legacy-properties (:properties legacy-entry-state)]
    (is (= 0.5 (double (aget ^floats (.-outlineColor rich-properties) 3))))
    (is (= 0.5 (double (aget ^floats (.-shadowColor rich-properties) 3))))
    (is (zero? (double (.-baseShadowAlpha rich-properties))))
    (is (zero? (double (aget ^floats (.-outlineColor legacy-properties) 3))))))

(when (gl/supported?)

  ;; Verifies cache ownership and invalidation with native text generation:
  ;; cached batches retain effect textures, vertex rebuilds reset effects, and
  ;; material opt-in invalidates render data.
  (deftest native-render-data-cache-test
    (gl-support/with-offscreen-gl
      (let [params (FontRenderer$Params.)
            _ (set! (.-size params) (float 32))
            _ (set! (.-cacheWidth params) (int 512))
            _ (set! (.-cacheHeight params) (int 512))
            renderer-spec (font/map->NativeRendererSpec
                            {:name "vera_mo_bd.ttf"
                             :font-bytes (with-open [input (io/input-stream "test/resources/test_project/fonts/vera_mo_bd.ttf")]
                                           (.readAllBytes input))
                             :render-params params})
            gpu-shader (shader/classpath-shader
                         {:coordinate-space :coordinate-space-world
                          :uniforms {"font_effects" nil}}
                         "shaders/font-effects/position.vp"
                         "shaders/font-effects/font-effects.fp")
            cpu-shader (assoc gpu-shader :uniforms {})
            font-data {:type :distance-field
                       :texture (texture/empty-texture ::atlas :rgba 512 512 texture/default-image-texture-params 0)
                       :font-map {:native-renderer-spec renderer-spec}}
            entry (fn entry [type leading]
                    {:color [1.0 1.0 1.0 1.0]
                     :outline [0.0 0.0 0.0 0.0]
                     :shadow [0.0 0.0 0.0 0.0]
                     :world-transform (doto (Matrix4d.) (.setIdentity))
                     :text-layout {:style ""
                                   :layout-width 100.0
                                   :line-break false
                                   :max-ascent 32.0
                                   :native-text "AA\nAA"
                                   :text-leading leading
                                   :text-tracking 0.0
                                   :use-rich-text true
                                   :native-markup (str "<gradient type=" type " fit=block color0=#ff0000 color1=#0000ff>AA\nAA</gradient>")}})
            effect-data (fn effect-data [render-data]
                          (.-texture-data ^TextureRequestData (first (:texture-request-datas (:effect-texture render-data)))))
            a (font/request-render-data gl ::a font-data [(entry "radial" 1.0)] nil gpu-shader)
            ^TextureData a-texture (effect-data a)
            a-hash (buffers/data-hash (.getBuffer a-texture))
            b (font/request-render-data gl ::b font-data [(entry "linear" 1.0)] nil gpu-shader)]
        (testing "each cached batch keeps its own effect records"
          (is (pos? (count (:vertex-buffer a))))
          (is (not= a-hash (buffers/data-hash (.getBuffer ^TextureData (effect-data b)))))
          (is (identical? a (font/request-render-data gl ::a font-data [(entry "radial" 1.0)] nil gpu-shader)))
          (is (= a-hash (buffers/data-hash (.getBuffer a-texture)))))

        (testing "leading changes rebuild vertices without accumulating records"
          (doseq [leading [1.25 1.5]]
            (let [updated (font/request-render-data gl ::a font-data [(entry "radial" leading)] nil gpu-shader)]
              (is (not (identical? a updated)))
              (is (= 2 (.getHeight ^TextureData (effect-data updated)))))))

        (testing "changing shader support selects the CPU fallback"
          (let [cpu (font/request-render-data gl ::a font-data [(entry "radial" 1.5)] nil cpu-shader)]
            (is (pos? (count (:vertex-buffer cpu))))
            (is (nil? (:effect-texture cpu)))))

        (testing "plain text uses the shared fallback on the effect texture unit"
          (let [plain-entry (update (entry "radial" 1.0) :text-layout dissoc :native-markup)
                plain (font/request-render-data gl ::a font-data [plain-entry] nil gpu-shader)]
            (is (= [1] (:texture-units (:effect-texture plain))))
            (is (= (:texture-request-datas @texture/white-pixel)
                   (:texture-request-datas (:effect-texture plain))))
            (is (= [0] (:texture-units @texture/white-pixel)))))))))

;; Eligibility follows filtered text and selected styles, and invalidates when a
;; style changes between animated and static.
(deftest native-layout-animation-eligibility
  (test-util/with-loaded-project
    (let [font-node (project/get-resource-node project "/editor1/test.font")
          style-node (:node-id (test-util/outline font-node [0 1]))

          has-animated-effects?
          (fn has-animated-effects? [text style]
            (let [font-map
                  (assoc (g/valid-node-value font-node :font-map) :style style)]
              (:has-animated-effects
                (font/layout-text font-map text false 100.0 0.0 1.0 nil))))]
      (is (false? (has-animated-effects? "A" "default")))
      (is (true? (has-animated-effects? "<wave hz=1>A</wave>" "default")))
      (is (false? (has-animated-effects? "<wave hz=1>A</color>" "default")))
      (test-util/prop! style-node :markup "<wave hz=1>")
      (is (false? (has-animated-effects? "A" "default")))
      (is (true? (has-animated-effects? "A" "link")))
      (is (false? (has-animated-effects? "" "link")))
      (test-util/prop! style-node :markup "<color=#ff0000>")
      (is (false? (has-animated-effects? "A" "link")))
      (g/transact
        {:undoable false}
        [(g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "A")])
      (is (true? (has-animated-effects? "<wave hz=1>A</wave>" "default")))
      (is (false? (has-animated-effects? "<wave hz=1>B</wave>" "default"))))))

(defn- render-data-hash [render-data]
  (buffers/data-hash (vtx/buf (:vertex-buffer render-data))))

(when (gl/supported?)

  ;; A shared font renderer must invalidate animated vertices, retain unchanged
  ;; batches, and keep entries with different clocks independent of each other.
  (deftest text-animation-render-cache
    (gl-support/with-offscreen-gl
      (let [params (FontRenderer$Params.)
            _ (set! (.-size params) (float 32))
            _ (set! (.-cacheWidth params) (int 512))
            _ (set! (.-cacheHeight params) (int 512))

            renderer-spec
            (font/map->NativeRendererSpec
              {:name "vera_mo_bd.ttf"
               :font-bytes (with-open [input (io/input-stream "test/resources/test_project/fonts/vera_mo_bd.ttf")]
                             (.readAllBytes input))
               :render-params params})

            font-data
            {:type :distance-field
             :texture (texture/empty-texture ::atlas :rgba 512 512 texture/default-image-texture-params 0)
             :font-map {:native-renderer-spec renderer-spec}}

            material-shader
            (shader/classpath-shader
              {:coordinate-space :coordinate-space-world
               :uniforms {"font_effects" nil}}
              "shaders/font-effects/position.vp"
              "shaders/font-effects/font-effects.fp")

            entry
            {:color [1.0 1.0 1.0 1.0]
             :outline [0.0 0.0 0.0 0.0]
             :shadow [0.0 0.0 0.0 0.0]
             :world-transform (doto (Matrix4d.) (.setIdentity))
             :text-layout {:style ""
                           :layout-width 100.0
                           :line-break false
                           :max-ascent 32.0
                           :native-text "AA"
                           :text-leading 1.0
                           :text-tracking 0.0
                           :use-rich-text true
                           :native-markup "<wave hz=1 amplitude=8>AA</wave>"}}

            render
            (fn render [request-id times]
              (font/request-render-data
                gl request-id font-data
                (mapv #(assoc entry :animation-time %) times)
                nil material-shader))

            initial (render ::single [0.0])
            initial-hash (render-data-hash initial)]
        (is (pos? (count (:vertex-buffer initial))))
        (let [animated (render ::single [0.125])
              animated-hash (render-data-hash animated)]
          (is (not= initial-hash animated-hash))
          (is (identical? animated (render ::single [0.125])))
          (render ::other [0.0])
          (is (identical? animated (render ::single [0.125])))
          (is (= animated-hash (render-data-hash animated))))
        (is (= initial-hash (render-data-hash (render ::single [0.0]))))
        (let [forward (render-data-hash (render ::batch [0.0 0.125]))
              backward (render-data-hash (render ::batch [0.125 0.0]))]
          (is (not= forward backward))
          (is (= forward (render-data-hash (render ::batch [0.0 0.125])))))))))

;; Validating a preview font map must not acquire a scene-cached renderer,
;; which can be closed while a background caller is still validating text.
(deftest markup-validation-does-not-acquire-a-scene-renderer
  (test-util/with-loaded-project
    (g/clear-system-cache!)
    (let [font-node
          (test-util/resource-node project "/builtins/fonts/default.font")

          font-map (g/valid-node-value font-node :font-map)
          renderer-spec (:native-renderer-spec font-map)

          cached-renderer
          (fn cached-renderer []
            (scene-cache/lookup-object ::font/native-measure-renderers renderer-spec nil))]
      (is renderer-spec)
      (is (nil? (font/markup-error font-node :text font-map "Game Over")))
      (is (g/error-warning?
            (font/markup-error font-node :text font-map "<color>Game Over</size>")))
      (is (nil? (cached-renderer)))
      (font/measure font-map "Game Over")
      (is (cached-renderer)))))

(deftest rich-text-layer-capability-validation
  (let [bm-font-error (font/markup-error 0 :text
                                         {:rich-text-render-kind :bitmap
                                          :use-rich-text true}
                                         "<shadow x=1>Text</shadow>")
        bm-font-attribute-text-error (font/markup-error 0 :text
                                                        {:rich-text-render-kind :bitmap
                                                         :use-rich-text true}
                                                        "<link id=\"<shadow blur=2>\">Text</link>")
        static-invalid-markup-error (font/markup-error 0 :text
                                                       {:rich-text-render-kind :distance-field
                                                        :use-rich-text true}
                                                       "<outline>Text</shadow>")
        bitmap-outline-error (font/markup-error 0 :text
                                                {:outline-width 3.0
                                                 :rich-text-render-kind :defold
                                                 :use-rich-text true}
                                                "<outline size='2'>Text</outline>")
        bitmap-hidden-outline-shadow-error (font/markup-error 0 :text
                                                              {:outline-alpha 1.0
                                                               :outline-width 3.0
                                                               :rich-text-render-kind :defold
                                                               :rich-text-shadow-blur-capacity 4.0
                                                               :shadow-alpha 1.0
                                                               :use-rich-text true}
                                                              "<shadow x='2'>Text</shadow>")
        bitmap-nested-outline-shadow-error (font/markup-error 0 :text
                                                              {:outline-alpha 1.0
                                                               :outline-width 3.0
                                                               :rich-text-render-kind :defold
                                                               :rich-text-shadow-blur-capacity 4.0
                                                               :shadow-alpha 1.0
                                                               :use-rich-text true}
                                                              "<outline><shadow x='2'>Text</shadow></outline>")
        bitmap-containing-outline-shadow-error (font/markup-error 0 :text
                                                                  {:outline-alpha 1.0
                                                                   :outline-width 3.0
                                                                   :rich-text-render-kind :defold
                                                                   :rich-text-shadow-blur-capacity 4.0
                                                                   :shadow-alpha 1.0
                                                                   :use-rich-text true}
                                                                  "<shadow x='2'><outline>Text</outline></shadow>")
        bitmap-partially-outlined-shadow-error (font/markup-error 0 :text
                                                                  {:outline-alpha 1.0
                                                                   :outline-width 3.0
                                                                   :rich-text-render-kind :defold
                                                                   :rich-text-shadow-blur-capacity 4.0
                                                                   :shadow-alpha 1.0
                                                                   :use-rich-text true}
                                                                  "<shadow x='2'>A<outline>B</outline>C</shadow>")
        bitmap-fully-outlined-shadow-error (font/markup-error 0 :text
                                                              {:outline-alpha 1.0
                                                               :outline-width 3.0
                                                               :rich-text-render-kind :defold
                                                               :rich-text-shadow-blur-capacity 4.0
                                                               :shadow-alpha 1.0
                                                               :use-rich-text true}
                                                              "<shadow x='2'><outline>A</outline><outline>B</outline></shadow>")
        bitmap-disabled-inner-outline-shadow-error (font/markup-error 0 :text
                                                                      {:outline-alpha 1.0
                                                                       :outline-width 3.0
                                                                       :rich-text-render-kind :defold
                                                                       :rich-text-shadow-blur-capacity 4.0
                                                                       :shadow-alpha 1.0
                                                                       :use-rich-text true}
                                                                      "<outline><shadow x='2'>A<outline size='0'>B</outline></shadow></outline>")
        bitmap-inherited-zero-blur-shadow-error (font/markup-error 0 :text
                                                                   {:outline-alpha 1.0
                                                                    :outline-width 3.0
                                                                    :rich-text-render-kind :defold
                                                                    :rich-text-shadow-blur-capacity 4.0
                                                                    :shadow-alpha 1.0
                                                                    :use-rich-text true}
                                                                   "<shadow blur='0'><shadow x='2'>A</shadow></shadow>")
        bitmap-overridden-zero-blur-shadow-error (font/markup-error 0 :text
                                                                    {:outline-alpha 1.0
                                                                     :outline-width 3.0
                                                                     :rich-text-render-kind :defold
                                                                     :rich-text-shadow-blur-capacity 4.0
                                                                     :shadow-alpha 1.0
                                                                     :use-rich-text true}
                                                                    "<shadow x='2'><shadow blur='0'>A</shadow></shadow>")
        unreserved-outline-error (font/markup-error 0 :text
                                                    {:outline-width 0.0
                                                     :rich-text-render-kind :distance-field
                                                     :use-rich-text true}
                                                    "<outline color=#FFFFFFFF>Text</outline>")
        disabled-outline-error (font/markup-error 0 :text
                                                  {:outline-width 0.0
                                                   :rich-text-render-kind :distance-field
                                                   :use-rich-text true}
                                                  "<outline size='0'>Text</outline>")
        mixed-outline-error (font/markup-error 0 :text
                                               {:outline-width 0.0
                                                :rich-text-render-kind :distance-field
                                                :use-rich-text true}
                                               "<outline color=#FFFFFFFF>A</outline><outline size='0'>B</outline>")
        distance-field-outline-error (font/markup-error 0 :text
                                                        {:outline-width 2.0
                                                         :rich-text-render-kind :distance-field
                                                         :use-rich-text true}
                                                        "<outline size='4'>Text</outline>")
        scaled-up-distance-field-outline-error (font/markup-error 0 :text
                                                                  {:outline-width 2.0
                                                                   :rich-text-render-kind :distance-field
                                                                   :size 16
                                                                   :use-rich-text true}
                                                                  "<size=200%><outline size='4'>Text</outline></size>")
        scaled-down-distance-field-outline-error (font/markup-error 0 :text
                                                                    {:outline-width 2.0
                                                                     :rich-text-render-kind :distance-field
                                                                     :size 16
                                                                     :use-rich-text true}
                                                                    "<size=50%><outline size='2'>Text</outline></size>")
        unreserved-blur-error (font/markup-error 0 :text
                                                 {:rich-text-render-kind :distance-field
                                                  :rich-text-shadow-blur-capacity 0.0
                                                  :use-rich-text true}
                                                 "<shadow blur='2'>Text</shadow>")
        overridden-unreserved-blur-error (font/markup-error 0 :text
                                                            {:rich-text-render-kind :distance-field
                                                             :rich-text-shadow-blur-capacity 0.0
                                                             :use-rich-text true}
                                                            "<shadow blur='2'><shadow blur='0'>Text</shadow></shadow>")]
    (is (g/error-warning? bm-font-error))
    (is (s/includes? (test-util/localization (g/error-message bm-font-error)) "not supported by BMFont"))
    (is (nil? bm-font-attribute-text-error))
    (is (g/error-warning? static-invalid-markup-error))
    (is (s/includes? (test-util/localization (g/error-message static-invalid-markup-error)) "mismatched closing tag"))
    (is (g/error-warning? bitmap-outline-error))
    (is (s/includes? (test-util/localization (g/error-message bitmap-outline-error)) "fixed for bitmap fonts"))
    (is (g/error-warning? bitmap-hidden-outline-shadow-error))
    (is (s/includes? (test-util/localization (g/error-message bitmap-hidden-outline-shadow-error)) "spans without an outline tag render crisp"))
    (is (nil? bitmap-nested-outline-shadow-error))
    (is (nil? bitmap-containing-outline-shadow-error))
    (is (g/error-warning? bitmap-partially-outlined-shadow-error))
    (is (s/includes? (test-util/localization (g/error-message bitmap-partially-outlined-shadow-error)) "spans without an outline tag render crisp"))
    (is (nil? bitmap-fully-outlined-shadow-error))
    (is (g/error-warning? bitmap-disabled-inner-outline-shadow-error))
    (is (s/includes? (test-util/localization (g/error-message bitmap-disabled-inner-outline-shadow-error)) "spans without an outline tag render crisp"))
    (is (nil? bitmap-inherited-zero-blur-shadow-error))
    (is (nil? bitmap-overridden-zero-blur-shadow-error))
    (is (g/error-warning? unreserved-outline-error))
    (is (s/includes? (test-util/localization (g/error-message unreserved-outline-error)) "will not be rendered"))
    (is (nil? disabled-outline-error))
    (is (g/error-warning? mixed-outline-error))
    (is (s/includes? (test-util/localization (g/error-message mixed-outline-error)) "will not be rendered"))
    (is (g/error-warning? distance-field-outline-error))
    (is (s/includes? (test-util/localization (g/error-message distance-field-outline-error)) "will be clamped"))
    (is (nil? scaled-up-distance-field-outline-error))
    (is (g/error-warning? scaled-down-distance-field-outline-error))
    (is (s/includes? (test-util/localization (g/error-message scaled-down-distance-field-outline-error)) "will be clamped"))
    (is (g/error-warning? unreserved-blur-error))
    (is (s/includes? (test-util/localization (g/error-message unreserved-blur-error)) "no reserved distance-field data"))
    (is (nil? overridden-unreserved-blur-error))))

(deftest native-preview-sdf-params-match-compiled-font
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (doseq [[outline-width shadow-blur] [[0.0 0] [0.5 0] [1.5 2] [2.375 4]]]
        (testing (str "outline width " outline-width ", shadow blur " shadow-blur)
          (g/transact {:undoable false}
            [(g/set-property font-node :outline-width outline-width)
             (g/set-property font-node :shadow-blur shadow-blur)])
          (let [font-map (g/valid-node-value font-node :font-map)
                ^FontRenderer$Params render-params (get-in font-map [:native-renderer-spec :render-params])]
            (is (= (:sdf-spread font-map) (.-sdfSpread render-params)))
            (is (= (:sdf-outline font-map) (.-sdfOutline render-params)))
            (is (= (:sdf-shadow font-map) (.-sdfShadow render-params)))))))))

(deftest static-native-preview-character-set
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "A")])
      (let [font-map (g/node-value font-node :font-map)
            restricted-layout (font/layout-text font-map "A B" false 0 0 1 nil)
            expected-layout (font/layout-text font-map "A" false 0 0 1 nil)]
        (is (= "A B" (:text restricted-layout)))
        (is (= "A" (:native-text restricted-layout)))
        (is (= (:width expected-layout) (:width restricted-layout)))
        (is (= (:height expected-layout) (:height restricted-layout)))))))

(deftest static-native-preview-filters-rich-text-content
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "A")])
      (let [font-map (g/node-value font-node :font-map)
            markup-layout (font/layout-text font-map "<color=#FF0000>A</color>B" false 0 0 1 nil)
            invalid-layout (font/layout-text font-map "<color=#FF0000>A</size>B" false 0 0 1 nil)]
        (is (= "<color=#FF0000>A</color>" (:native-text markup-layout)))
        (is (true? (:use-rich-text markup-layout)))
        (is (= "A" (:native-text invalid-layout)))
        (is (= "A" (:native-markup invalid-layout)))
        (is (true? (:use-rich-text invalid-layout)))))))

(deftest static-native-preview-preserves-markup-attributes-and-entities
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "A&")])
      (let [font-map (g/node-value font-node :font-map)
            text "<link id='A>B'>A&amp;B</link>"
            text-layout (font/layout-text font-map text false 0 0 1 nil)]
        (is (= "<link id='A>B'>A&amp;</link>" (:native-text text-layout)))
        (is (true? (:use-rich-text text-layout)))))))

(deftest static-native-preview-preserves-row-separators
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "ABCDEFGHIJKLMNOPQRSTUVWXYZ")
         (g/set-property font-node :cache-width 64)])
      (let [font-map (g/node-value font-node :font-map)
            preview-text (g/node-value font-node :preview-text)
            text-layout (font/layout-text font-map preview-text true (:cache-width font-map) 0 1 nil)]
        (is (s/includes? preview-text "\n"))
        (is (= preview-text (:native-text text-layout)))
        (is (< 1 (:line-count text-layout)))))))

(deftest native-preview-invalid-markup-remains-rich-text
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")
          font-map (g/node-value font-node :font-map)
          markup-layout (font/layout-text font-map "<color=#ff0000>red</color>" false 0 0 1 nil)
          plain-layout (font/layout-text font-map "<>" false 0 0 1 nil)]
      (is (true? (:use-rich-text markup-layout)))
      (is (= "<>" (:native-text plain-layout)))
      (is (= "&lt;&gt;" (:native-markup plain-layout)))
      (is (true? (:use-rich-text plain-layout))))))

(defn- font-map-uses-text-shaping? [font-node]
  (let [^FontRenderer$Params render-params (get-in (g/node-value font-node :font-map)
                                                   [:native-renderer-spec :render-params])]
    (.-useTextShaping render-params)))

(defn- font-map-uses-rich-text? [font-node]
  (get-in (g/node-value font-node :font-map)
          [:native-renderer-spec :use-rich-text]))

(deftest app-manifest-layout-selection
  (test-util/with-loaded-project
    (let [game-project (test-util/resource-node project "/game.project")
          font-node (test-util/resource-node project "/editor1/test.font")
          app-manifest (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (is (false? (g/node-value app-manifest :loaded)))
      (is (false? (font-map-uses-text-shaping? font-node)))
      (g/transact {:undoable false}
        (form/set-value (:form-ops (g/node-value game-project :form-data))
                        ["native_extension" "app_manifest"]
                        (g/node-value app-manifest :resource)))
      (is (false? (font-map-uses-text-shaping? font-node)))
      (g/transact {:undoable false}
        (g/set-property app-manifest :use-font-layout true))
      (testing "static fonts continue using legacy layout"
        (is (false? (font-map-uses-text-shaping? font-node))))
      (testing "runtime-generated fonts use text shaping"
        (prop! font-node :runtime true)
        (is (true? (font-map-uses-text-shaping? font-node)))))))

(deftest app-manifest-rich-text-selection
  (test-util/with-loaded-project
    (let [game-project (test-util/resource-node project "/game.project")
          font-node (test-util/resource-node project "/editor1/test.font")
          app-manifest (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (testing "rich text is enabled without an app manifest"
        (is (true? (font-map-uses-rich-text? font-node))))
      (g/transact {:undoable false}
        (form/set-value (:form-ops (g/node-value game-project :form-data))
                        ["native_extension" "app_manifest"]
                        (g/node-value app-manifest :resource)))
      (testing "rich text is enabled by default in an app manifest"
        (is (true? (font-map-uses-rich-text? font-node))))
      (g/transact {:undoable false}
        (g/set-property app-manifest :use-rich-text false))
      (testing "rich text can be disabled in an app manifest"
        (is (false? (font-map-uses-rich-text? font-node)))))))

;; Scalable font previews use native rich-text layout and rendering.
(deftest scalable-font-uses-native-rich-text-preview
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        (g/set-property font-node :output-format :type-bitmap))
      (let [^FontRenderer$Params render-params (get-in (g/node-value font-node :font-map)
                                                       [:native-renderer-spec :render-params])]
        (is (= :distance-field (g/node-value font-node :type)))
        (is (true? (font-map-uses-rich-text? font-node)))
        (is (false? (.-outputBitmap render-params))))
      (let [error (font/markup-error font-node
                                     :text
                                     (g/node-value font-node :font-map)
                                     "valid\n<color>bad</size>")]
        (is (g/error-warning? error))
        (is (= {:byte-offset 16
                :column 11
                :cursor-range (code.data/line-number->CursorRange 2 11)
                :line 2}
               (:user-data error)))
        (is (s/includes? (test-util/localization (g/error-message error))
                         "mismatched closing tag")))
      (let [font-map (g/node-value font-node :font-map)
            unknown-tag-error (font/markup-error font-node :text font-map "<s ize=14>Text</size>")
            unknown-attribute-error (font/markup-error font-node :text font-map "<size sdf=14>Text</size>")
            unknown-constant-error (font/markup-error font-node :text font-map "<wave fit=word>Text</wave>")]
        (is (= 1 (get-in unknown-tag-error [:user-data :byte-offset])))
        (is (s/includes? (test-util/localization (g/error-message unknown-tag-error))
                         "unknown tag"))
        (is (= 6 (get-in unknown-attribute-error [:user-data :byte-offset])))
        (is (s/includes? (test-util/localization (g/error-message unknown-attribute-error))
                         "unknown attribute"))
        (is (= 10 (get-in unknown-constant-error [:user-data :byte-offset])))
        (is (s/includes? (test-util/localization (g/error-message unknown-constant-error))
                         "invalid attribute value"))))))

;; Invalid gradients warn on text and identify the value in style build errors.
(deftest gradient-compilation-diagnostics
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")
          font-map (g/node-value font-node :font-map)
          markup "<gradient type=radial radius-x=0 color0=#FF0000>"
          text (str markup "A</gradient>")
          offset (inc (s/index-of markup "=0"))]
      (doseq [preview-font-map [font-map {:use-rich-text true}]]
        (let [error (font/markup-error font-node :text preview-font-map text)]
          (is (g/error-warning? error))
          (is (= offset (get-in error [:user-data :byte-offset])))
          (is (= (inc offset) (get-in error [:user-data :column])))
          (is (s/includes? (test-util/localization (g/error-message error))
                           "gradient radius must be greater than zero"))))
      (is (pos? (:width (font/layout-text font-map text false 0 0 1 nil))))
      (let [style-node (:node-id (second (g/node-value font-node :style-infos)))]
        (test-util/with-prop [style-node :markup markup]
          (let [error (test-util/prop-error style-node :markup)]
            (is (g/error-fatal? error))
            (is (coll/any? #(= offset (get-in % [:user-data :byte-offset]))
                           (coll/into-> [error] []
                             (coll/tree-xf :causes :causes))))
            (is (s/includes? (test-util/localization (g/error-message error))
                             "gradient radius must be greater than zero")))
          (is (g/error-fatal? (g/node-value font-node :build-targets))))))))

;; Bitmap fonts can supply their digest before loading. A successful load
;; releases the decoded metadata, while an invalid page is a shared read error.
(deftest bitmap-font-shell-disk-state-test
  (test-util/with-temp-project-content
    {"/valid.fnt" "info face=Example size=16 padding=0,0,0,0 spacing=0,0\npage id=0 file=\"texture.png\"\n"
     "/invalid.fnt" "info face=Example size=16 padding=0,0,0,0 spacing=0,0\n"}
    (let [node-id (test-util/resource-node project "/valid.fnt")
          digest (g/node-value node-id :disk-sha256)]
      (is (= (resource/resource->sha256-hex (resource-node/resource node-id)) digest))
      (is (= {:font-source-size 16 :texture-file-name "texture.png"} (g/node-value node-id :source-value)))
      (is (= {"/texture.png" #{:dependency :editor-dependency}} (g/node-value node-id :dependency-classifications)))
      (is (g/shell-node? (g/node-by-id node-id)))
      (is (= 16 (g/node-value node-id :font-source-size)))
      (is (not (g/shell-node? (g/node-by-id node-id))))
      (g/invalidate-outputs! [(g/endpoint node-id :dependency-classifications)])
      (is (= {"/texture.png" #{:dependency :editor-dependency}} (g/node-value node-id :dependency-classifications)))
      (testing "We don't have the unneeded source-value, only the disk-sha256."
        (is (= (coll/pair nil digest)
               (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))))
    (log/without-logging
      (let [node-id (test-util/resource-node project "/invalid.fnt")
            error (g/node-value node-id :disk-sha256)]
        (is (g/error-value? error))
        (is (= error (g/node-value node-id :source-value)))
        (is (g/error-value? (g/node-value node-id :dependency-classifications)))
        (is (g/shell-node? (g/node-by-id node-id)))))))

;; Bulk reads and shells report the same texture as the loaded bitmap font,
;; even after loading releases its decoded metadata.
(deftest bitmap-font-texture-dependency-test
  (test-util/with-loaded-project "test/resources/reload_unchanged_project"
    (let [read-opts (workspace/make-read-opts (g/now) workspace)]
      (doseq [directory ["/editable" "/non-editable"]]
        (let [font-proj-path (str directory "/bitmap-font.fnt")
              node-id (test-util/resource-node project font-proj-path)
              font-resource (resource-node/resource node-id)

              expected-classifications
              {(str directory "/white.png") #{:dependency :editor-dependency}}

              load-info
              (project/read-node-load-info read-opts node-id font-resource)]
          (is (= expected-classifications (:dependency-classifications load-info)))
          (is (= expected-classifications (g/node-value node-id :dependency-classifications)))
          (is (g/shell-node? (g/node-by-id node-id)))
          (g/materialize-node! node-id)
          (g/invalidate-outputs! [(g/endpoint node-id :dependency-classifications)])
          (is (= expected-classifications (g/node-value node-id :dependency-classifications))))))
    (let [node-id (test-util/resource-node project "/editable/bitmap-font.fnt")
          other-texture-proj-path "/non-editable/white.png"

          other-texture
          (workspace/find-resource workspace other-texture-proj-path)]
      (prop! node-id :texture other-texture)
      (is (= {other-texture-proj-path #{:dependency :editor-dependency}}
             (g/node-value node-id :dependency-classifications)))
      (prop! node-id :texture nil)
      (is (= {} (g/node-value node-id :dependency-classifications))))))

(deftest bmfont-uses-glyph-bank-native-rich-text-preview
  (test-util/with-loaded-project "test/resources/reload_unchanged_project"
    (let [font-node (test-util/resource-node project "/editable/bitmap-font.font")
          font-map (g/node-value font-node :font-map)
          renderer-spec (:native-renderer-spec font-map)
          [plain-width plain-height] (font/measure font-map "A")
          [markup-width markup-height] (font/measure font-map "<color=#ff0000>A</color>")]
      (is (= :bitmap (g/node-value font-node :type)))
      (is (instance? FontRenderer$GlyphBank (:glyph-bank renderer-spec)))
      (is (nil? (:font-bytes renderer-spec)))
      (is (pos? plain-width))
      (is (pos? plain-height))
      (is (= plain-width markup-width))
      (is (= plain-height markup-height)))))

(deftest invalid-font-compilation-does-not-log-exception
  (test-util/with-loaded-project "test/resources/font_error_project"
    (let [font-node (test-util/resource-node project "/main/broken.font")
          ^Logger logger (LoggerFactory/getLogger "editor.font")
          ^ListAppender appender (doto (ListAppender.)
                                   (.start))]
      (.addAppender logger appender)
      (try
        (is (g/error-fatal? (g/node-value font-node :font-map)))
        (is (zero? (count (.-list appender))))
        (finally
          (.detachAppender logger appender)
          (.stop appender))))))

(deftest native-shadow-blur-capacity-does-not-depend-on-alpha
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :alpha 0.0)
         (g/set-property font-node :shadow-alpha 0.0)
         (g/set-property font-node :shadow-blur 4.0)])
      (let [^FontRenderer$Params render-params (get-in (g/node-value font-node :font-map)
                                                       [:native-renderer-spec :render-params])]
        (is (= 4.0 (double (.-shadowBlur render-params))))
        (is (true? (.-hasShadow render-params)))))))

(deftest load-material-render-data
  (test-util/with-loaded-project
    (let [node-id   (test-util/resource-node project "/fonts/score.font")
          scene (g/node-value node-id :scene)]
      (is (not (nil? scene))))))

(deftest text-measure
  (test-util/with-loaded-project
    (let [node-id   (test-util/resource-node project "/fonts/score.font")
          font-map (g/node-value node-id :font-map)]
      (let [[w h] (font/measure font-map "test")]
        (is (> w 0))
        (is (> h 0))
        (let [[w' h'] (font/measure font-map "test\ntest")]
          (is (= w' w))
          (is (> h' h))
          (let [[w'' h''] (font/measure font-map "test\u200Btest" true w 0 1)]
            (is (= w'' w'))
            (is (= h'' h')))
          (let [[w'' h''] (font/measure font-map "test test test" true w 0 1)]
            (is (= w'' w'))
            (is (> h'' h')))
          (let [[w'' h''] (font/measure font-map "test test test" true w 0.1 1.1)]
            (is (> w'' w'))
            (is (> h'' h'))))))))

;; Native font previews wrap text consistently with the requested line width.
(deftest text-wrapping
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/fonts/score.font")
          font-map (g/valid-node-value node-id :font-map)
          {hello-width :width hello-height :height :keys [line-count]} (font/layout-text font-map "hello" false 0 0 1 nil)]
      (is (= 1 line-count))
      (testing "If the line is too long and does not have spaces, we don't wrap"
        (let [layout (font/layout-text font-map "hellohello" true hello-width 0 1 nil)]
          (is (= 1 (:line-count layout)))
          (is (> (:width layout) hello-width))))
      (doseq [[text expected-line-count] [["hello hello" 2]
                                          ["hello\u200Bhello" 2]
                                          ["hello\r\nhello\nhello" 3]
                                          ["hello\n\nhello" 3]]]
        (testing (pr-str text)
          (let [layout (font/layout-text font-map text true hello-width 0 1 nil)]
            (is (= expected-line-count (:line-count layout)))
            (is (= hello-width (:width layout)))
            (is (= (* expected-line-count hello-height) (:height layout)))))))))

(deftest preview-text
  (test-util/with-loaded-project
    (let [node-id   (test-util/resource-node project "/fonts/score.font")
          font-map (g/node-value node-id :font-map)
          pre-text (g/node-value node-id :preview-text)
          no-break (s/replace pre-text "\n" "")
          [w h] (font/measure font-map pre-text true (:cache-width font-map) 0 1)
          [ew eh] (font/measure font-map no-break true (:cache-width font-map) 0 1)
          text-layout (font/layout-text font-map pre-text false 0 0.125 1 nil)]
      (is (.contains pre-text "\n"))
      (is (not (.contains no-break "\n")))
      (is (< w ew))
      (is (< eh h))
      (is (= 0.125 (:text-tracking text-layout))))))

(deftest build-targets-do-not-generate-font-map
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/fonts/score.font")]
      (g/clear-system-cache!)
      (with-redefs [font/compile-font (fn [& _]
                                        (throw (AssertionError. "font-map should not be generated for build-targets")))]
        (let [build-targets (g/node-value node-id :build-targets)]
          (when (is (not (g/error? build-targets)))
            (is (some? (coll/some #(get-in % [:user-data :pb-map :glyph-bank]) build-targets)))))))))

(deftest validation
  (test-util/with-loaded-project
    (let [node-id   (test-util/resource-node project "/fonts/score.font")]
      (is (nil? (test-util/prop-error node-id :font)))
      (is (nil? (test-util/prop-error node-id :material)))
      (test-util/with-prop [node-id :font nil]
        (is (g/error-fatal? (test-util/prop-error node-id :font))))
      (test-util/with-prop [node-id :font (workspace/resolve-workspace-resource workspace "/not_found.ttf")]
        (is (g/error-fatal? (test-util/prop-error node-id :font))))
      (test-util/with-prop [node-id :material nil]
        (is (g/error-fatal? (test-util/prop-error node-id :material))))
      (test-util/with-prop [node-id :material (workspace/resolve-workspace-resource workspace "/not_found.material")]
        (is (g/error-fatal? (test-util/prop-error node-id :material))))
      (doseq [p [:size :alpha :outline-alpha :outline-width :shadow-alpha :shadow-blur :cache-width :cache-height]]
        (test-util/with-prop [node-id p -1]
          (is (g/error-fatal? (test-util/prop-error node-id p))))))))

;; Incompatible font samplers must block Editor builds, including after unsaved
;; material edits.
(deftest material-sampler-compatibility-blocks-builds
  (test-util/with-scratch-project "test/resources/test_project"
    (let [font-node (test-util/resource-node project "/fonts/vector_implicit_dynamic.font")
          builtin-material (test-util/resource-node project "/builtins/fonts/font-vector.material")
          material-desc (g/valid-node-value builtin-material :save-value)]
      (test-util/write-file-resource! workspace "/fonts/compatibility.material" material-desc)
      (workspace/resource-sync! workspace)
      (prop! font-node :material (workspace/find-resource workspace "/fonts/compatibility.material"))
      (prop! font-node :size 36)
      (let [material-node (test-util/resource-node project "/fonts/compatibility.material")
            samplers (g/valid-node-value material-node :samplers)]
        (doseq [[mode sampler-names compatible]
                [[:vector-font-mode-vector #{"curve_texture" "band_texture" "effect_bitmap"} true]
                 [:vector-font-mode-vector #{"curve_texture" "effect_bitmap"} false]
                 [:vector-font-mode-vector #{"band_texture" "effect_bitmap"} false]
                 [:vector-font-mode-vector #{"curve_texture" "band_texture" "effect_bitmap"} true]
                 [:vector-font-mode-bitmap #{"curve_texture" "band_texture" "effect_bitmap"} false]
                 [:vector-font-mode-sdf #{"curve_texture" "band_texture" "effect_bitmap"} false]
                 [:vector-font-mode-sdf #{"effect_bitmap"} true]]]
          (testing (str mode " " sampler-names)
            (prop! font-node :vector-font-mode mode)
            (prop! material-node :samplers (into [] (filter #(contains? sampler-names (:name %))) samplers))
            (is (= (not compatible) (g/error-fatal? (test-util/prop-error font-node :material))))
            (is (= (not compatible) (g/error-fatal? (build/resolve-node-dependencies font-node project))))))))))

(defn pb-property [node-id property]
  (if-some [pb-value ((g/valid-node-value node-id :save-value) property)]
    pb-value
    (protobuf/default Font$FontDesc property)))

(deftest antialias
  (test-util/with-loaded-project
    (let [score (test-util/resource-node project "/fonts/score.font")
          score-not-antialias (test-util/resource-node project "/fonts/score_not_antialias.font")
          score-no-antialias (test-util/resource-node project "/fonts/score_no_antialias.font")]

      (is (= true (g/node-value score :antialias)))
      (is (= 1 (pb-property score :antialias)))

      (g/set-property! score :antialias false)
      (is (= 0 (pb-property score :antialias)))

      (is (= false (g/node-value score-not-antialias :antialias)))
      (is (= 0 (pb-property score-not-antialias :antialias)))

      (g/set-property! score-not-antialias :antialias true)
      (is (= 1 (pb-property score-not-antialias :antialias)))

      (is (= true (g/node-value score-no-antialias :antialias))) ; font_ddf defaults antialias to 1 = true
      (is (= 1 (pb-property score-no-antialias :antialias)))

      (g/set-property! score-no-antialias :antialias false)
      (is (= 0 (pb-property score-no-antialias :antialias)))

      (g/set-property! score-no-antialias :antialias true)
      (is (= 1 (pb-property score-no-antialias :antialias))))))

(deftest font-scene
  (test-util/with-loaded-project
    (let [node-id (project/get-resource-node project "/fonts/logo.font")]
      (test-util/test-uses-assigned-material workspace project node-id
                                             :material
                                             [:renderable :user-data :shader]
                                             [:renderable :user-data :texture]))))

;; Transparent faces retain their configured shadow blur in native previews.
(deftest native-shadow-blur-does-not-depend-on-face-alpha
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :alpha 0.0)
         (g/set-property font-node :shadow-alpha 1.0)
         (g/set-property font-node :shadow-blur 4.0)])
      (let [^FontRenderer$Params render-params (get-in (g/node-value font-node :font-map)
                                                       [:native-renderer-spec :render-params])]
        (is (= 4.0 (double (.-shadowBlur render-params))))
        (is (true? (.-hasShadow render-params)))))))

;; A zero-offset, unblurred shadow does not enable an unnecessary preview layer.
(deftest native-preview-disables-zero-offset-shadow
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")]
      (g/transact {:undoable false}
        [(g/set-property font-node :shadow-alpha 1.0)
         (g/set-property font-node :shadow-blur 0.0)
         (g/set-property font-node :shadow-x 0.0)
         (g/set-property font-node :shadow-y 0.0)])
      (let [font-map (g/node-value font-node :font-map)
            ^FontRenderer$Params render-params (get-in font-map [:native-renderer-spec :render-params])]
        (is (zero? (bit-and 4 (:layer-mask font-map))))
        (is (false? (.-hasShadow render-params)))))))

;; Saving and reopening a font preserves its explicitly selected
;; glyph-generation mode.
(deftest glyph-generation-survives-save-and-reopen
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/fonts/vector_implicit_dynamic.font")
          owner-resource (g/node-value font-node :resource)
          read-opts (workspace/make-read-opts (g/now) workspace)
          {:keys [read-fn write-fn]} (resource/resource-type owner-resource)]
      (doseq [mode [:vector-font-mode-vector :vector-font-mode-sdf :vector-font-mode-bitmap]
              runtime [false true]]
        (g/transact {:undoable false}
          [(g/set-property font-node :vector-font-mode mode)
           (g/set-property font-node :runtime runtime)])
        (let [saved (g/node-value font-node :save-value)
              reopened (read-fn read-opts owner-resource (java.io.StringReader. (write-fn saved)))]
          (is (= mode (:vector-font-mode (protobuf/inject-defaults Font$FontDesc reopened))))
          (is (= runtime (:runtime (protobuf/inject-defaults Font$FontDesc saved))))
          (is (= runtime (:runtime (protobuf/inject-defaults Font$FontDesc reopened)))))))))

;; Switching away from vector rendering restores the applicable bitmap or SDF
;; size controls.
(deftest vector-to-bitmap-or-sdf-font-size
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")
          vector-material (workspace/find-resource workspace "/builtins/fonts/font-vector.material")]
      (doseq [[mode material] [[:vector-font-mode-sdf "/builtins/fonts/font-df.material"]
                               [:vector-font-mode-bitmap "/builtins/fonts/font.material"]]
              [initial-size expected-size] [[0 15] [27 27]]]
        (g/transact {:undoable false}
          [(g/set-property font-node :material vector-material)
           (g/set-property font-node :vector-font-mode :vector-font-mode-vector)
           (g/set-property font-node :size initial-size)])
        (properties/set-values! (get-in (properties/coalesce [(g/node-value font-node :_properties)])
                                        [:properties :vector-font-mode])
                                [mode])
        (is (= expected-size (g/node-value font-node :size)))
        (is (= "Size" (test-util/localization (get-in (g/node-value font-node :_properties) [:properties :size :label]))))
        (is (= material (resource/proj-path (g/node-value font-node :material)))))
      (g/transact {:undoable false}
        [(g/set-property font-node :outline-alpha 0.0)
         (g/set-property font-node :shadow-alpha 0.0)])
      (let [node-properties (:properties (g/node-value font-node :_properties))]
        (is (properties/visible? (:size node-properties)))
        (is (false? (get-in node-properties [:size :read-only?])))
        (is (properties/visible? (:antialias node-properties)))
        (is (properties/visible? (:render-mode node-properties)))
        (is (true? (get-in node-properties [:runtime :read-only?])))
        (is (false? (get-in node-properties [:runtime :value])))))))

;; Vector fonts expose editable static and dynamic glyph-generation choices.
(deftest vector-glyph-generation-property
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")
          vector-material (workspace/find-resource workspace "/builtins/fonts/font-vector.material")]
      (g/transact {:undoable false}
        [(g/set-property font-node :material vector-material)
         (g/set-property font-node :vector-font-mode :vector-font-mode-vector)])
      (doseq [runtime [false true]]
        (prop! font-node :runtime runtime)
        (let [node-properties (:properties (g/node-value font-node :_properties))]
          (is (true? (get-in node-properties [:runtime :visible])))
          (is (= {:type :choicebox
                  :options [[false "Static"]
                            [true "Dynamic"]]}
                 (select-keys (get-in node-properties [:runtime :edit-type]) [:type :options])))
          (is (= runtime (get-in node-properties [:runtime :value])))
          (is (= (not runtime) (get-in node-properties [:all-chars :visible]))))
        (is (= runtime (:runtime (protobuf/inject-defaults Font$FontDesc (g/node-value font-node :save-value)))))
        (is (= 20 (:size (g/valid-node-value font-node :font-map))))))))

;; A missing effect size is zero, just like an explicit zero, and must be set
;; before baking effects.
(deftest vector-font-effect-size-defaults-to-zero
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/fonts/vector_implicit_dynamic.font")]
      (is (zero? (g/node-value font-node :size)))
      (is (= 16 (:size (g/valid-node-value font-node :font-map))))
      (g/transact {:undoable false}
        [(g/set-property font-node :outline-alpha 1.0)
         (g/set-property font-node :outline-width 2.0)])
      (is (g/error-fatal? (g/node-value font-node :build-targets)))
      (is (g/error-fatal? (get-in (g/node-value font-node :_properties) [:properties :size :error])))
      (prop! font-node :size 15)
      (is (= 15 (:size (g/valid-node-value font-node :font-map))))
      (is (not (g/error? (g/node-value font-node :build-targets)))))))

;; Initial cached values and later edits must agree on protobuf defaults and
;; authored sizes.
(deftest font-size-defaults-on-initial-load
  (let [sdf-desc {:material "/builtins/fonts/font-df.material"
                  :vector-font-mode :vector-font-mode-sdf}
        vector-desc {:material "/builtins/fonts/font-vector.material"
                     :vector-font-mode :vector-font-mode-vector}
        ;; Path, source descriptor, displayed size, saved sizes before/after
        ;; editing, preview/build size.
        cases [["/sdf-static.font" (assoc sdf-desc :runtime false) 0 [nil nil] nil]
               ["/sdf-dynamic.font" (assoc sdf-desc :runtime true) 0 [nil nil] nil]
               ["/sdf-explicit-size.font" (assoc sdf-desc :runtime false :size 37) 37 [37 37] 37]
               ["/vector-static.font" (assoc vector-desc :runtime false) 0 [nil nil] 16]
               ["/vector-dynamic.font" (assoc vector-desc :runtime true) 0 [nil nil] 16]
               ["/vector-explicit-size.font" (assoc vector-desc :runtime true :size 37) 0 [nil nil] 16]
               ["/vector-static-outline.font" (assoc vector-desc :runtime false :outline-alpha 1.0 :outline-width 2.0) 0 [nil nil] nil]
               ["/vector-dynamic-shadow.font" (assoc vector-desc :runtime true :shadow-alpha 1.0 :shadow-blur 2) 0 [nil nil] nil]
               ["/vector-static-effect-size.font" (assoc vector-desc :runtime false :size 37 :outline-alpha 1.0 :outline-width 2.0) 37 [37 37] 37]
               ["/vector-dynamic-effect-size.font" (assoc vector-desc :runtime true :size 37 :shadow-alpha 1.0 :shadow-blur 2) 37 [37 37] 37]]
        font-descs (into {}
                         (map (fn [[path desc]]
                                [path (merge {:font "/builtins/fonts/vera_mo_bd.ttf"
                                              :characters "A"}
                                             desc)]))
                         cases)]
    (test-util/with-temp-project-content font-descs
      (test-util/set-setting! (test-util/resource-node project "/game.project") ["shader" "exclude_gles_sm100"] true)
      (doseq [[path desc expected-size [initial-saved-size edited-saved-size] expected-build-size] cases]
        (testing path
          ;; Check the initially cached save-value before any property edit can
          ;; invalidate it and hide a mismatch with the displayed default.
          (let [font-node (test-util/resource-node project path)
                initial-save-value (g/node-value font-node :save-value)]
            (is (= expected-size (g/node-value font-node :size)))
            (is (= (:runtime desc) (g/node-value font-node :runtime)))
            (is (= (:runtime desc) (:runtime (protobuf/inject-defaults Font$FontDesc initial-save-value))))
            (is (= initial-saved-size (:size initial-save-value)))
            (if expected-build-size
              (do
                (is (= expected-build-size (:size (g/valid-node-value font-node :font-map))))
                (is (= expected-build-size (get-in (g/valid-node-value font-node :build-targets) [0 :user-data :pb-map :size]))))
              (is (g/error-fatal? (g/node-value font-node :build-targets))))
            (prop! font-node :characters "B")
            (is (= edited-saved-size (:size (g/node-value font-node :save-value))))
            (when expected-build-size
              (is (= expected-build-size (:size (g/valid-node-value font-node :font-map)))))))))))

;; Vector effect size is validated and serialized on the font resource
;; independently of its consumers.
(deftest vector-font-effect-size-is-owned-by-the-resource
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/editor1/test.font")
          vector-material (workspace/find-resource workspace "/builtins/fonts/font-vector.material")]
      (g/transact {:undoable false}
        [(g/set-property font-node :material vector-material)
         (g/set-property font-node :vector-font-mode :vector-font-mode-vector)
         (g/set-property font-node :size 37)
         (g/set-property font-node :all-chars false)
         (g/set-property font-node :characters "A")])
      (doseq [runtime [false true]
              [outline-alpha outline-width shadow-alpha shadow-blur shadow-x shadow-y effects-enabled]
              [[0.0 0.0 0.0 0 0.0 0.0 false]
               [0.0 2.0 0.0 0 0.0 0.0 false]
               [0.0 0.0 0.0 3 2.0 0.0 false]
               [1.0 0.0 1.0 0 0.0 0.0 false]
               [1.0 2.0 0.0 0 0.0 0.0 true]
               [0.0 0.0 1.0 3 0.0 0.0 true]
               [0.0 0.0 1.0 0 2.0 0.0 true]
               [0.0 0.0 1.0 0 0.0 2.0 true]
               [0.0 2.0 0.0 3 2.0 2.0 false]]]
        (g/transact {:undoable false}
          [(g/set-property font-node :runtime runtime)
           (g/set-property font-node :outline-alpha outline-alpha)
           (g/set-property font-node :outline-width outline-width)
           (g/set-property font-node :shadow-alpha shadow-alpha)
           (g/set-property font-node :shadow-blur shadow-blur)
           (g/set-property font-node :shadow-x shadow-x)
           (g/set-property font-node :shadow-y shadow-y)])
        (let [size-property (get-in (g/node-value font-node :_properties) [:properties :size])]
          (is (properties/visible? size-property))
          (is (= (not effects-enabled) (:read-only? size-property)))
          (is (= 37 (:value size-property))))
        (is (= effects-enabled (contains? (g/node-value font-node :save-value) :size)))
        (let [font-map (g/node-value font-node :font-map)
              expected-size (if effects-enabled 37 16)]
          (is (= expected-size (:size font-map)))
          (let [^FontRenderer$Params params (-> font-map :native-renderer-spec :render-params)]
            (is (= (float expected-size) (.-size params)))
            (is (= effects-enabled (or (.-hasOutline params) (.-hasShadow params))))))
        (test-util/with-prop [font-node :size 0]
          (is (= effects-enabled (boolean (g/error-fatal? (get-in (g/node-value font-node :_properties) [:properties :size :error])))))
          (is (= effects-enabled (boolean (g/error-fatal? (g/node-value font-node :build-targets))))))))))

;; Existing Vector resources without runtime use the protobuf's Static default.
(deftest vector-font-without-glyph-generation-defaults-to-static
  (test-util/with-loaded-project
    (let [font-node (test-util/resource-node project "/fonts/vector_implicit_dynamic.font")
          build-targets (g/valid-node-value font-node :build-targets)
          font-map (get-in build-targets [0 :user-data :pb-map])]
      (is (false? (g/node-value font-node :runtime)))
      (is (not (:runtime (g/node-value font-node :save-value))))
      (is (:glyph-bank font-map))
      (is (not (:font font-map))))))

;; Editor builds preserve the selected static or dynamic vector glyph-generation
;; mode.
(deftest vector-build-preserves-glyph-generation
  (test-util/with-temp-project-content
    {"/vector.font" {:font "/builtins/fonts/vera_mo_bd.ttf"
                     :material "/builtins/fonts/font-vector.material"
                     :vector-font-mode :vector-font-mode-vector
                     :runtime false
                     :size 15
                     :outline-alpha 1.0
                     :outline-width 2.0
                     :shadow-alpha 1.0
                     :shadow-blur 2
                     :characters "A"}}
    (test-util/set-setting! (test-util/resource-node project "/game.project") ["shader" "exclude_gles_sm100"] true)
    (let [font-node (test-util/resource-node project "/vector.font")]
      (doseq [runtime [false true]]
        (prop! font-node :runtime runtime)
        (with-open [_ (test-util/build! font-node)]
          (let [font-map (protobuf/pb->map-with-defaults (test-util/built-pb font-node Font$FontMap))]
            (is (= 15 (:size font-map)))
            (is (true? (:vector-bitmap-effects font-map)))
            (if runtime
              (do
                (is (= "/builtins/fonts/vera_mo_bd.ttf" (:font font-map)))
                (is (= "A" (:characters font-map)))
                (is (= "" (:glyph-bank font-map))))
              (let [glyph-bank (protobuf/bytes->map-with-defaults GlyphBankProto$GlyphBank
                                                                  (Files/readAllBytes (.toPath (workspace/build-path workspace (:glyph-bank font-map)))))]
                (is (= "" (:font font-map)))
                (is (= "" (:characters font-map)))
                (is (= :type-vector (:image-format glyph-bank)))
                (is (true? (:vector-bitmap-effects glyph-bank)))
                (is (pos? (.size ^ByteString (:vector-data glyph-bank))))
                (is (pos? (.size ^ByteString (:glyph-data glyph-bank))))))))))))

;; Verifies cheap style metadata preserves style choices, effect support,
;; and markup diagnostics for bitmap, SDF, vector, and BMFont resources.
(deftest font-style-info-preserves-font-diagnostics
  (doseq [[project-path font-path]
          [["test/resources/test_project" "/fonts/score.font"]
           ["test/resources/test_project" "/editor1/test.font"]
           ["test/resources/test_project" "/fonts/vector_implicit_dynamic.font"]
           ["test/resources/reload_unchanged_project" "/editable/bitmap-font.font"]]]
    (testing font-path
      (test-util/with-loaded-project project-path
        (let [font-node (test-util/resource-node project font-path)
              font-style-info (g/node-value font-node :font-style-info)
              font-map (g/node-value font-node :font-map)]
          (is (= (font/style-choices font-map) (font/style-choices font-style-info)))
          (doseq [style ["" "default" "link" "missing"]]
            (is (= (font/style-error font-node font-map style)
                   (font/style-error font-node font-style-info style))))
          (doseq [effect [:outline :shadow]]
            (is (= (font/supports-effect? font-map effect)
                   (font/supports-effect? font-style-info effect))))
          (doseq [text ["" "A" "<outline>A</shadow>"
                        "<outline>A</outline>"
                        "<outline size=2>A</outline>"
                        "<size=200%><outline size=1>A</outline></size>"
                        "<shadow blur=2>A</shadow>"
                        "<gradient type=radial radius-x=0 color0=#FF0000>A</gradient>"]]
            (testing text
              (is (= (font/markup-error font-node :text font-map text)
                     (font/markup-error font-node :text font-style-info text))))))))))

(deftest style-authoring-undo-and-validation
  (test-util/with-loaded-project
    (let [node (test-util/resource-node project "/editor1/test.font")
          font-outline (g/node-value node :node-outline)
          styles-outline (first (:children font-outline))
          children (:children styles-outline)
          default-node (:node-id (first children))
          link-node (:node-id (second children))]
      (is (= ["Styles"] (mapv (comp test-util/localization :label) (:children font-outline))))
      (is (= (g/node-value node :styles-node) (:node-id styles-outline)))
      (is (true? (:read-only styles-outline)))
      (is (= ["(default)" "link" "link:hover" "link:active"] (mapv (comp test-util/localization :label) children)))
      (is (= "Name" (test-util/localization (get-in (g/node-value link-node :_properties) [:properties :id :label]))))
      (is (= "Markup" (test-util/localization (get-in (g/node-value link-node :_properties) [:properties :markup :label]))))
      (is (= ["" "(default)" "link" "link:hover" "link:active"]
             (mapv second (:options (font/style-choices (g/node-value node :font-map))))))
      (is (= "Font style 'missing' does not exist."
             (test-util/localization (g/error-message (font/style-error node (g/node-value node :font-map) "missing")))))
      (is (coll/every? #(not= (:icon font-outline) (:icon %)) children))
      (is (true? (:read-only (first children))))
      (is (true? (get-in (g/node-value default-node :_properties) [:properties :id :read-only?])))
      (g/reset-undo! :undo/global)
      (g/set-property! link-node :id "notice")
      (g/set-property! link-node :markup "<color=#ff6600><ul><wave amplitude=2>")
      (is (nil? (g/node-value link-node :build-errors)))
      (is (= "notice" (get-in (g/node-value node :save-value) [:styles 1 :name])))
      (is (= ["notice" "notice"] (get-in (font/style-choices (g/node-value node :font-map)) [:options 2])))
      (g/undo! :undo/global)
      (g/undo! :undo/global)
      (is (= "link" (g/node-value link-node :id)))
      (g/redo! :undo/global)
      (g/redo! :undo/global)
      (is (= "notice" (g/node-value link-node :id)))
      (test-util/with-prop [link-node :id "link:hover"]
        (is (g/error-fatal? (test-util/prop-error link-node :id))))
      (doseq [markup ["<shake fit=span><color=#FC6600><size=25%>" "<link>" "<sprite id=icon>"]]
        (test-util/with-prop [link-node :markup markup]
          (is (nil? (test-util/prop-error link-node :markup)))
          (is (nil? (g/node-value link-node :build-errors)))))
      (test-util/with-prop [link-node :markup "<size=invalid>"]
        (is (g/error-fatal? (test-util/prop-error link-node :markup)))
        (is (g/error-fatal? (g/node-value node :build-targets))))
      (g/transact (mapv #(g/delete-node (:node-id %)) (subvec children 1)))
      (let [saved (g/node-value node :save-value)]
        (is (= [{:name "default"}] (:styles saved)))
        (is (= ["default"] (mapv :name (:styles (font/sanitize-font {} nil saved)))))
        (is (= 1 (count (FontStyles/compileStyles (protobuf/map->pb Font$FontDesc saved)))))))))

(deftest style-errors-preserve-font-outline
  (test-util/with-loaded-project
    (let [node (test-util/resource-node project "/editor1/test.font")
          original-children (get-in (g/node-value node :node-outline) [:children 0 :children])
          style-node (:node-id (second original-children))]
      (doseq [[property value severity outline-errors] [[:markup "<outline size=2>" :warning [false false false false]]
                                                        [:markup "<size=invalid>" :fatal [false true false false]]
                                                        [:id "link:hover" :fatal [false true true false]]]]
        (testing (str property " " value)
          (test-util/with-prop [style-node property value]
            (let [build-errors (g/node-value style-node :build-errors)
                  font-outline (g/node-value node :node-outline)
                  children (get-in font-outline [:children 0 :children])]
              (is (= severity (:severity (test-util/prop-error style-node property))))
              (is (g/error-package? build-errors))
              (is (= node (:node-id font-outline)))
              (is (= (mapv :node-id original-children) (mapv :node-id children)))
              (is (= outline-errors (mapv :outline-error? children)))
              (is (= (= :fatal severity) (g/error-fatal? (g/node-value node :build-targets))))))
          (is (= original-children (get-in (g/node-value node :node-outline) [:children 0 :children]))))))))

(deftest style-capability-warnings-allow-builds
  (test-util/with-loaded-project
    (let [node (test-util/resource-node project "/editor1/test.font")
          style-node (:node-id (second (g/node-value node :style-infos)))]
      (g/set-property! style-node :markup "<outline size=2>")
      (is (g/error-warning? (test-util/prop-error style-node :markup)))
      (is (vector? (g/node-value node :build-targets)))
      (is (not (g/error? (build/resolve-node-dependencies node project))))
      (g/set-property! style-node :markup "<outline size=1>")
      (is (nil? (test-util/prop-error style-node :markup)))
      (g/set-property! style-node :markup "<outline alpha=0.5><shadow alpha=0.25>")
      (is (nil? (test-util/prop-error style-node :markup)))
      (let [compiled (g/node-value style-node :compiled-style)]
        (is (instance? FontRenderer$Style compiled))
        (test-util/with-prop [node :outline-width 0]
          (is (g/error-warning? (test-util/prop-error style-node :markup)))
          (is (vector? (g/node-value node :build-targets)))
          (is (identical? compiled (g/node-value style-node :compiled-style)))))
      (g/set-property! style-node :markup "<size=invalid>")
      (is (g/error-fatal? (g/node-value node :build-targets))))))

(deftest default-style-markup-follows-font-settings
  ;; The read-only default markup is derived from the current font properties.
  (test-util/with-loaded-project
    (let [node (test-util/resource-node project "/editor1/test.font")
          default-node (:node-id (first (g/node-value node :style-infos)))
          original-markup "<outline size=1.0 alpha=0.1><shadow x=1.0 y=2.0 blur=1.0 alpha=0.5>"
          updated-markup "<outline size=2.375 alpha=0.12345679><shadow x=-1.25 y=2.5 blur=0.0 alpha=0.375>"]
      (is (= original-markup (g/node-value default-node :markup)))
      (is (= original-markup (get-in (g/node-value default-node :_properties) [:properties :markup :value])))
      (is (true? (get-in (g/node-value default-node :_properties) [:properties :markup :read-only?])))
      (g/reset-undo! :undo/global)
      (g/transact [(g/set-property node :outline-width 2.375)
                   (g/set-property node :outline-alpha 0.12345679)
                   (g/set-property node :shadow-x -1.25)
                   (g/set-property node :shadow-y 2.5)
                   (g/set-property node :shadow-blur 0)
                   (g/set-property node :shadow-alpha 0.375)])
      (is (= updated-markup (g/node-value default-node :markup)))
      ;; Save only the default style's name. Its generated properties should compile
      ;; identically to an authored style containing the displayed markup.
      (let [saved (g/node-value node :save-value)
            generated (get-in (g/node-value node :build-targets) [0 :user-data :pb-map :styles 0])
            [_ copied] (mapv protobuf/pb->map-with-defaults
                             (FontStyles/compileStyles
                               (protobuf/map->pb Font$FontDesc
                                                 (assoc saved :styles [{:name "default"}
                                                                       {:name "copy" :markup updated-markup}]))))]
        (is (= {:name "default"} (first (:styles saved))))
        (is (= (dissoc generated :name :name-hash) (dissoc copied :name :name-hash))))
      ;; Property history must invalidate the derived markup rather than leave stale effects.
      (g/undo! :undo/global)
      (is (= original-markup (g/node-value default-node :markup)))
      (g/redo! :undo/global)
      (is (= updated-markup (g/node-value default-node :markup)))
      (g/transact [(g/set-property node :outline-alpha 0)
                   (g/set-property node :shadow-alpha 0)])
      (is (= "" (g/node-value default-node :markup)))
      (is (= {:name "default"} (g/node-value default-node :style-msg))))))

(deftest styles-save-and-reload
  (test-util/with-scratch-project "test/resources/reload_unchanged_project"
    (let [node (test-util/resource-node project "/editable/bitmap-font.font")
          children (get-in (g/node-value node :node-outline) [:children 0 :children])
          link (:node-id (second children))]
      (g/set-property! link :id "notice")
      (g/set-property! link :markup "<color=#aa3300><ul>")
      (test-util/save-project! project)
      (let [saved (g/node-value node :save-value)]
        (is (= "notice" (get-in saved [:styles 1 :name])))
        (test-util/write-file-resource! workspace "/editable/roundtrip.font" saved)
        (workspace/resource-sync! workspace)
        (let [reloaded (test-util/resource-node project "/editable/roundtrip.font")]
          (is (= (:styles saved) (:styles (g/node-value reloaded :save-value))))
          (is (= ["(default)" "notice" "link:hover" "link:active"]
                 (mapv (comp test-util/localization :label) (get-in (g/node-value reloaded :node-outline) [:children 0 :children])))))))))

(when (gl/supported?)
  (deftest opening-font-view-dispatches-input
    (test-util/with-loaded-project
      (let [[_node view] (test-util/open-scene-view! project app-view "/editor1/test.font" 320 240
                                                     (get-in (workspace/get-resource-type workspace "font") [:view-opts :scene]))
            input-context (scene/input-dispatch-context view)
            final-state (reduce (fn [input-state action-type]
                                  (scene/dispatch-input-action
                                    input-context
                                    input-state
                                    (scene/augment-action view {:type action-type
                                                                :x 160.0
                                                                :y 120.0
                                                                :screen-x 160.0
                                                                :screen-y 120.0
                                                                :button :primary
                                                                :click-count 1
                                                                :modifiers #{}})))
                                (input/make-input-state)
                                [:mouse-moved :mouse-pressed :mouse-released])]
        (is (= [160.0 120.0] (:view-pos final-state)))
        (is (= #{} (:mouse-buttons final-state)))))))

(deftest add-style-command-and-selected-preview
  (test-util/with-loaded-project
    (let [[node view] (test-util/open-scene-view! project app-view "/editor1/test.font" 320 240
                                                  (get-in (workspace/get-resource-type workspace "font") [:view-opts :scene]))
          styles-node (g/node-value node :styles-node)]
      (is (= "Style: (default)" (g/node-value view :tool-info-text)))
      (doseq [[parent name] [[node "style"] [styles-node "style1"]]]
        (let [contexts [{:name :workbench :env {:selection [parent] :app-view app-view}}]]
          (is (test-util/handler-enabled? :edit.add-embedded-component contexts nil))
          (test-util/handler-run :edit.add-embedded-component contexts nil)
          (let [styles (g/node-value node :style-infos)
                added (:node-id (peek styles))]
            (is (= name (g/node-value added :id)))
            (is (= added (:node-id (peek (get-in (g/node-value node :node-outline) [:children 0 :children])))))
            (g/set-property! added :markup "<color=#ff6600><ul>")
            (app-view/select! app-view [added])
            (is (= {nil {:style name}} (g/node-value view :preview-overrides)))
            (is (= (str "Style: " name) (g/node-value view :tool-info-text)))
            (let [renderables (g/node-value view :all-renderables)
                  font-renderable (coll/first-where #(= node (:node-id %)) (get renderables pass/transparent))]
              (is (= name (get-in font-renderable [:user-data :text-layout :style])))))))
      (let [style-node (:node-id (peek (g/node-value node :style-infos)))]
        (g/set-property! style-node :id "notice")
        (is (= "Style: notice" (g/node-value view :tool-info-text)))
        (is (= {nil {:style "notice"}} (g/node-value view :preview-overrides))))
      (doseq [selection [[(:node-id (first (g/node-value node :style-infos)))] [styles-node] [node] []]]
        (app-view/select! app-view selection)
        (is (= "Style: (default)" (g/node-value view :tool-info-text)))
        (is (= {nil {:style "default"}} (g/node-value view :preview-overrides)))
        (let [renderables (g/node-value view :all-renderables)
              font-renderable (coll/first-where #(= node (:node-id %)) (get renderables pass/transparent))]
          (is (= "default" (get-in font-renderable [:user-data :text-layout :style]))))))))

;; Omitted fields must load like explicit protobuf defaults, including cached
;; save data.
(deftest font-omitted-properties-match-defaults
  (let [base {:font "/builtins/fonts/vera_mo_bd.ttf"
              :material "/builtins/fonts/font.material"
              :characters "A"}
        defaults (assoc base
                   :runtime (protobuf/default Font$FontDesc :runtime)
                   :vector-font-mode (protobuf/default Font$FontDesc :vector-font-mode)
                   :size (protobuf/default Font$FontDesc :size))]
    (test-util/with-temp-project-content
      {"/omitted.font" base
       "/explicit.font" defaults
       "/vector-omitted.font" (assoc base :vector-font-mode :vector-font-mode-vector)
       "/vector-explicit.font" (assoc base :vector-font-mode :vector-font-mode-vector :runtime false :size 0)}
      (doseq [[omitted explicit] [["/omitted.font" "/explicit.font"]
                                  ["/vector-omitted.font" "/vector-explicit.font"]]]
        (let [omitted-node (test-util/resource-node project omitted)
              explicit-node (test-util/resource-node project explicit)]
          (doseq [output [:vector-font-mode :runtime :size :save-value]]
            (is (= (g/node-value explicit-node output)
                   (g/node-value omitted-node output))
                (str omitted " " output)))
          (is (false? (g/node-value omitted-node :runtime)))
          (is (zero? (g/node-value omitted-node :size))))))))

;; Sanitization must recognize the same scalable and bitmap extensions as
;; resource loading.
(deftest font-extension-case-does-not-change-sanitization
  (doseq [extension ["ttf" "otf" "fnt"]]
    (let [desc {:material "/builtins/fonts/font.material"
                :output-format :type-distance-field}]
      (is (= (dissoc (font/sanitize-font {} nil (assoc desc :font (str "/font." extension))) :font)
             (dissoc (font/sanitize-font {} nil (assoc desc :font (str "/font." (s/upper-case extension)))) :font))))))
