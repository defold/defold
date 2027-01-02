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

(ns editor.protobuf-types-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.defold-project :as project]
            [editor.editor-extensions :as extensions]
            [editor.form :as form]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll])
  (:import [com.dynamo.graphics.proto Graphics$TextureProfiles]
           [javafx.css PseudoClass]
           [javafx.scene Node]
           [javafx.scene.control Label ListView ScrollPane]
           [javafx.scene.layout AnchorPane]))

(def ^:private project-path "test/resources/all_types_project")

;; Keep KTX2 Format leaves Formats editable for other image types.
;; The flag survives serialization, and clearing it restores clean state.
(deftest keep-ktx2-format-profile-edit
  (test-util/with-loaded-project project-path
    (let [node (test-util/resource-node project "/test.texture_profiles")
          {:keys [sections form-ops]} (g/node-value node :form-data)
          profiles-field (coll/first-where #(= [:profiles] (:path %)) (:fields (first sections)))
          platforms-field (first (get-in profiles-field [:panel-form :sections 0 :fields]))
          field (coll/first-where #(= [:keep-ktx2-format] (:path %))
                                  (get-in platforms-field [:panel-form :sections 0 :fields]))
          path [:profiles 0 :platforms 0 :keep-ktx2-format]
          original-formats (get-in (g/node-value node :save-value) [:profiles 0 :platforms 0 :formats])
          parent (AnchorPane.)

          check-formats-editable!
          (fn check-formats-editable! []
            (test-util/refresh-form!)
            (let [content (.getContent ^ScrollPane (.lookup parent "ScrollPane"))
                  ^ListView formats-list (coll/first-where
                                           #(= [[0 :texture-format-rgba]] (vec (.getItems ^ListView %)))
                                           (.lookupAll content ".list-view"))]
              (is (some? formats-list))
              (when formats-list
                (is (false? (.isDisabled formats-list))))
              (is (coll/any? #(= "Formats" (.getText ^Label %))
                             (.lookupAll content ".label")))
              (doseq [^Node checkbox (.lookupAll content ".check-box")]
                (is (false? (.isDisabled checkbox)))))
            (is (= original-formats (get-in (g/node-value node :save-value) [:profiles 0 :platforms 0 :formats]))))]

      (with-open [_ (test-util/open-form! workspace project parent node)]
        (is (= :boolean (:type field)))
        (is (false? (:default field)))
        (is (= "texture-profiles.profiles.platforms.keep-ktx2-format" (:localization-key field)))
        (is (false? (g/node-value node :dirty)))
        (check-formats-editable!)
        (g/transact ((:set form-ops) (:user-data form-ops) path true))
        (check-formats-editable!)
        (is (true? (g/node-value node :dirty)))
        (is (true? (get-in (->> (g/node-value node :save-value)
                                (protobuf/map->pb Graphics$TextureProfiles)
                                .toByteArray
                                (protobuf/bytes->map-with-defaults Graphics$TextureProfiles))
                           path)))
        (g/transact ((:set form-ops) (:user-data form-ops)
                                     [:profiles 0 :platforms 0 :formats 0 :format] :texture-format-rgb))
        (is (= :texture-format-rgb
               (get-in (g/node-value node :save-value) [:profiles 0 :platforms 0 :formats 0 :format])))
        (g/transact
          [((:set form-ops) (:user-data form-ops) [:profiles 0 :platforms 0 :formats] original-formats)
           ((:clear form-ops) (:user-data form-ops) path)])
        (check-formats-editable!)
        (is (false? (g/node-value node :dirty)))))))

;; Missing compressors/presets return build errors without throwing.
;; Existing compatibility checks must still block invalid builds.
(deftest texture-profile-build-validation
  (test-util/with-scratch-project project-path
    (let [node (test-util/resource-node project "/test.texture_profiles")
          form-ops (:form-ops (g/node-value node :form-data))
          format-path [:profiles 0 :platforms 0 :formats 0]
          valid-format {:format :texture-format-rgba
                        :compressor "BasisU"
                        :compressor-preset "BASISU_LOW"}]
      (doseq [[field label] [[:compressor "Texture compressor"]
                             [:compressor-preset "Texture compressor preset"]]
              missing-name [nil "" "MISSING"]]
        (g/transact (form/set-value form-ops format-path (assoc valid-format field missing-name)))
        (let [error (test-util/build-error! node)]
          (is (g/error? error))
          (is (= [(str label " \"" missing-name "\" could not be found.")]
                 (mapv (comp test-util/localization g/error-message)
                       (:causes (g/flatten-errors error)))))))
      (doseq [[field value message] [[:format :texture-format-rgba32f
                                      "Texture format is not supported by the texture compressor."]
                                     [:compressor-preset "UNCOMPRESSED"
                                      "Texture preset is not supported by the texture compressor."]]]
        (g/transact (form/set-value form-ops format-path (assoc valid-format field value)))
        (let [error (test-util/build-error! node)]
          (is (g/error? error))
          (is (= [message]
                 (mapv (comp test-util/localization g/error-message)
                       (:causes (g/flatten-errors error)))))))
      (g/transact (form/set-value form-ops format-path valid-format))
      (with-open [_ (test-util/build! node)]
        (is (not (g/error? (g/node-value node :build-targets))))))))

(defn- use-app-manifest! [project manifest]
  (let [game-project (test-util/resource-node project "/game.project")]
    (g/transact (form/set-value (:form-ops (g/node-value game-project :form-data))
                                ["native_extension" "app_manifest"]
                                (g/node-value manifest :resource)))))

(defn- texture-compressor-options [node format]
  (let [panel-form-fn
        (get-in (g/node-value node :form-data)
                [:sections 0 :fields 1 :panel-form
                 :sections 0 :fields 0 :panel-form
                 :sections 0 :fields 1 :panel-form-fn])

        fields
        (get-in (panel-form-fn {:format format :compressor "Uncompressed" :compressor-preset "UNCOMPRESSED"})
                [:sections 0 :fields])]
    (into {} (:options (first fields)))))

;; The manifest filters only Basis compressors. Incompatible values must survive
;; manifest edits so that switching back restores a valid profile.
(deftest texture-profile-basis-transcoder
  (test-util/with-scratch-project project-path
    (let [node (test-util/resource-node project "/test.texture_profiles")

          manifest
          (test-util/make-resource-node! project "/textures.appmanifest")

          format-path [:profiles 0 :platforms 0 :formats 0]

          uastc-format
          {:format :texture-format-rgba
           :compressor "BasisU"
           :compressor-preset "BASISU_LOW"}]
      (g/transact (form/set-value (:form-ops (g/node-value node :form-data)) format-path uastc-format))
      (is (= :uastc (g/node-value project :basis-transcoder)))
      (is (not (g/error? (g/node-value node :build-targets))))
      (use-app-manifest! project manifest)
      (doseq [decoder [:xuastc :none :uastc]]
        (g/set-property! manifest :basis-transcoder decoder)
        (let [rgba (texture-compressor-options node :texture-format-rgba)

              astc
              (texture-compressor-options node :texture-format-rgba-astc-8x8)]
          (is (= (when (= :uastc decoder) "UASTC") (get rgba "BasisU")))
          (is (= (when (= :xuastc decoder) "XUASTC") (get astc "XUASTC")))
          (is (contains? rgba "Uncompressed"))
          (is (contains? astc "ASTC")))
        (is (= (not= :uastc decoder) (boolean (g/error? (g/node-value node :build-targets)))))
        (is (= uastc-format (get-in (g/node-value node :save-value) format-path)))))))

;; Switching compressors picks the default. A chosen effort survives save,
;; reload and build.
(deftest xuastc-texture-profile-edit
  (test-util/with-scratch-project project-path
    (let [node (test-util/resource-node project "/test.texture_profiles")

          manifest
          (test-util/make-resource-node! project "/textures.appmanifest")

          format-path [:profiles 0 :platforms 0 :formats 0]

          xuastc-format
          {:format :texture-format-rgba-astc-10x8
           :compressor "XUASTC"
           :compressor-preset "XUASTC_EFFORT_0"}

          form-ops (:form-ops (g/node-value node :form-data))]
      (g/transact (form/set-value form-ops format-path (assoc xuastc-format :compressor-preset "BASISU_LOW")))
      (is (= "XUASTC_EFFORT_3" (get-in (g/node-value node :save-value) (conj format-path :compressor-preset))))
      (g/transact (form/set-value form-ops (conj format-path :compressor-preset) "XUASTC_EFFORT_0"))
      (is (= xuastc-format (get-in (g/node-value node :save-value) format-path)))
      (is (g/error? (g/node-value node :build-targets)))
      (g/set-property! manifest :basis-transcoder :xuastc)
      (use-app-manifest! project manifest)
      (test-util/save-project! project)
      (let [profile-resource (g/node-value node :resource)
            read-fn (:read-fn (resource/resource-type profile-resource))

            read-opts
            (workspace/make-read-opts (g/now) workspace :include-editor-dependencies false)]
        (is (= xuastc-format (get-in (read-fn read-opts profile-resource profile-resource) format-path))))
      (with-open [_ (test-util/build! node)]
        (is (not (g/error? (g/node-value node :build-targets))))))))

;; The open form must highlight the offending field before building,
;; and clear the error when the profile is repaired through its form operations.
(deftest texture-profile-form-validation
  (test-util/with-scratch-project project-path
    (let [node (test-util/resource-node project "/test.texture_profiles")

          manifest
          (test-util/make-resource-node! project "/textures.appmanifest")

          form-ops (:form-ops (g/node-value node :form-data))
          format-path [:profiles 0 :platforms 0 :formats 0]
          valid-format {:format :texture-format-rgba
                        :compressor "BasisU"
                        :compressor-preset "BASISU_LOW"}
          parent (AnchorPane.)

          set-format!
          (fn set-format! [format]
            (g/transact (form/set-value form-ops format-path format))
            (test-util/refresh-form!))

          find-error-fields (fn find-error-fields []
                              (let [content (.getContent ^ScrollPane (.lookup parent "ScrollPane"))]
                                (filterv #(.contains (.getPseudoClassStates ^Node %)
                                                     (PseudoClass/getPseudoClass "error"))
                                         (.lookupAll content ".ext-combo-box"))))]
      (with-open [_ (test-util/open-form! workspace project parent node)]
        (doseq [[field value field-text] [[:compressor "MISSING" "MISSING"]
                                          [:compressor-preset "MISSING" "MISSING"]
                                          [:compressor-preset "UNCOMPRESSED" "UNCOMPRESSED"]
                                          [:format :texture-format-rgba32f "BasisU"]]]
          (testing (str field "=" value)
            (set-format! (assoc valid-format field value))
            (ui/run-now
              (let [error-fields (find-error-fields)]
                (is (= 1 (count error-fields)))
                (when-let [^Node error-field (first error-fields)]
                  (is (false? (.isDisabled error-field)))
                  (is (coll/any? #(= field-text (.getText ^Label %))
                                 (.lookupAll error-field ".label"))))))
            (set-format! valid-format)
            (ui/run-now
              (is (coll/empty? (find-error-fields))))))
        (g/set-property! manifest :basis-transcoder :xuastc)
        (use-app-manifest! project manifest)
        (set-format! {:format :texture-format-rgba-astc-10x8 :compressor "XUASTC"})
        (ui/run-now
          (let [content (.getContent ^ScrollPane (.lookup parent "ScrollPane"))

                labels
                (coll/into-> (.lookupAll content ".label") #{}
                  (map #(.getText ^Label %)))]
            (is (contains? labels "XUASTC"))
            (is (contains? labels "Compressor Preset"))
            (is (contains? labels "Effort 3 (default)"))
            (is (coll/empty? (find-error-fields)))))))))

(deftest test-load
  (with-clean-system
    (is (let [workspace (test-util/setup-workspace! project-path)
              project (test-util/setup-project! workspace)]
          true))))

(def ^:private expected-dependencies
  {"/test.animationset" ["/test2.animationset"]
   "/test.atlas" ["/builtins/graphics/particle_blob.png"]
   "/test.camera" []
   "/test.collection" []
   "/test.compute" ["/test.cp"]
   "/test.cp" []
   "/test_embedded_gos.collection" ["/test.collection"
                                    "/main.collection"
                                    "/test.tilemap"
                                    "/test2.go"
                                    "/test.font"
                                    "/test.material"
                                    "/test.gltf"
                                    "/builtins/materials/model.material"
                                    "/test.wav"
                                    "/test.atlas"
                                    "/builtins/materials/sprite.material"]
   "/test_embedded_gos_referenced_components.collection" ["/test.camera"
                                                          "/test.collectionfactory"
                                                          "/test.collectionproxy"
                                                          "/test.collisionobject"
                                                          "/test.factory"
                                                          "/test.gui"
                                                          "/test.label"
                                                          "/test.model"
                                                          "/test.particlefx"
                                                          "/test.script"
                                                          "/test.sound"
                                                          "/test.sprite"
                                                          "/test.tilemap"
                                                          "/test.wav"]
   "/test.collectionfactory" ["/test.collection"]
   "/test.collectionproxy" ["/test.collection"]
   "/test.collisionobject" ["/test.tilemap"]
   "/test.cubemap" ["/builtins/graphics/particle_blob.png"]
   "/test.gltf" []
   "/test.gltf/meshes/Cube.001_0" []
   "/test.gltf/materials/default_0.material" ["/builtins/materials/gltf.fp"
                                              "/builtins/materials/gltf.vp"]
   "/test.display_profiles" []
   "/test.factory" ["/test2.go"]
   "/test.font" ["/builtins/fonts/vera_mo_bd.ttf"
                 "/builtins/fonts/font.material"]
   "/test.fp" []
   "/test.gamepads" []
   "/test.go" ["/test.camera"
               "/test.collectionfactory"
               "/test.collectionproxy"
               "/test.collisionobject"
               "/test.factory"
               "/test.gui"
               "/test.label"
               "/test.model"
               "/test.particlefx"
               "/test.script"
               "/test.sound"
               "/test.sprite"
               "/test.tilemap"
               "/test.wav"]
   "/test2.go" []
   "/test_embedded_components.go" ["/test.collection"
                                   "/main.collection"
                                   "/test.tilemap"
                                   "/test2.go"
                                   "/test.font"
                                   "/test.material"
                                   "/test.gltf"
                                   "/builtins/materials/model.material"
                                   "/test.wav"
                                   "/test.atlas"
                                   "/builtins/materials/sprite.material"]
   "/test.gui" ["/test.gui_script"
                "/test2.gui"
                "/test.atlas"
                "/test.particlefx"
                "/test.material"
                "/test.font"]
   "/test.gui_script" []
   "/test.input_binding" []
   "/test.json" []
   "/test.label" ["/test.font"
                  "/test.material"]
   "/test.lua" []
   "/test.material" ["/test.vp"
                     "/test.fp"]
   "/test.model" ["/test.gltf"
                  "/test.material"
                  "/test.animationset"]
   "/test.particlefx" ["/test.tilesource"
                       "/test.material"]
   "/test.render" ["/test.render_script"
                   "/test.material"]
   "/test.render_script" []
   "/test.script" []
   "/test.sound" ["/test.wav"]
   "/test.sprite" ["/test.atlas"
                   "/test.material"]
   "/test.texture_profiles" []
   "/test.tilemap" ["/test.tilesource"
                    "/test.material"]
   "/test.tilesource" ["/builtins/graphics/particle_blob.png"]
   "/test.vp" []
   "/test.wav" []
   "/test2.animationset" []
   "/test2.gui" ["/test.material"]})

(def ^:private expected-editor-dependencies
  {"/test.animationset" []
   "/test.atlas" []
   "/test.camera" []
   "/test.collection" []
   "/test.collectionfactory" []
   "/test.collectionproxy" []
   "/test.collisionobject" []
   "/test.compute" []
   "/test.cp" []
   "/test.cubemap" []
   "/test.display_profiles" []
   "/test.factory" []
   "/test.font" ["/builtins/fonts/font-vector.fp"
                 "/builtins/fonts/font-vector.vp"]
   "/test.fp" []
   "/test.gamepads" []
   "/test.gltf" ["/test.gltf/materials/default_0.material"]
   "/test.gltf/meshes/Cube.001_0" ["/test.gltf"]
   "/test.gltf/materials/default_0.material" []
   "/test.go" []
   "/test.gui" ["/builtins/fonts/default.font"]
   "/test.gui_script" []
   "/test.input_binding" []
   "/test.json" []
   "/test.label" []
   "/test.lua" []
   "/test.material" []
   "/test.model" []
   "/test.particlefx" []
   "/test.render" []
   "/test.render_script" []
   "/test.script" []
   "/test.sound" []
   "/test.sprite" []
   "/test.texture_profiles" []
   "/test.tilemap" []
   "/test.tilesource" []
   "/test.vp" []
   "/test.wav" []
   "/test2.animationset" []
   "/test2.go" []
   "/test2.gui" ["/builtins/fonts/default.font"]
   "/test_embedded_components.go" []
   "/test_embedded_gos.collection" []
   "/test_embedded_gos_referenced_components.collection" []})

(defn fallback-dependencies-fn [resource-type]
  (when (#{"cp"
           "fp"
           "glb"
           "gltf"
           "gui_script"
           "json"
           "lua"
           "render_script"
           "script"
           "vp"
           "wav"}
         (:ext resource-type))
    (constantly [])))

(deftest dependencies
  (with-clean-system
    (let [workspace (test-util/setup-workspace! project-path)
          project (test-util/setup-project! workspace)
          resource-nodes (g/node-value project :nodes-by-resource-path)
          basis (g/now)]
      (doseq [[resource-path node-id] resource-nodes
              :when (.startsWith resource-path "/test")]
        (let [resource (resource-node/resource basis node-id)
              resource-type (resource/resource-type resource)
              dependencies-fn (or (:dependencies-fn resource-type) (fallback-dependencies-fn resource-type))
              save-value (g/node-value node-id :save-value)
              expected-dependencies (expected-dependencies resource-path)
              expected-editor-dependencies (expected-editor-dependencies resource-path)]
          (is (some? dependencies-fn) (format "%s has no dependencies-fn" resource-path))
          (is (some? expected-dependencies) resource-path)
          (is (some? expected-editor-dependencies) resource-path)
          (is (= (sort expected-dependencies)
                 (sort (dependencies-fn
                         (workspace/make-read-opts basis workspace :include-editor-dependencies false)
                         resource
                         save-value)))
              resource-path)
          (is (= (sort (set (concat expected-dependencies expected-editor-dependencies)))
                 (sort (dependencies-fn
                         (workspace/make-read-opts basis workspace :include-editor-dependencies true)
                         resource
                         save-value)))
              resource-path))))))

(deftest load-order-sanity
  (with-clean-system
    (let [workspace (test-util/setup-workspace! project-path)
          extensions (extensions/make)
          project (project/make-project workspace extensions)

          node-id+resource-pairs
          (project/make-node-id+resource-pairs (g/node-value project :resources))

          node-load-infos
          (project/read-nodes node-id+resource-pairs)

          load-order
          (into {}
                (map-indexed (fn [node-index {:keys [resource]}]
                               [(resource/proj-path resource) node-index]))
                node-load-infos)]

      (doseq [[resource-path dependencies] (coll/merge-with into expected-dependencies expected-editor-dependencies)
              dependency (distinct dependencies)]
        (is (< (load-order dependency) (load-order resource-path)) (format "%s before %s" dependency resource-path))))))

(def non-broken-dependencies
  {"/broken_embedded_gos.collection" [] ; embedded instance broken, so no dependencies
   "/broken_embedded_components.go" [#_"/test.collection" ; clobbered data field
                                     "/main.collection"
                                     "/test.tilemap"
                                     "/test2.go"
                                     "/test.font"
                                     "/test.material"
                                     "/builtins/assets/gltf/cube.gltf"
                                     "/builtins/materials/model.material"
                                     "/test.wav"
                                     "/test.atlas"
                                     "/builtins/materials/sprite.material"]})

(deftest broken-embedded-data-gives-no-dependencies
  (log/without-logging ; skip warnings about <<<<<<<< in game.project, BORK in go/collection
    (with-clean-system
      (let [workspace (test-util/setup-workspace! "test/resources/broken_project")
            project (test-util/setup-project! workspace)
            resource-nodes (g/node-value project :nodes-by-resource-path)
            basis (g/now)]
        (let [broken-go (resource-nodes "/broken_embedded_components.go")
              broken-collection (resource-nodes "/broken_embedded_gos.collection")]
          (doseq [node-id [broken-go broken-collection]]
            (let [resource (g/node-value node-id :resource)
                  resource-path (resource/resource->proj-path resource)
                  resource-type (resource/resource-type resource)
                  dependencies-fn (or (:dependencies-fn resource-type) (fallback-dependencies-fn resource-type))
                  source-value (g/node-value node-id :source-value)]
              (is (some? dependencies-fn) (format "%s has no dependencies-fn" resource-path))
              (is (= (sort (non-broken-dependencies resource-path))
                     (sort (dependencies-fn
                             (workspace/make-read-opts basis workspace :include-editor-dependencies false)
                             resource
                             source-value)))
                  resource-path))))))))
