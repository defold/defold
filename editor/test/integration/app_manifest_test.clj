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

(ns integration.app-manifest-test
  (:require [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-manifest :as app-manifest]
            [editor.code.data :as data]
            [editor.editor-extensions.graph :as ext-graph]
            [editor.editor-extensions.runtime :as rt]
            [editor.resource-node :as resource-node]
            [editor.yaml :as yaml]
            [integration.test-util :as test-util]
            [util.coll :as coll]))

(deftest windows-library-name-load-migration-test
  (let [migrated-content
        (test-util/with-loaded-project
          (let [manifest-node (test-util/resource-node project "/app_manifest/legacy_windows_library_names.appmanifest")
                manifest (g/node-value manifest-node :manifest)
                save-data (g/node-value manifest-node :save-data)
                original-manifest (yaml/load (slurp (:resource save-data)) keyword)]
            (doseq [platform app-manifest/windows]
              (is (= ["script_box2d_defold" "gamesys_model" "gamesys_rig"]
                     (get-in manifest [:platforms platform :context :excludeLibs])))
              (is (= ["script_box2d" "gamesys_model_null" "gamesys_rig_null"]
                     (get-in manifest [:platforms platform :context :libs])))
              (is (= ["font_render" "dmbedtls" "dmbedtls_noasan" "gameobject" "font_render" "dmbedtls" "dmbedtls_noasan"]
                     (get-in manifest [:platforms platform :context :engineLibs]))))
            (is (= ["font_render" "dmbedtls" "dmbedtls_noasan"]
                   (get-in manifest [:platforms :win32 :context :excludeLibs])))
            (is (= ["font_render" "dmbedtls" "dmbedtls_noasan" "libbox2d_defold" "libopus.lib" "vpx" "vulkan-1" "libcustom.lib"]
                   (get-in manifest [:platforms :win32 :context :libs])))
            (is (= ["font_render" "font_render" "dmbedtls" "dmbedtls" "dmbedtls_noasan" "dmbedtls_noasan"]
                   (get-in manifest [:platforms :win32 :context :engineLibs])))
            (testing "Other platforms, the root context, and symbols are preserved"
              (doseq [path [[:context]
                            [:platforms :common]
                            [:platforms :x86_64-linux]
                            [:platforms :win32 :context :symbols]]]
                (is (= (get-in original-manifest path) (get-in manifest path)))))
            (is (true? (:dirty save-data)))
            (let [content (resource-node/save-data-content save-data)]
              (is (= manifest (yaml/load content keyword)))
              content)))]
    (testing "Reloading a migrated manifest does not mark it dirty"
      (test-util/with-temp-project-content
        {"/current.appmanifest" (data/string->lines migrated-content)}
        (let [manifest-node (test-util/resource-node project "/current.appmanifest")
              save-data (g/node-value manifest-node :save-data)]
          (is (false? (:dirty save-data)))
          (is (= migrated-content (resource-node/save-data-content save-data))))))))

;; Verifies legacy macOS Vulkan manifests migrate all platform entries on load
;; and remain unchanged after saving and reloading.
(deftest legacy-macos-vulkan-load-migration-test
  (doseq [[filename selection] [["vulkan.appmanifest" :vulkan]
                                ["vulkan_and_opengl_osx.appmanifest" :open-gl-vulkan]]]
    (let [migrated-content
          (test-util/with-loaded-project
            (let [node (test-util/resource-node project (str "/app_manifest/" filename))
                  manifest (g/node-value node :manifest)
                  save-data (g/node-value node :save-data)
                  original (yaml/load (slurp (:resource save-data)) keyword)]
              (doseq [platform app-manifest/macos]
                (is (not-any? #{"platform"} (get-in original [:platforms platform :context :excludeLibs])))
                (is (some #{"platform"} (get-in manifest [:platforms platform :context :excludeLibs]))))
              (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx)))
              (is (true? (:dirty save-data)))
              (is (= manifest (-> original
                                  (#'app-manifest/migrate-windows-library-names)
                                  (#'app-manifest/migrate-windows-vulkan-selection)
                                  (#'app-manifest/migrate-macos-vulkan-platform)
                                  (#'app-manifest/migrate-simulator-graphics)
                                  (#'app-manifest/migrate-bullet3d-exclusions))))
              (resource-node/save-data-content save-data)))]
      (test-util/with-temp-project-content
        {"/current.appmanifest" (data/string->lines migrated-content)}
        (let [node (test-util/resource-node project "/current.appmanifest")
              save-data (g/node-value node :save-data)]
          (is (false? (:dirty save-data)))
          (is (= selection (g/node-value node :graphics-osx)))
          (is (= migrated-content (resource-node/save-data-content save-data)))))))
  (doseq [manifest [{} {:platforms {:osx {:context {:libs ["graphics_metal"]}}}}
                    {:platforms {:osx {:context {:libs ["platform_vulkan"] :excludeLibs ["platform_vulkan"]}}}}
                    {:platforms {:osx {:context {:libs ["platform_vulkan"] :excludeLibs "invalid"}}}}]]
    (is (= manifest (#'app-manifest/migrate-macos-vulkan-platform manifest)))))

(deftest unchanged-app-manifest-load-test
  (test-util/with-temp-project-content
    {"/empty.appmanifest" ["# Use engine defaults" "platforms: {}"]

     "/current.appmanifest"
     ["# Preserve comments and formatting"
      "platforms: {win32: {context: {libs: [font_render, dmbedtls, libcustom.lib]}}}"]

     "/invalid.appmanifest"
     ["platforms: ["]

     "/scalar.appmanifest"
     ["true"]

     "/malformed.appmanifest"
     ["platforms: {win32: {context: {libs: libmbedtls.lib}}, x86-win32: null, x86_64-win32: {context: {libs: [null, 42, libcustom.lib]}}}"]}
    (doseq [proj-path ["/empty.appmanifest" "/current.appmanifest" "/invalid.appmanifest" "/scalar.appmanifest" "/malformed.appmanifest"]]
      (let [manifest-node (test-util/resource-node project proj-path)
            save-data (g/node-value manifest-node :save-data)]
        (is (false? (:dirty save-data)))
        (is (= (slurp (:resource save-data))
               (resource-node/save-data-content save-data)))))))

;; Verifies legacy recording exclusions cover the Lua API, backends, service and
;; encoder, preserve unrelated settings, and migrate only once.
(deftest record-exclusion-migration-test
  (doseq [[platforms expected-libraries expected-symbols]
          [[[:osx :arm64-osx :x86_64-osx :win32 :x86-win32 :x86_64-win32]
            ["custom" "record" "record_script" "record_service"]
            ["CustomSymbol" "ScriptRecord" "EngineRecord"]]

           [[nil :common :linux :x86_64-linux :arm64-linux]
            ["custom" "record" "record_script" "record_service" "openh264"]
            ["CustomSymbol" "ScriptRecord" "EngineRecord"]]

           [[:ios :arm64-ios :arm64_sim-ios
             :android :armv7-android :arm64-android :x86_64-android
             :web :wasm-web :wasm_pthread-web]
            ["custom" "record" "record_script"]
            ["CustomSymbol" "ScriptRecord"]]]

          platform platforms
          vpx ["vpx" "vpx.lib" "libvpx" "libvpx.lib"]]
    (let [path (if platform [:platforms platform :context] [:context])

          context
          {:excludeLibs ["custom" "record" vpx]
           :excludeSymbols ["CustomSymbol"]
           :libs ["record_null" "custom"]
           :defines ["CUSTOM"]}

          manifest (assoc-in {} path context)
          migrated (#'app-manifest/migrate-record-exclusions manifest)]
      (is (= (assoc context
               :excludeLibs expected-libraries
               :excludeSymbols expected-symbols
               :libs ["custom"])
             (get-in migrated path)))
      (is (= migrated (#'app-manifest/migrate-record-exclusions migrated)))))

  (testing "Legacy Windows names and missing symbol lists"
    (let [manifest
          {:platforms
           {:x86_64-win32
            {:context
             {:excludeLibs ["librecord" "vpx"]
              :libs ["librecord_null.lib"]}}}}

          migrated
          (-> manifest
              (#'app-manifest/migrate-windows-library-names)
              (#'app-manifest/migrate-record-exclusions))]
      (is (= {:excludeLibs ["record" "record_script" "record_service"]
              :excludeSymbols ["ScriptRecord" "EngineRecord"]
              :libs []}
             (get-in migrated [:platforms :x86_64-win32 :context])))))

  (testing "Existing service and encoder exclusions are not duplicated"
    (let [context
          {:excludeLibs ["record" "vpx" "record_service" "openh264"]
           :excludeSymbols ["EngineRecord"]}]
      (is (= (assoc context
               :excludeLibs ["record" "record_service" "openh264" "record_script"]
               :excludeSymbols ["EngineRecord" "ScriptRecord"])
             (#'app-manifest/migrate-record-context context :linux)))))

  (testing "Explicit recording libraries are removed while custom libraries remain"
    (let [context
          {:excludeLibs ["record" "record_script"]
           :libs ["librecord.lib" "record_null" "record_script.lib" "librecord_service" "custom"]}]
      (is (= {:excludeLibs ["record" "record_script" "record_service" "openh264"]
              :excludeSymbols ["ScriptRecord" "EngineRecord"]
              :libs ["custom"]}
             (#'app-manifest/migrate-record-context context :linux)))))

  (testing "Partial and malformed settings are preserved"
    (doseq [context
            [nil 42 []
             {:excludeLibs ["record"]}
             {:excludeLibs ["vpx"]}
             {:excludeLibs "record"}
             {:excludeLibs [nil 42 "custom"]}
             {:excludeLibs ["record" "vpx"]
              :excludeSymbols "invalid"}
             {:excludeLibs ["record" "vpx"]
              :libs "invalid"}
             {:excludeLibs ["record" "vpx"]
              :engineLibs "invalid"}
             {:excludeLibs ["record_script"]}
             {:libs ["record"]}
             {:libs ["record_null"]
              :excludeLibs "invalid"}
             {:libs ["record_null"]
              :excludeSymbols "invalid"}]

            path [[:context]
                  [:platforms :common :context]
                  [:platforms :x86_64-linux :context]]]
      (let [manifest (assoc-in {} path context)]
        (is (= manifest (#'app-manifest/migrate-record-exclusions manifest)))))

    (doseq [manifest [nil true [] {} {:platforms []} {:platforms {:linux nil}}]]
      (is (= manifest (#'app-manifest/migrate-record-exclusions manifest))))))

;; Verifies manifests already migrated away from VPX also strip the Lua API and
;; explicit recorder libraries, while keeping unrelated libraries and settings.
(deftest native-record-exclusion-migration-test
  (doseq [platform
          [nil :common :osx :arm64-osx :x86_64-osx
           :linux :x86_64-linux :arm64-linux :win32 :x86-win32 :x86_64-win32
           :ios :arm64-ios :arm64_sim-ios
           :android :armv7-android :arm64-android :x86_64-android
           :web :wasm-web :wasm_pthread-web]

          included-key [:libs :engineLibs]
          null-library ["record_null" "record_null.lib" "librecord_null" "librecord_null.lib"]]
    (let [path (if platform [:platforms platform :context] [:context])

          linux-platform
          (or (nil? platform) (#{:common :linux} platform) (app-manifest/linux platform))

          desktop-platform
          (or linux-platform (app-manifest/desktop platform) (#{:osx :win32 :x86-win32} platform))

          context
          {:excludeLibs
           (cond-> ["custom" "record"]
             desktop-platform
             (conj "record_service")

             linux-platform
             (conj "openh264"))

           :excludeSymbols
           (cond-> ["CustomSymbol"]
             desktop-platform
             (conj "EngineRecord"))

           included-key [null-library "custom"]
           :defines ["CUSTOM"]}

          manifest (assoc-in {} path context)
          migrated (#'app-manifest/migrate-record-exclusions manifest)]
      (is (= (-> context
                 (update :excludeLibs conj "record_script")
                 (update :excludeSymbols conj "ScriptRecord")
                 (assoc included-key ["custom"]))
             (get-in migrated path)))
      (is (= migrated (#'app-manifest/migrate-record-exclusions migrated))))))

;; Verifies explicit null backends exclude recording without an exclusion list,
;; and obsolete null exclusions are removed without affecting other settings.
(deftest null-record-backend-migration-test
  (doseq [platform [nil :common :osx :linux :win32 :ios :android :web]
          included-key [:libs :engineLibs]
          null-library ["record_null" "record_null.lib" "librecord_null" "librecord_null.lib"]]
    (let [path (if platform [:platforms platform :context] [:context])

          context
          {included-key [null-library "custom"]
           :defines ["CUSTOM"]}

          manifest (assoc-in {} path context)
          migrated (#'app-manifest/migrate-record-exclusions manifest)
          linux-platform (or (nil? platform) (#{:common :linux} platform))
          desktop-platform (or linux-platform (#{:osx :win32} platform))]
      (is (= {included-key ["custom"]
              :defines ["CUSTOM"]

              :excludeLibs
              (cond-> ["record" "record_script"]
                desktop-platform
                (conj "record_service")

                linux-platform
                (conj "openh264"))

              :excludeSymbols
              (cond-> ["ScriptRecord"]
                desktop-platform
                (conj "EngineRecord"))}
             (get-in migrated path)))
      (is (= migrated (#'app-manifest/migrate-record-exclusions migrated)))))

  (doseq [context
          [{:excludeLibs ["record"]
            :libs ["record_null"]}

           {:excludeLibs ["record"]
            :excludeSymbols ["ScriptRecord"]
            :libs ["record_null"]}

           {:excludeLibs nil
            :excludeSymbols nil
            :libs ["record_null"]}]]
    (is (= {:excludeLibs ["record" "record_script" "record_service" "openh264"]
            :excludeSymbols ["ScriptRecord" "EngineRecord"]
            :libs []}
           (#'app-manifest/migrate-record-context context :linux))))

  (doseq [context
          [{:excludeLibs ["record" "record_null"]}

           {:excludeLibs ["record" "record_null" "record_script" "record_service" "openh264"]
            :excludeSymbols ["ScriptRecord" "EngineRecord"]}]]
    (is (= {:excludeLibs ["record" "record_script" "record_service" "openh264"]
            :excludeSymbols ["ScriptRecord" "EngineRecord"]}
           (#'app-manifest/migrate-record-context context :linux))))

  (let [context
        {:excludeLibs ["custom" "record_null" "record_null.lib" "librecord_null" "librecord_null.lib"]
         :defines ["CUSTOM"]}]
    (is (= {:excludeLibs ["custom"]
            :defines ["CUSTOM"]}
           (#'app-manifest/migrate-record-context context :linux)))))

;; Verifies Windows manifests and editor controls use the actual record_script
;; archive name for current and legacy library spellings.
(deftest record-script-windows-library-names-test
  (doseq [platform [:win32 :x86-win32 :x86_64-win32]
          key [:excludeLibs :libs :engineLibs]]
    (let [path [:platforms platform :context key]
          manifest (assoc-in {} path ["record_script" "record_script.lib" "librecord_script" "librecord_script.lib"])
          migrated (#'app-manifest/migrate-windows-library-names manifest)]
      (is (= ["record_script" "record_script" "record_script" "record_script"]
             (get-in migrated path)))
      (is (= migrated (#'app-manifest/migrate-windows-library-names migrated)))))

  (is (= "record_script" (app-manifest/platformify-excluded-lib :x86_64-win32 "record_script")))
  (is (= "record_script.lib" (app-manifest/platformify-lib-filename :x86_64-win32 "record_script"))))

;; Verifies the recording toggle writes all current exclusions and can remove
;; them again, without generating obsolete VPX or null backend entries.
(deftest record-setting-test
  (let [enabled
        (app-manifest/set-setting-value {} app-manifest/record-setting true)

        disabled
        (app-manifest/set-setting-value enabled app-manifest/record-setting false)]
    (is (true? (app-manifest/get-setting-value enabled app-manifest/record-setting)))
    (is (false? (app-manifest/get-setting-value disabled app-manifest/record-setting)))

    (doseq [platform app-manifest/all-platforms]
      (let [context (get-in enabled [:platforms platform :context])
            desktop-platform (app-manifest/desktop platform)]
        (is (= (cond-> ["record" "record_script"]
                 desktop-platform
                 (conj "record_service")

                 (app-manifest/linux platform)
                 (conj "openh264"))
               (:excludeLibs context)))
        (is (= (cond-> ["ScriptRecord"]
                 desktop-platform
                 (conj "EngineRecord"))
               (:excludeSymbols context)))
        (is (nil? (:libs context)))
        (is (= {:excludeLibs []
                :excludeSymbols []}
               (get-in disabled [:platforms platform :context])))))))

;; Verifies loading and saving an old recording exclusion preserves the checked
;; setting, and reloading the saved migration does not dirty the manifest again.
(deftest record-exclusion-load-migration-test
  (let [migrated-content
        (test-util/with-loaded-project
          (let [node
                (test-util/resource-node project "/app_manifest/exclude_many.appmanifest")

                manifest (g/node-value node :manifest)
                save-data (g/node-value node :save-data)]
            (is (true? (g/node-value node :exclude-record)))
            (is (true? (:dirty save-data)))

            (doseq [platform app-manifest/all-platforms]
              (is (coll/not-any? #{"vpx"}
                                 (get-in manifest [:platforms platform :context :excludeLibs]))))

            (let [content (resource-node/save-data-content save-data)]
              (is (= manifest (yaml/load content keyword)))
              content)))]
    (test-util/with-temp-project-content
      {"/current.appmanifest" (data/string->lines migrated-content)}
      (let [node (test-util/resource-node project "/current.appmanifest")
            save-data (g/node-value node :save-data)]
        (is (true? (g/node-value node :exclude-record)))
        (is (false? (:dirty save-data)))
        (is (= migrated-content (resource-node/save-data-content save-data)))

        (g/set-property! node :exclude-record false)
        (is (false? (g/node-value node :exclude-record)))

        (let [manifest (g/node-value node :manifest)]
          (doseq [platform app-manifest/desktop]
            (is (coll/not-any? #{"EngineRecord"}
                               (get-in manifest [:platforms platform :context :excludeSymbols])))))))))

;; Older Ogg exclusions can be cleared and saved with the current decoder.
(deftest vorbis-exclusion-load-migration-test
  (test-util/with-temp-project-content
    {"/legacy.appmanifest"
     (coll/into-> app-manifest/all-platforms
       ["platforms:"]
       (map (fn [platform]
              (str "  " (name platform) ": {context: {excludeLibs: [decoder_ogg], "
                   "excludeSymbols: [AudioDecoderStbVorbis, AudioDecoderTremolo, ResourceTypeOgg]}}"))))}
    (let [node (test-util/resource-node project "/legacy.appmanifest")]
      (is (true? (g/node-value node :exclude-sound-decoder-ogg)))
      (g/set-property! node :exclude-sound-decoder-ogg false)
      (is (false? (g/node-value node :exclude-sound-decoder-ogg)))
      (g/set-property! node :exclude-sound-decoder-ogg true)
      (let [manifest
            (yaml/load (resource-node/save-data-content (g/node-value node :save-data)) keyword)]
        (doseq [platform app-manifest/all-platforms]
          (is (= ["decoder_ogg" "decoder_ogg_nosimd"]
                 (get-in manifest [:platforms platform :context :excludeLibs])))
          (is (= ["AudioDecoderVorbis" "ResourceTypeOgg"]
                 (get-in manifest [:platforms platform :context :excludeSymbols]))))))))

;; Re-enabling Ogg must clear migrated exclusions after saving and reloading.
(deftest vorbis-replacement-exclusion-checkbox-test
  (let [content
        (test-util/with-temp-project-content
          {"/legacy.appmanifest"
           (coll/into-> app-manifest/all-platforms
             ["platforms:"]
             (map (fn [platform]
                    (str "  " (name platform) ": {context: {"
                         "excludeLibs_replace: [custom], excludeLibs: [decoder_ogg], "
                         "excludeSymbols_replace: [Custom, AudioDecoderStbVorbis, AudioDecoderTremolo, ResourceTypeOgg]}}"))))}
          (let [node (test-util/resource-node project "/legacy.appmanifest")]
            (is (true? (g/node-value node :exclude-sound-decoder-ogg)))
            (g/set-property! node :exclude-sound-decoder-ogg false)
            (resource-node/save-data-content (g/node-value node :save-data))))]
    (test-util/with-temp-project-content
      {"/current.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/current.appmanifest")
            manifest (g/node-value node :manifest)]
        (is (false? (g/node-value node :exclude-sound-decoder-ogg)))
        (doseq [platform app-manifest/all-platforms]
          (is (= {:excludeLibs_replace ["custom"] :excludeLibs [] :excludeSymbols_replace ["Custom"]}
                 (get-in manifest [:platforms platform :context]))
              (name platform)))
        (g/set-property! node :exclude-sound-decoder-ogg true)
        (is (true? (g/node-value node :exclude-sound-decoder-ogg)))
        (let [saved
              (resource-node/save-data-content (g/node-value node :save-data))

              context
              (get-in (yaml/load saved keyword true) [:platforms :arm64-osx :context])]
          (is (= [[:excludeLibs_replace ["custom"]]
                  [:excludeLibs ["decoder_ogg" "decoder_ogg_nosimd"]]
                  [:excludeSymbols_replace ["Custom" "AudioDecoderVorbis" "ResourceTypeOgg"]]]
                 (vec context))))))))

;; Toggling Sound across a save must preserve each platform's Ogg selection.
(deftest sound-exclusion-preserves-vorbis-test
  (let [content
        (test-util/with-temp-project-content
          {"/legacy.appmanifest"
           ["platforms:"
            "  osx: {context: {excludeLibs: [decoder_ogg]}}"
            "  x86_64-osx: {context: {excludeSymbols: [AudioDecoderStbVorbis, AudioDecoderTremolo]}}"
            "  arm64-osx:"
            "    context:"
            "      excludeLibs_replace: [decoder_ogg]"
            "      excludeSymbols_replace: [KeepFirst, AudioDecoderStbVorbis, AudioDecoderTremolo, ResourceTypeOgg, KeepLast]"
            "  arm64-linux: {context: {excludeLibs_replace: ['decoder_ogg.*'], excludeSymbols_replace: [AudioDecoderStbVorbis]}}"
            "  x86_64-linux: {context: {excludeLibs_replace: [decoder_ogg_nosimd], excludeSymbols_replace: [AudioDecoderStbVorbis]}}"
            "  wasm-web:"
            "    context:"
            "      engineLibs: [decoder_ogg]"
            "      excludeLibs: [decoder_ogg_nosimd]"]}
          (let [node (test-util/resource-node project "/legacy.appmanifest")]
            (is (false? (g/node-value node :exclude-sound)))
            (g/set-property! node :exclude-sound true)
            (is (true? (g/node-value node :exclude-sound)))
            (let [filters
                  (get-in (g/node-value node :manifest)
                          [:platforms :wasm-web :context :excludeSymbols])]
              (doseq [symbol ["DefaultSoundDevice" "AudioDecoderWav" "AudioDecoderVorbis"]]
                (is (coll/any? #(re-matches (re-pattern %) symbol) filters) symbol)))
            (resource-node/save-data-content (g/node-value node :save-data))))]
    (test-util/with-temp-project-content
      {"/current.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/current.appmanifest")]
        (is (true? (g/node-value node :exclude-sound)))
        (g/set-property! node :exclude-sound false)
        (is (false? (g/node-value node :exclude-sound)))
        (let [saved
              (yaml/load (resource-node/save-data-content (g/node-value node :save-data)) keyword)

              macos-context (get-in saved [:platforms :arm64-osx :context])
              web-context (get-in saved [:platforms :wasm-web :context])]
          (is (= ["decoder_ogg" "decoder_ogg_nosimd"] (:excludeLibs_replace macos-context)))
          (is (= ["KeepFirst" "AudioDecoderVorbis" "ResourceTypeOgg" "KeepLast"]
                 (:excludeSymbols_replace macos-context)))
          (is (= ["AudioDecoderVorbis"]
                 (get-in saved [:platforms :x86_64-osx :context :excludeSymbols])))
          (doseq [platform [:arm64-linux :x86_64-linux]]
            (is (= ["AudioDecoderVorbis"]
                   (get-in saved [:platforms platform :context :excludeSymbols_replace]))
                (name platform)))
          (is (= [] (:excludeSymbols web-context)))
          (is (= ["decoder_ogg"] (:engineLibs web-context)))
          (is (= ["decoder_ogg_nosimd"] (:excludeLibs web-context))))))))

;; Restoring Sound in an old preset must respect each platform's decoder.
(deftest restore-legacy-sound-exclusion-test
  (let [legacy-symbols
        "DefaultSoundDevice, AudioDecoderWav, AudioDecoderStbVorbis, AudioDecoderTremolo"

        platforms
        [["arm64-osx" "sound, 'decoder_ogg.*'" "sound_null" legacy-symbols]
         ["x86_64-osx" "sound, decoder_ogg_nosimd" "sound_null" legacy-symbols]
         ["wasm-web" "sound, decoder_ogg_nosimd" "sound_null, decoder_ogg" legacy-symbols]
         ["arm64-ios" "sound" "sound_null" "DefaultSoundDevice, AudioDecoderWav"]
         ["x86_64-linux" "sound" "sound_null" "DefaultSoundDevice, AudioDecoderWav, AudioDecoderVorbis"]
         ["arm64-linux" "sound" "sound_null" "'DefaultSoundDevice|AudioDecoderVorbis', AudioDecoderWav"]]]
    (test-util/with-temp-project-content
      {"/mixed.appmanifest"
       (coll/into-> platforms
         ["platforms:" "  ios: {context: {excludeSymbols: [AudioDecoderVorbis]}}"]
         (map (fn [[platform excluded-libs libs symbols]]
                (str "  " platform ": {context: {libs: [" libs "], excludeSymbols: [Shadowed], "
                     "excludeLibs_replace: [" excluded-libs "], "
                     "excludeSymbols_replace: [" symbols "]}}"))))}
      (let [node (test-util/resource-node project "/mixed.appmanifest")]
        (g/set-property! node :exclude-sound false)
        (let [platforms (:platforms (g/node-value node :manifest))]
          (doseq [platform [:arm64-osx :x86_64-osx]]
            (is (= ["AudioDecoderVorbis"]
                   (get-in platforms [platform :context :excludeSymbols_replace]))
                (name platform)))
          (is (= ["Shadowed"] (get-in platforms [:x86_64-linux :context :excludeSymbols])))
          (is (= ["AudioDecoderVorbis"] (get-in platforms [:ios :context :excludeSymbols])))
          (doseq [platform [:wasm-web :x86_64-linux :arm64-linux :arm64-ios]]
            (is (= [] (get-in platforms [platform :context :excludeSymbols_replace]))
                (name platform))))))))

;; Enabling Ogg while Sound is excluded takes effect when Sound is restored.
(deftest enable-vorbis-while-sound-excluded-test
  (let [content
        (test-util/with-temp-project-content
          {"/legacy.appmanifest"
           (coll/into-> app-manifest/all-platforms
             ["platforms:"]
             (map (fn [platform]
                    (str "  " (name platform) ": {context: {libs: [sound_null], "
                         "excludeLibs_replace: [sound, decoder_ogg], "
                         "excludeSymbols_replace: [DefaultSoundDevice, AudioDecoderWav, "
                         "AudioDecoderStbVorbis, AudioDecoderTremolo, ResourceTypeOgg]}}"))))}
          (let [node (test-util/resource-node project "/legacy.appmanifest")]
            (is (true? (g/node-value node :exclude-sound-decoder-ogg)))
            (g/set-property! node :exclude-sound-decoder-ogg false)
            (resource-node/save-data-content (g/node-value node :save-data))))]
    (test-util/with-temp-project-content
      {"/saved.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/saved.appmanifest")
            path [:platforms :arm64-osx :context :excludeSymbols_replace]
            filters (get-in (g/node-value node :manifest) path)]
        (is (true? (g/node-value node :exclude-sound)))
        (is (false? (g/node-value node :exclude-sound-decoder-ogg)))
        (is (coll/any? #(re-matches (re-pattern %) "AudioDecoderVorbis") filters))
        (g/set-property! node :exclude-sound false)
        (is (false? (g/node-value node :exclude-sound)))
        (is (false? (g/node-value node :exclude-sound-decoder-ogg)))
        (is (= [] (get-in (g/node-value node :manifest) path)))))))

;; Saving and reloading must preserve the effect of inherited Vorbis exclusions.
(deftest inherited-vorbis-exclusions-load-migration-test
  (let [content
        (test-util/with-temp-project-content
          {"/legacy.appmanifest"
           ["platforms:"
            "  common: {context: {excludeSymbols: [AudioDecoderStbVorbis]}}"
            "  web: {context: {libs: [decoder_ogg]}}"
            "  wasm_pthread-web: {context: {excludeLibs: [decoder_ogg_nosimd]}}"
            "  osx:"
            "    context:"
            "      excludeSymbols: ['AudioDecoder.*Vorbis']"
            "      symbols_replace: [AudioDecoderTremolo]"
            "      excludeLibs: ['.*_nosimd']"
            "  arm64-nx64: {context: {excludeSymbols_replace: [AudioDecoderStbVorbis, Custom]}}"
            "  x86_64-win32: {context: {engineLibs_replace: [libdecoder_ogg.lib]}}"
            "  android: {context: {excludeSymbols: ['AudioDecoderTrem.*']}}"]}
          (let [node (test-util/resource-node project "/legacy.appmanifest")
                save-data (g/node-value node :save-data)
                content (resource-node/save-data-content save-data)
                manifest (yaml/load content keyword)

                osx-filter
                (get-in manifest [:platforms :osx :context :excludeSymbols 0])

                android-filter
                (get-in manifest [:platforms :android :context :excludeSymbols 0])]
            (is (nil? (re-matches (re-pattern osx-filter) "AudioDecoderVorbis")))
            (is (= "AudioDecoderCustomVorbis" (re-matches (re-pattern osx-filter) "AudioDecoderCustomVorbis")))
            (is (= "AudioDecoderTremCustom" (re-matches (re-pattern android-filter) "AudioDecoderTremCustom")))
            (is (true? (:dirty save-data)))
            (let [expected
                  {:common {:context {:excludeSymbols []}}
                   :web {:context {:excludeSymbols ["AudioDecoderVorbis"] :libs ["decoder_ogg_nosimd" "decoder_ogg"]}}
                   :wasm_pthread-web {:context {:excludeLibs ["decoder_ogg_nosimd"]}}
                   :win32 {:context {:excludeSymbols ["AudioDecoderVorbis"]}}
                   :x86_64-win32 {:context {:engineLibs_replace ["decoder_ogg_nosimd" "decoder_ogg"]}}
                   :nx64 {:context {:excludeSymbols ["AudioDecoderVorbis"]}}
                   :arm64-nx64 {:context {:excludeSymbols_replace ["AudioDecoderVorbis" "Custom"]}}
                   :linux {:context {:excludeSymbols ["AudioDecoderVorbis"]}}
                   :osx {:context {:excludeSymbols [osx-filter]
                                   :symbols_replace ["AudioDecoderVorbis"]
                                   :excludeLibs [".*_nosimd"]
                                   :engineLibs ["decoder_ogg"]}}
                   :android {:context {:excludeSymbols [android-filter "AudioDecoderVorbis"]}}}

                  platforms (:platforms manifest)]
              (is (= expected (select-keys platforms (coll/key-set expected))))
              (doseq [[platform entry] platforms
                      :when (not (contains? expected platform))]
                (is (= {:context {:excludeSymbols ["AudioDecoderVorbis"]}} entry) (name platform)))
              (is (nil? (:ios platforms))))
            content))]
    (test-util/with-temp-project-content
      {"/current.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/current.appmanifest")
            save-data (g/node-value node :save-data)]
        (is (false? (:dirty save-data)))
        (is (= content (resource-node/save-data-content save-data)))))))

;; Extender applies replacement lists in source order, even in large contexts.
(deftest vorbis-replacement-order-load-migration-test
  (test-util/with-temp-project-content
    {"/legacy.appmanifest"
     ["platforms:"
      "  arm64-osx:"
      "    context:"
      "      symbols_replace: [KeepFirst]"
      "      symbols: [AudioDecoderStbVorbis, KeepLast]"
      "      excludeSymbols: [AudioDecoderTremolo]"
      "      excludeSymbols_replace: [AudioDecoderStbVorbis, KeepExcluded]"
      "      libs_replace: [opus]"
      "      libs: [decoder_opus]"
      "      defines: []"
      "      flags: [-O1]"
      "      flags_replace: [-O2]"
      "      linkFlags: []"
      "      includes: []"
      "      frameworks: []"]}
    (let [node (test-util/resource-node project "/legacy.appmanifest")

          content
          (resource-node/save-data-content (g/node-value node :save-data))

          context
          (get-in (yaml/load content keyword true) [:platforms :arm64-osx :context])]
      (is (= ["KeepFirst" "AudioDecoderVorbis" "KeepLast"] (:symbols_replace context)))
      (is (= ["KeepExcluded"] (:excludeSymbols_replace context)))
      (is (= [[:libs_replace ["opus"]] [:libs ["decoder_opus"]]]
             (filterv (comp #{:libs :libs_replace} key) context)))
      (is (= [[:flags ["-O1"]] [:flags_replace ["-O2"]]]
             (filterv (comp #{:flags :flags_replace} key) context)))
      (is (= [] (:symbols context) (:excludeSymbols context))))))

(deftest toggle-test
  (testing "contains toggles"
    (let [toggle (app-manifest/contains-toggle :common :libs "foo")]
      (testing "get"
        (is (true? (app-manifest/get-toggle-value {:platforms {:common {:context {:libs ["foo"]}}}} toggle)))
        (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:libs []}}}} toggle)))
        (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:libs "not-a-list"}}}} toggle)))
        (is (false? (app-manifest/get-toggle-value {:platforms {:common "not-a-map"}} toggle)))
        (is (false? (app-manifest/get-toggle-value ["not a map"] toggle))))
      (testing "set"
        (is (= {:platforms {:common {:context {:libs []}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:common {:context {:libs ["foo"]}}}} toggle false)))
        (is (= {:platforms {:common {:context {:libs ["don't touch this" "foo"]}}}}
               (-> {:platforms {:common {:context {:libs ["foo" "don't touch this"]}}}}
                   (app-manifest/set-toggle-value toggle false)
                   (app-manifest/set-toggle-value toggle true))))
        (is (= {:platforms {:common {:context {:libs ["foo"]}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:common {:context {:libs "not-a-coll"}}}} toggle true)))
        (is (= {:platforms {:common {:context {:libs []}}}}
               (app-manifest/set-toggle-value {:platforms {:common :invalid}} toggle false)))))
    (testing "a replacement discards earlier entries and retains later appends"
      (let [toggle (app-manifest/contains-toggle :common :libs "foo")
            context-path [:platforms :common :context]

            append-first
            (assoc-in {} context-path (array-map :libs ["foo"] :libs_replace ["keep"]))

            replace-first
            (assoc-in {} context-path (array-map :libs_replace ["keep"] :libs ["foo"]))]
        (is (false? (app-manifest/get-toggle-value append-first toggle)))
        (is (true? (app-manifest/get-toggle-value replace-first toggle)))
        (is (= ["keep" "foo"]
               (get-in (app-manifest/set-toggle-value append-first toggle true)
                       (conj context-path :libs_replace))))
        (is (= replace-first (app-manifest/set-toggle-value replace-first toggle true)))
        (is (= {:libs_replace ["keep"] :libs []}
               (-> replace-first
                   (update-in (conj context-path :libs_replace) conj "foo")
                   (app-manifest/set-toggle-value toggle false)
                   (get-in context-path))))))
    (testing "windows library toggles read legacy and current names"
      (let [lib-toggle (first (app-manifest/libs-toggles [:x86_64-win32] ["record_script"]))
            exclude-lib-toggle (first (app-manifest/exclude-libs-toggles [:x86_64-win32] ["record"]))]
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:libs ["record_script"]}}}}
                     lib-toggle)))
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:libs ["record_script.lib"]}}}}
                     lib-toggle)))
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:libs ["librecord_script.lib"]}}}}
                     lib-toggle)))
        (is (= {:platforms {:x86_64-win32 {:context {:libs ["record_script"]}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:x86_64-win32 {:context {:libs []}}}}
                 lib-toggle
                 true)))
        (is (= {:platforms {:x86_64-win32 {:context {:libs []}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:x86_64-win32 {:context {:libs ["record_script" "record_script.lib" "librecord_script.lib"]}}}}
                 lib-toggle
                 false)))
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:excludeLibs ["record"]}}}}
                     exclude-lib-toggle)))
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:excludeLibs ["librecord"]}}}}
                     exclude-lib-toggle)))
        (is (= {:platforms {:x86_64-win32 {:context {:excludeLibs []}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:x86_64-win32 {:context {:excludeLibs ["record" "librecord"]}}}}
                 exclude-lib-toggle
                 false))))
      (let [external-lib-toggle (first (app-manifest/libs-toggles [:x86_64-win32] ["box2d"]))]
        (is (true? (app-manifest/get-toggle-value
                     {:platforms {:x86_64-win32 {:context {:libs ["libbox2d.lib"]}}}}
                     external-lib-toggle)))
        (is (= {:platforms {:x86_64-win32 {:context {:libs ["libbox2d"]}}}}
               (app-manifest/set-toggle-value
                 {:platforms {:x86_64-win32 {:context {:libs []}}}}
                 external-lib-toggle
                 true))))))
  (testing "boolean toggle"
    (testing "get"
      (testing "positive toggle (expects value to be true for toggle to be on)"
        (let [toggle (app-manifest/boolean-toggle :common :enabled true)]
          (is (true? (app-manifest/get-toggle-value {:platforms {:common {:context {:enabled true}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:enabled false}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:enabled "not-a-boolean"}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms {:common "not-a-map"}} toggle)))))
      (testing "negative toggle (expects value to be false for toggle to be on)"
        (let [toggle (app-manifest/boolean-toggle :common :disabled false)]
          (is (true? (app-manifest/get-toggle-value {:platforms {:common {:context {:disabled false}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:disabled true}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms {:common {:context {:disabled "not-a-boolean"}}}} toggle)))
          (is (false? (app-manifest/get-toggle-value {:platforms "not-a-map"} toggle))))))
    (testing "set"
      (testing "positive toggle"
        (let [toggle (app-manifest/boolean-toggle :common :enabled true)]
          (is (= {:platforms {:common {:context {:enabled true}}}}
                 (app-manifest/set-toggle-value {:platforms {:common {:context {:enabled false}}}} toggle true)))
          (is (= {:platforms {:common {:context {:enabled false}}}}
                 (app-manifest/set-toggle-value {:platforms {:common {:context {:enabled true}}}} toggle false)))
          (is (= {:platforms {:common {:context {:enabled true}}}}
                 (app-manifest/set-toggle-value {:platforms {:common "not-a-map"}} toggle true)))))
      (testing "negative toggle"
        (let [toggle (app-manifest/boolean-toggle :common :disabled false)]
          (is (= {:platforms {:common {:context {:disabled false}}}}
                 (app-manifest/set-toggle-value {:platforms {:common {:context {:disabled true}}}} toggle true)))
          (is (= {:platforms {:common {:context {:disabled true}}}}
                 (app-manifest/set-toggle-value {:platforms {:common {:context {:disabled false}}}} toggle false)))
          (is (= {:platforms {:common {:context {:disabled false}}}}
                 (app-manifest/set-toggle-value {:platforms {:common "not-a-map"}} toggle true))))))))

(deftest setting-test
  (testing "checkbox setting is boolean or nil (indeterminate) setting"
    (let [setting (app-manifest/make-check-box-setting
                    [(app-manifest/contains-toggle :desktop :libs "record")
                     (app-manifest/contains-toggle :mobile :libs "record")])]
      (testing "get"
        (is (true? (app-manifest/get-setting-value
                     {:platforms {:desktop {:context {:libs ["record"]}}
                                  :mobile {:context {:libs ["record"]}}}}
                     setting)))
        (is (false? (app-manifest/get-setting-value
                      {:platforms {:desktop {:context {:libs []}}
                                   :mobile {:context {:libs []}}}}
                      setting)))
        (is (nil? (app-manifest/get-setting-value
                    {:platforms {:desktop {:context {:libs ["record"]}}
                                 :mobile {:context {:libs []}}}}
                    setting))))
      (testing "set"
        (is (= {:platforms {:desktop {:context {:libs ["record"]}}
                            :mobile {:context {:libs ["record"]}}}}
               (app-manifest/set-setting-value :invalid setting true)))
        (is (= {:platforms {:desktop {:context {:libs ["record"]}}
                            :mobile {:context {:libs ["record"]}}}}
               (app-manifest/set-setting-value
                 {:platforms {:desktop {:context {:libs ["record"]}}
                              :mobile {:context {:libs []}}}}
                 setting
                 true)))
        (is (= {:platforms {:desktop {:context {:libs []}}
                            :mobile {:context {:libs []}}}}
               (app-manifest/set-setting-value :invalid setting false))))
      (testing "update"
        (is (= {:platforms {:desktop {:context {:libs ["record"]}}
                            :mobile {:context {:libs ["record"]}}}}
               (app-manifest/update-setting-value :invalid setting not)))
        (is (= {:platforms {:desktop {:context {:libs []}}
                            :mobile {:context {:libs []}}}}
               (app-manifest/update-setting-value
                 {:platforms {:desktop {:context {:libs ["record"]}}
                              :mobile {:context {:libs ["record"]}}}}
                 setting
                 not)))
        (testing "nil is treated as false"
          (is (= {:platforms {:desktop {:context {:libs []}}
                              :mobile {:context {:libs []}}}}
                 (app-manifest/update-setting-value
                   {:platforms {:desktop {:context {:libs ["record"]}}
                                :mobile {:context {:libs []}}}}
                   setting
                   identity)))))))
  (testing "rich text can be replaced with its null implementation"
    (is (false? (app-manifest/get-setting-value {} app-manifest/rich-text-setting)))
    (let [excluded-manifest (app-manifest/set-setting-value {} app-manifest/rich-text-setting true)
          included-manifest (app-manifest/set-setting-value excluded-manifest app-manifest/rich-text-setting false)]
      (is (true? (app-manifest/get-setting-value excluded-manifest app-manifest/rich-text-setting)))
      (is (contains? (set (get-in excluded-manifest [:platforms :arm64-osx :context :excludeLibs]))
                     "font_richtext"))
      (is (contains? (set (get-in excluded-manifest [:platforms :arm64-osx :context :libs]))
                     "font_richtext_null"))
      (is (false? (app-manifest/get-setting-value included-manifest app-manifest/rich-text-setting)))
      (is (not (contains? (set (get-in included-manifest [:platforms :arm64-osx :context :excludeLibs]))
                          "font_richtext")))
      (is (not (contains? (set (get-in included-manifest [:platforms :arm64-osx :context :libs]))
                          "font_richtext_null")))))
  (testing "choice setting is a enum of options or nil (indeterminate) setting"
    (let [setting (app-manifest/make-choice-setting
                    :all [(app-manifest/boolean-toggle :desktop :enabled true)
                          (app-manifest/boolean-toggle :mobile :enabled true)
                          (app-manifest/boolean-toggle :web :enabled true)]
                    :desktop [(app-manifest/boolean-toggle :desktop :enabled true)]
                    :mobile [(app-manifest/boolean-toggle :mobile :enabled true)]
                    :none)]
      (testing "get"
        (is (= :all (app-manifest/get-setting-value
                      {:platforms {:desktop {:context {:enabled true}}
                                   :web {:context {:enabled true}}
                                   :mobile {:context {:enabled true}}}}
                      setting)))
        (is (= :desktop (app-manifest/get-setting-value
                          {:platforms {:desktop {:context {:enabled true}}
                                       :mobile {:context {:enabled false}}}}
                          setting)))
        (is (= :mobile (app-manifest/get-setting-value
                         {:platforms {:desktop "nope"
                                      :mobile {:context {:enabled true}}}}
                         setting)))
        (is (= :none (app-manifest/get-setting-value
                       {:platforms {:desktop {:context {:enabled false}}
                                    :mobile {:context {:enabled false}}}}
                       setting)))
        (is (nil? (app-manifest/get-setting-value
                    {:platforms {:web {:context {:enabled true}}}}
                    setting))))
      (testing "set"
        (is (= {:platforms {:desktop {:context {:enabled true}}
                            :mobile {:context {:enabled true}}
                            :web {:context {:enabled true}}}}
               (app-manifest/set-setting-value {} setting :all)))
        (is (= :desktop (-> {}
                            (app-manifest/set-setting-value setting :all)
                            (app-manifest/set-setting-value setting :desktop)
                            (app-manifest/get-setting-value setting))))
        (is (= :none (-> {}
                         (app-manifest/set-setting-value setting :all)
                         (app-manifest/set-setting-value setting :none)
                         (app-manifest/get-setting-value setting)))))
      (testing "update"
        (let [update-fn {:none :all
                         :all :none
                         :desktop :mobile
                         :mobile :desktop}]
          (doseq [v [:none :all :desktop :mobile]]
            (is (= (update-fn v)
                   (-> {}
                       (app-manifest/set-setting-value setting v)
                       (app-manifest/update-setting-value setting update-fn)
                       (app-manifest/get-setting-value setting))))))))))

;; Switching 3D backends preserves the 2D choice and its Lua API.
(deftest physics-setting-test
  (let [box3d-manifest
        (app-manifest/set-physics-selection {} {:2d :v3 :3d :box3d})]
    (doseq [physics-2d [:none :legacy :v3]
            physics-3d [:none :bullet :box3d]]
      (let [selection {:2d physics-2d :3d physics-3d}

            manifest
            (app-manifest/set-physics-selection box3d-manifest selection)]
        (is (= selection (app-manifest/get-physics-selection manifest)))
        (doseq [platform app-manifest/all-platforms]
          (let [context (get-in manifest [:platforms platform :context])
                windows (contains? app-manifest/windows platform)

                box3d-library
                (cond
                  windows "libbox3d"
                  (app-manifest/web platform) "box3d_nosimd"
                  :else "box3d")

                physics-2d-libraries
                (case physics-2d
                  :none ["physics_null"]
                  :legacy ["physics_2d_defold"]
                  :v3 ["physics_2d"
                       (cond
                         windows "libbox2d"
                         (app-manifest/web platform) "box2d_nosimd"
                         :else "box2d")
                       "script_box2d"])]
            (is (= (not= :bullet physics-3d) (contains? (set (:excludeLibs context)) "script_bullet3d")))
            (is (= (not= :bullet physics-3d) (contains? (set (:excludeSymbols context)) "ScriptBullet3DExt")))
            (is (= (= :box3d physics-3d) (contains? (set (:symbols context)) "ScriptBox3DExt")))
            (if (= :box3d physics-3d)
              (is (= (into ["physics_3d_box3d" "script_box3d" box3d-library] physics-2d-libraries)
                     (:libs context)))
              (is (coll/not-any? #{"physics_3d_box3d" "script_box3d" "box3d" "libbox3d" "box3d_nosimd"}
                                 (:libs context))))))))
    (testing "Changing one physics backend preserves the other backend's web runtime"
      (doseq [platform app-manifest/web]
        (let [context-path [:platforms platform :context]
              libs-path (conj context-path :libs)
              selection {:2d :v3 :3d :box3d}

              manifest
              (-> box3d-manifest
                  (update-in libs-path #(replace {"box3d_nosimd" "box3d" "box2d_nosimd" "box2d"} %))
                  (assoc-in (conj context-path :linkFlags) ["-msimd128"]))

              without-2d
              (app-manifest/set-physics-selection manifest (assoc selection :2d :none))

              with-bullet
              (app-manifest/set-physics-selection manifest (assoc selection :3d :bullet))]
          (is (= selection (app-manifest/get-physics-selection manifest)))
          (is (= {:2d :none :3d :box3d} (app-manifest/get-physics-selection without-2d)))
          (is (= ["physics_3d_box3d" "script_box3d" "box3d" "physics_null"] (get-in without-2d libs-path)))
          (is (= ["-msimd128"] (get-in without-2d (conj context-path :linkFlags))))
          (is (= {:2d :v3 :3d :bullet} (app-manifest/get-physics-selection with-bullet)))
          (is (= #{"physics_3d" "physics_2d" "box2d" "script_box2d"} (set (get-in with-bullet libs-path)))))))))

;; Disabling Bullet preserves user-supplied web libraries in stock manifests.
(deftest stock-physics-web-libraries-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/default.appmanifest")

          manifest
          {:platforms {:wasm-web {:context {:libs ["custom" "physics_2d" "box2d_nosimd" "script_box2d"]}}}}]
      (g/set-property! node :manifest manifest)
      (g/set-property! node :physics-3d :none)
      (g/set-property! node :physics-2d :v3)
      (g/set-property! node :physics-2d :legacy)
      (let [saved
            (yaml/load (slurp (data/lines-reader (g/node-value node :modified-lines))) keyword)

            context (get-in saved [:platforms :wasm-web :context])]
        (is (= ["custom" "box2d_nosimd" "physics_2d_defold"] (:libs context)))
        (is (not (contains? context :symbols)))))))

;; Selecting Box3D preserves Box2D V3 in older 2D-only manifests.
(deftest legacy-physics-manifest-box3d-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/physics_2d_box2dv3.appmanifest")

          original (yaml/load (slurp (g/node-value node :resource)) keyword)]
      (g/set-property! node :manifest original)
      (is (= :v3 (g/node-value node :physics-2d)))
      (g/set-property! node :physics-3d :box3d)
      (is (= :box3d (g/node-value node :physics-3d)))
      (is (= :v3 (g/node-value node :physics-2d))))))

;; The two physics controls must save the same web runtimes in either order.
(deftest box3d-web-selection-order-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (doseq [choices [[[:physics-2d :v3] [:physics-3d :box3d]]
                       [[:physics-3d :box3d] [:physics-2d :v3]]]

              [initial simd-platforms]
              [[{} #{}]
               [{:platforms {:web {:context {:linkFlags ["-msimd128"] :excludeLibs ["custom"]}}}}
                app-manifest/web]
               [{:platforms {:wasm-web {:context {:linkFlags ["-msimd128"]}}}} #{:wasm-web}]]]
        (g/set-property! node :manifest initial)
        (doseq [[property selection] choices]
          (g/set-property! node property selection))
        (let [saved
              (yaml/load (slurp (data/lines-reader (g/node-value node :modified-lines))) keyword)]
          (is (= (get-in initial [:platforms :web]) (get-in saved [:platforms :web])))
          (doseq [platform app-manifest/web
                  :let [suffix
                        (if (contains? simd-platforms platform) "" "_nosimd")]]
            (is (= ["physics_3d_box3d" "script_box3d" (str "box3d" suffix)
                    "physics_2d" (str "box2d" suffix) "script_box2d"]
                   (get-in saved [:platforms platform :context :libs])))))))))

;; Switching 3D backends preserves scalar Box2D V3 on both web targets.
(deftest scalar-physics-web-roundtrip-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (g/set-property! node :physics-3d :box3d)
      (g/set-property! node :physics-2d :v3)
      (doseq [backend [:bullet :box3d :none :box3d]]
        (g/set-property! node :physics-3d backend)
        (is (= backend (g/node-value node :physics-3d)))
        (is (= :v3 (g/node-value node :physics-2d)))
        (let [saved
              (yaml/load (slurp (data/lines-reader (g/node-value node :modified-lines))) keyword)]
          (doseq [platform app-manifest/web]
            (let [context (get-in saved [:platforms platform :context])]
              (is (= ["box2d_nosimd"] (filterv #{"box2d" "box2d_nosimd"} (:libs context))))
              (is (= [] (:linkFlags context))))))))))

;; Existing editor scripts can still read and write a boolean for Physics 3D.
(deftest physics-3d-editor-script-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/default.appmanifest")

          runtime (rt/make)]
      (doseq [[backend enabled new-backend] [[:bullet false :none]
                                             [:none true :bullet]
                                             [:box3d true :box3d]
                                             [:box3d false :none]]]
        (g/set-property! node :physics-3d backend)
        (g/with-auto-evaluation-context evaluation-context
          (let [getter
                (ext-graph/ext-value-getter node "physics_3d" project evaluation-context)

                setter
                (ext-graph/ext-lua-value-setter node "physics_3d" runtime project evaluation-context)]
            (is (= (not= :none backend) (getter)))
            (g/transact (setter (rt/->lua enabled)))))
        (is (= new-backend (g/node-value node :physics-3d)))))))

;; Switching Linux backends updates the libraries and symbols on both targets.
(deftest linux-graphics-setting-test
  (let [setting app-manifest/graphics-setting
        original {:platforms {:arm64-linux {:context {:libs ["custom"]}}}}]
    (is (= :both (app-manifest/get-setting-value original setting)))
    (doseq [from [:both :vulkan :open-gl]
            to [:both :vulkan :open-gl]
            [platform gl-lib gl-symbol] [[:x86_64-linux "graphics" "GraphicsAdapterOpenGL"]
                                         [:arm64-linux "graphics_opengles" "GraphicsAdapterOpenGLES"]]]
      (let [manifest (-> original
                         (app-manifest/set-setting-value setting from)
                         (app-manifest/set-setting-value setting to))
            context (get-in manifest [:platforms platform :context])
            excluded (set (:excludeLibs context))
            excluded-symbols (set (:excludeSymbols context))]
        (is (= to (app-manifest/get-setting-value manifest setting)))
        (is (= (= :vulkan to) (contains? excluded gl-lib)))
        (is (= (= :vulkan to) (contains? excluded-symbols gl-symbol)))
        (is (= (= :open-gl to) (contains? excluded "graphics_vulkan")))
        (is (= (= :open-gl to) (contains? excluded "platform_vulkan")))
        (is (= (= :open-gl to) (contains? (set (:libs context)) "platform")))
        (is (= (= :open-gl to) (contains? excluded-symbols "GraphicsAdapterVulkan")))
        (is (= (= :open-gl to) (contains? (set (:excludeDynamicLibs context)) "vulkan")))
        (is (coll/any? #{"custom"} (get-in manifest [:platforms :arm64-linux :context :libs])))))))

;; Shared and architecture exclusions jointly determine the Linux choice.
(deftest linux-shared-graphics-selection-test
  (doseq [[shared-exclusions architecture-exclusions selection]
          [[["GraphicsAdapterVulkan"] {} :open-gl]
           [["GraphicsAdapterOpenGL" "GraphicsAdapterOpenGLES"] {} :vulkan]
           [["GraphicsAdapterOpenGL"] {:arm64-linux ["GraphicsAdapterOpenGLES"]} :vulkan]
           [["GraphicsAdapterOpenGLES"] {:x86_64-linux ["GraphicsAdapterOpenGL"]} :vulkan]
           [["GraphicsAdapterOpenGL"] {} nil]
           [["GraphicsAdapterVulkan"] {:x86_64-linux ["GraphicsAdapterOpenGL"]} nil]
           [["GraphicsAdapterOpenGL" "GraphicsAdapterOpenGLES" "GraphicsAdapterVulkan"] {} nil]]]
    (let [manifest
          {:platforms (coll/into-> architecture-exclusions
                        {:linux {:context {:excludeSymbols shared-exclusions}}}
                        (map (fn [[platform exclusions]]
                               [platform {:context {:excludeSymbols exclusions}}])))}]
      (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting))
          (pr-str manifest)))))

;; Switching adapters clears shared conflicts and preserves unrelated settings.
(deftest linux-shared-graphics-transition-test
  (let [setting app-manifest/graphics-setting

        unrelated-context
        {:libs ["custom"]
         :symbols ["CustomExtension"]
         :dynamicLibs ["custom-dynamic"]
         :excludeLibs ["custom-excluded"]
         :excludeSymbols ["CustomExcluded"]
         :excludeDynamicLibs ["custom-excluded-dynamic"]
         :defines ["CUSTOM_DEFINE"]}

        shared-context
        (merge-with into unrelated-context
                    {:libs ["platform" "graphics_vulkan" "platform_vulkan" "X11-xcb"]
                     :symbols ["GraphicsAdapterVulkan"]
                     :dynamicLibs ["vulkan"]
                     :excludeLibs ["graphics" "graphics_opengles" "graphics_vulkan" "platform_vulkan" "platform"]
                     :excludeSymbols ["GraphicsAdapterOpenGL" "GraphicsAdapterOpenGLES" "GraphicsAdapterVulkan"]
                     :excludeDynamicLibs ["GL" "GLU" "EGL" "GLESv1_CM" "GLESv2" "vulkan" "X11-xcb"]})

        original
        {:platforms {:linux {:context shared-context}
                     :arm64-linux {:context {:libs ["custom-arm64"]}}
                     :x86_64-win32 {:context unrelated-context}}}]
    (doseq [selection [:both :vulkan :open-gl]]
      (let [manifest (app-manifest/set-setting-value original setting selection)]
        (is (= selection (app-manifest/get-setting-value manifest setting)))
        (is (= unrelated-context (get-in manifest [:platforms :linux :context])))
        (is (= unrelated-context (get-in manifest [:platforms :x86_64-win32 :context])))
        (is (coll/any? #{"custom-arm64"} (get-in manifest [:platforms :arm64-linux :context :libs])))
        (doseq [[platform gl-symbol] [[:x86_64-linux "GraphicsAdapterOpenGL"]
                                      [:arm64-linux "GraphicsAdapterOpenGLES"]]]
          (let [excluded-symbols
                (into (set (get-in manifest [:platforms :linux :context :excludeSymbols]))
                      (get-in manifest [:platforms platform :context :excludeSymbols]))

                enabled-symbols
                (coll/into-> [gl-symbol "GraphicsAdapterVulkan"] #{} (remove excluded-symbols))]
            (is (= (case selection
                     :both #{gl-symbol "GraphicsAdapterVulkan"}
                     :vulkan #{"GraphicsAdapterVulkan"}
                     :open-gl #{gl-symbol})
                   enabled-symbols))))))))

;; Editor properties and saved manifests must not disable both Linux adapters.
(deftest linux-shared-graphics-property-test
  (test-util/with-temp-project-content
    {"/shared.appmanifest" (data/string->lines "platforms:\n  linux:\n    context:\n      excludeSymbols: [GraphicsAdapterVulkan]\n")}
    (let [node (test-util/resource-node project "/shared.appmanifest")]
      (is (= :open-gl (g/node-value node :graphics)))
      (doseq [selection [:vulkan :both :open-gl]]
        (g/set-property! node :graphics selection)
        (is (= selection (g/node-value node :graphics)))
        (let [saved
              (yaml/load (resource-node/save-data-content (g/node-value node :save-data)) keyword)]
          (is (= selection (app-manifest/get-setting-value saved app-manifest/graphics-setting)))
          (is (coll/not-any? #{"GraphicsAdapterVulkan"}
                             (get-in saved [:platforms :linux :context :excludeSymbols]))))))))

;; Verifies every Windows backend transition updates link inputs and preserves unrelated
;; settings, guarding against stale backend libraries and symbols.
(deftest windows-graphics-setting-test
  (let [setting app-manifest/graphics-setting-windows
        selections {:open-gl #{:open-gl}
                    :vulkan #{:vulkan}
                    :dx12 #{:dx12}
                    :open-gl-vulkan #{:open-gl :vulkan}
                    :open-gl-dx12 #{:open-gl :dx12}
                    :vulkan-dx12 #{:vulkan :dx12}
                    :open-gl-vulkan-dx12 #{:open-gl :vulkan :dx12}}
        original (app-manifest/set-setting-value
                   {:platforms {:x86_64-win32 {:context {:libs ["custom"]
                                                         :symbols ["CustomExtension"]}}
                                :arm64-ios {:context {:libs ["custom_ios"]}}}}
                   app-manifest/graphics-setting :vulkan)]
    (is (= :dx12 (app-manifest/get-setting-value {} setting)))
    (is (= (set (keys selections)) (into #{} (map first) app-manifest/windows-graphics-choice-options)))

    (doseq [from (keys selections)
            [to backends] selections]
      (testing (str from " -> " to)
        (let [manifest (-> original
                           (app-manifest/set-setting-value setting from)
                           (app-manifest/set-setting-value setting to))
              context (get-in manifest [:platforms :x86_64-win32 :context])
              libs (set (:libs context))
              excluded (set (:excludeLibs context))
              symbols (set (:symbols context))
              excluded-symbols (set (:excludeSymbols context))]
          (is (= to (app-manifest/get-setting-value manifest setting)))

          (doseq [[backend library symbol] [[:vulkan "graphics_vulkan" "GraphicsAdapterVulkan"]
                                            [:open-gl "graphics" "GraphicsAdapterOpenGL"]]]
            (is (= (contains? backends backend) (contains? libs library)))
            (is (= (contains? backends backend) (contains? symbols symbol))))

          (doseq [library ["d3d12.lib" "dxgi.lib" "d3dcompiler.lib"]]
            (is (not (contains? libs library))))

          (doseq [library ["platform_vulkan" "vulkan-1"]]
            (is (= (contains? backends :vulkan) (contains? libs library))))
          (is (= (contains? backends :vulkan) (contains? excluded "platform")))
          (is (= (not (contains? backends :dx12)) (contains? excluded "graphics_dx12")))
          (is (= (not (contains? backends :dx12)) (contains? excluded-symbols "GraphicsAdapterDX12")))
          (is (contains? libs "custom"))
          (is (contains? symbols "CustomExtension"))
          (is (= (dissoc (:platforms original) :x86_64-win32)
                 (dissoc (:platforms manifest) :x86_64-win32)))
          (is (= context (get-in (app-manifest/set-setting-value manifest app-manifest/graphics-setting :open-gl)
                                 [:platforms :x86_64-win32 :context])))
          (is (= manifest (app-manifest/set-setting-value manifest setting to))))))))

;; Verifies legacy Windows Vulkan library names are recognized and removed when selecting
;; DX12, guarding against stale link inputs after changing backends.
(deftest windows-graphics-legacy-library-names-test
  (doseq [libs [["libgraphics_vulkan.lib" "platform_vulkan.lib" "vulkan-1.lib"]
                ["graphics_vulkan" "platform_vulkan" "vulkan-1"]]
          [excluded selection] [[[] :vulkan-dx12] [["libgraphics"] :vulkan-dx12]]]
    (let [legacy {:platforms {:x86_64-win32
                              {:context {:libs libs
                                         :excludeLibs (conj excluded "platform")
                                         :symbols ["GraphicsAdapterVulkan"]
                                         :excludeSymbols (if (coll/empty? excluded) [] ["GraphicsAdapterOpenGL"])}}}}
          setting app-manifest/graphics-setting-windows
          dx12 (app-manifest/set-setting-value legacy setting :dx12)
          context (get-in dx12 [:platforms :x86_64-win32 :context])]
      (is (= selection (app-manifest/get-setting-value legacy setting)))
      (is (= :dx12 (app-manifest/get-setting-value dx12 setting)))
      (is (= #{} (set (:libs context))))
      (is (= [] (:excludeLibs context)))
      (is (= [] (:symbols context))))))

;; Verifies redundant legacy DX12 libraries are removed on backend selection,
;; since these libraries are now supplied by engine defaults.
(deftest windows-dx12-system-library-names-test
  (let [setting app-manifest/graphics-setting-windows
        sdk-libs ["d3d12.lib" "dxgi.lib" "d3dcompiler.lib"]
        bare-libs ["D3D12" "DXGI" "d3dcompiler"]
        legacy-libs ["D3D12.lib" "DXGI.lib" "d3dcompiler.lib"]]
    (doseq [libraries [sdk-libs bare-libs legacy-libs
                       ["d3d12" "dxgi" "d3dcompiler"]
                       (into [] cat [sdk-libs bare-libs legacy-libs])]]
      (let [manifest {:platforms {:x86_64-win32
                                  {:context {:libs (into ["custom" "graphics_dx12"] libraries)
                                             :symbols ["GraphicsAdapterDX12"]}}}}
            normalized (app-manifest/set-setting-value manifest setting :open-gl-dx12)
            cleared (app-manifest/set-setting-value manifest setting :open-gl)]
        (is (= :dx12 (app-manifest/get-setting-value manifest setting)))
        (is (= #{"custom" "graphics"}
               (set (get-in normalized [:platforms :x86_64-win32 :context :libs]))))
        (is (= #{"custom" "graphics"}
               (set (get-in cleared [:platforms :x86_64-win32 :context :libs]))))))))

;; Preserve Vulkan-only choices while retaining explicitly enabled DX12.
(deftest windows-vulkan-selection-migration-test
  (let [legacy
        {:platforms {:x86_64-win32
                     {:context {:libs ["graphics_vulkan.lib"]
                                :excludeLibs ["graphics"]
                                :symbols ["GraphicsAdapterVulkan"]
                                :excludeSymbols ["GraphicsAdapterOpenGL"]}}}}

        migrated
        (#'app-manifest/migrate-windows-vulkan-selection legacy)

        explicit-dx12
        (update-in legacy [:platforms :x86_64-win32 :context :symbols]
                   conj "GraphicsAdapterDX12")]
    (is (= ["graphics" "graphics_dx12"]
           (get-in migrated [:platforms :x86_64-win32 :context :excludeLibs])))
    (is (= migrated (#'app-manifest/migrate-windows-vulkan-selection migrated)))
    (is (= explicit-dx12
           (#'app-manifest/migrate-windows-vulkan-selection explicit-dx12)))
    (is (= {} (#'app-manifest/migrate-windows-vulkan-selection {})))))

;; Verifies existing manifests pick up Windows defaults and all new choices
;; survive serialization, guarding against editor load/save compatibility regressions.
(deftest windows-graphics-compatibility-test
  (test-util/with-loaded-project
    (doseq [[filename selection] [["default.appmanifest" :dx12]
                                  ["vulkan.appmanifest" :vulkan]
                                  ["vulkan_and_opengl.appmanifest" :vulkan-dx12]]]
      (let [node (test-util/resource-node project (str "/app_manifest/" filename))]
        (is (= selection (g/node-value node :graphics-windows)))))

    (let [node (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (doseq [[selection] app-manifest/windows-graphics-choice-options]
        (g/set-property! node :graphics-windows selection)
        (is (= selection (g/node-value node :graphics-windows)))

        (let [saved (yaml/load (slurp (data/lines-reader (g/node-value node :modified-lines))) keyword)]
          (is (= selection (app-manifest/get-setting-value saved app-manifest/graphics-setting-windows))))))))

;; Migrates legacy mobile backend libraries without changing desktop libraries,
;; custom inputs, invalid fields, or the meaning of Vulkan-only exclusions.
(deftest mobile-platform-library-migration-test
  (doseq [platform (into #{:android :ios :web} cat [app-manifest/android app-manifest/ios app-manifest/web])]
    (let [context {:libs ["graphics_vulkan" "dmglfw_vulkan" "custom"]
                   :excludeLibs ["graphics_opengles" "dmglfw"]
                   :engineLibs ["dmglfw" nil 42]
                   :symbols ["dmglfw"]}
          manifest {:platforms {platform {:context context}
                                :x86_64-linux {:context context}}}
          migrated (#'app-manifest/migrate-mobile-library-names manifest)]
      (is (= {:libs ["graphics_vulkan" "platform_vulkan" "custom"]
              :excludeLibs ["graphics_opengles" "platform"]
              :engineLibs ["platform" nil 42]
              :symbols ["dmglfw"]}
             (get-in migrated [:platforms platform :context])))
      (is (= context (get-in migrated [:platforms :x86_64-linux :context])))
      (is (= migrated (#'app-manifest/migrate-mobile-library-names migrated)))))
  (doseq [manifest [true {} {:platforms {:android {:context {:libs "dmglfw"}}}}]]
    (is (= manifest (#'app-manifest/migrate-mobile-library-names manifest)))))

;; Verifies each Android renderer choice selects a single native platform variant.
(deftest android-graphics-setting-test
  (testing "OpenGL-only Android excludes Vulkan link inputs"
    (let [manifest (-> {}
                       (app-manifest/set-setting-value app-manifest/graphics-setting-android :both)
                       (app-manifest/set-setting-value app-manifest/graphics-setting-android :open-gl))]
      (doseq [platform [:armv7-android :arm64-android :x86_64-android]]
        (let [context (get-in manifest [:platforms platform :context])]
          (is (some #{"graphics_opengles"} (:libs context)))
          (is (coll/any? #{"platform"} (:libs context)))
          (is (coll/any? #{"platform_vulkan"} (:excludeLibs context)))
          (is (not-any? #{"graphics"} (:libs context)))
          (is (not-any? #{"vulkan"} (:excludeLibs context)))
          (is (some #{"vulkan"} (:excludeDynamicLibs context)))
          (is (not-any? #{"vulkan"} (:dynamicLibs context)))
          (is (some #{"EGL"} (:dynamicLibs context)))
          (is (some #{"GLESv2"} (:dynamicLibs context)))))))
  (testing "Vulkan-only Android excludes OpenGL ES link inputs"
    (let [manifest (app-manifest/set-setting-value {} app-manifest/graphics-setting-android :vulkan)]
      (doseq [platform [:armv7-android :arm64-android :x86_64-android]]
        (let [context (get-in manifest [:platforms platform :context])]
          (is (some #{"graphics_vulkan"} (:libs context)))
          (is (coll/any? #{"platform_vulkan"} (:libs context)))
          (is (some #{"graphics_opengles"} (:excludeLibs context)))
          (is (coll/any? #{"platform"} (:excludeLibs context)))
          (is (some #{"GraphicsAdapterOpenGLES"} (:excludeSymbols context)))
          (is (some #{"vulkan"} (:excludeDynamicLibs context)))
          (is (some #{"EGL"} (:excludeDynamicLibs context)))
          (is (some #{"GLESv1_CM"} (:excludeDynamicLibs context)))
          (is (some #{"GLESv2"} (:excludeDynamicLibs context))))))))

(def apple-graphics-selections
  [:open-gl :metal :vulkan :open-gl-metal :open-gl-vulkan])

(deftest osx-graphics-setting-test
  (testing "OSX supports every OpenGL/Metal/Vulkan selection"
    (doseq [selection apple-graphics-selections]
      (let [manifest (-> {}
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx :metal)
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx selection))]
        (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx))))))
  (testing "Metal is the default OSX adapter with no manifest link inputs"
    (is (= :metal (app-manifest/get-setting-value {} app-manifest/graphics-setting-osx)))
    (doseq [selection apple-graphics-selections]
      (let [manifest (-> {}
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx selection)
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx :metal))]
        (doseq [platform [:arm64-osx :x86_64-osx]]
          (run! #(is (coll/empty? %))
                (coll/vals (get-in manifest [:platforms platform :context])))))))
  (testing "Metal-only OSX uses engine defaults"
    (let [manifest (app-manifest/set-setting-value {} app-manifest/graphics-setting-osx :metal)]
      (is (= :metal (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx)))
      (doseq [platform [:arm64-osx :x86_64-osx]]
        (let [context (get-in manifest [:platforms platform :context])]
          (is (coll/not-any? #{"graphics_metal"} (:libs context)))
          (is (coll/not-any? #{"platform"} (:engineLibs context)))
          (is (coll/not-any? #{"GraphicsAdapterMetal"} (:symbols context)))
          (is (coll/not-any? #{"Metal"} (:frameworks context)))
          (is (coll/not-any? #{"IOSurface"} (:frameworks context)))
          (is (coll/not-any? #{"QuartzCore"} (:frameworks context)))
          (is (coll/not-any? #{"graphics"} (:excludeLibs context)))
          (is (not-any? #{"platform"} (:excludeLibs context)))
          (is (coll/not-any? #{"graphics_vulkan"} (:excludeLibs context)))
          (is (coll/not-any? #{"platform_vulkan"} (:excludeLibs context)))
          (is (coll/not-any? #{"MoltenVK"} (:excludeLibs context)))
          (is (coll/not-any? #{"GraphicsAdapterOpenGL"} (:excludeSymbols context)))
          (is (coll/not-any? #{"GraphicsAdapterVulkan"} (:excludeSymbols context)))))))
  (testing "Metal-only OSX removes stale explicit Vulkan link inputs"
    (let [explicit-vulkan-manifest {:platforms {:arm64-osx {:context {:excludeLibs ["graphics" "platform"]
                                                                      :excludeSymbols ["GraphicsAdapterOpenGL"]
                                                                      :symbols ["GraphicsAdapterVulkan"]
                                                                      :libs ["graphics_vulkan" "platform_vulkan" "MoltenVK"]
                                                                      :frameworks ["Metal" "IOSurface" "QuartzCore"]}}
                                                :x86_64-osx {:context {:excludeLibs ["graphics" "platform"]
                                                                       :excludeSymbols ["GraphicsAdapterOpenGL"]
                                                                       :symbols ["GraphicsAdapterVulkan"]
                                                                       :libs ["graphics_vulkan" "platform_vulkan" "MoltenVK"]
                                                                       :frameworks ["Metal" "IOSurface" "QuartzCore"]}}}}
          manifest (app-manifest/set-setting-value explicit-vulkan-manifest app-manifest/graphics-setting-osx :metal)]
      (is (= :metal (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx)))
      (doseq [platform [:arm64-osx :x86_64-osx]]
        (let [context (get-in manifest [:platforms platform :context])]
          (is (coll/not-any? #{"graphics_metal"} (:libs context)))
          (is (coll/not-any? #{"platform"} (:engineLibs context)))
          (is (not-any? #{"graphics_vulkan"} (:libs context)))
          (is (not-any? #{"platform_vulkan"} (:libs context)))
          (is (not-any? #{"MoltenVK"} (:libs context)))
          (is (coll/not-any? #{"GraphicsAdapterMetal"} (:symbols context)))
          (is (not-any? #{"GraphicsAdapterVulkan"} (:symbols context)))))))
  (testing "OSX selections without Metal do not keep Metal leftovers"
    (doseq [selection [:open-gl :open-gl-vulkan :vulkan]]
      (let [manifest (-> {}
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx :metal)
                         (app-manifest/set-setting-value app-manifest/graphics-setting-osx selection))]
        (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx)))
        (doseq [platform [:arm64-osx :x86_64-osx]]
          (let [context (get-in manifest [:platforms platform :context])]
            (is (not-any? #{"graphics_metal"} (:libs context)))
            (is (not-any? #{"GraphicsAdapterMetal"} (:symbols context)))))))))

(deftest macos-graphics-overrides-test
  (let [expected {:metal {}
                  :open-gl-metal {:libs ["graphics"]
                                  :symbols ["GraphicsAdapterOpenGL"]
                                  :frameworks ["OpenGL"]}
                  :open-gl {:libs ["graphics"]
                            :symbols ["GraphicsAdapterOpenGL"]
                            :frameworks ["OpenGL"]
                            :excludeLibs ["graphics_metal"]
                            :excludeSymbols ["GraphicsAdapterMetal"]}
                  :vulkan {:libs ["graphics_vulkan" "platform_vulkan" "MoltenVK"]
                           :symbols ["GraphicsAdapterVulkan"]
                           :excludeLibs ["platform" "graphics_metal"]
                           :excludeSymbols ["GraphicsAdapterMetal"]}
                  :open-gl-vulkan {:libs ["graphics" "graphics_vulkan" "platform_vulkan" "MoltenVK"]
                                   :symbols ["GraphicsAdapterOpenGL" "GraphicsAdapterVulkan"]
                                   :frameworks ["OpenGL"]
                                   :excludeLibs ["platform" "graphics_metal"]
                                   :excludeSymbols ["GraphicsAdapterMetal"]}}
        legacy-setting (app-manifest/make-choice-setting
                         :open-gl (concat app-manifest/open-gl-osx-toggles app-manifest/exclude-metal-osx-toggles app-manifest/exclude-vulkan-osx-toggles)
                         :metal (concat app-manifest/metal-osx-toggles app-manifest/exclude-open-gl-osx-toggles app-manifest/exclude-vulkan-osx-toggles)
                         :vulkan (concat app-manifest/explicit-vulkan-osx-toggles app-manifest/exclude-open-gl-osx-toggles app-manifest/exclude-metal-osx-toggles)
                         :open-gl-metal (concat app-manifest/open-gl-osx-toggles app-manifest/metal-osx-toggles app-manifest/exclude-vulkan-osx-toggles)
                         :open-gl-vulkan (concat app-manifest/open-gl-osx-toggles app-manifest/explicit-vulkan-osx-toggles app-manifest/exclude-metal-osx-toggles)
                         :unused)]
    (doseq [source-setting [legacy-setting app-manifest/graphics-setting-osx]
            from apple-graphics-selections
            to apple-graphics-selections]
      (let [original (app-manifest/set-setting-value {} source-setting from)
            original (assoc-in original [:platforms :arm64-osx :context :linkFlags] ["custom-link-flag"])
            manifest (app-manifest/set-setting-value original app-manifest/graphics-setting-osx to)]
        (is (= from (app-manifest/get-setting-value original app-manifest/graphics-setting-osx)))
        (is (= to (app-manifest/get-setting-value manifest app-manifest/graphics-setting-osx)))
        (is (= ["custom-link-flag"] (get-in manifest [:platforms :arm64-osx :context :linkFlags])))
        (doseq [platform app-manifest/macos]
          (is (= (get expected to)
                 (into {} (filter (comp seq val))
                       (dissoc (get-in manifest [:platforms platform :context]) :linkFlags)))))))))

(deftest ios-graphics-setting-test
  (testing "iOS supports every OpenGL/Metal/Vulkan selection"
    (doseq [selection apple-graphics-selections]
      (let [manifest (-> {}
                         (app-manifest/set-setting-value app-manifest/graphics-setting-ios :metal)
                         (app-manifest/set-setting-value app-manifest/graphics-setting-ios selection))]
        (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting-ios))))))
  (testing "Metal-only iOS includes Metal and excludes OpenGL/Vulkan"
    (let [manifest (app-manifest/set-setting-value {} app-manifest/graphics-setting-ios :metal)]
      (is (= :metal (app-manifest/get-setting-value manifest app-manifest/graphics-setting-ios)))
      (doseq [platform [:arm64-ios]]
        (let [context (get-in manifest [:platforms platform :context])]
          (is (some #{"graphics_metal"} (:libs context)))
          (is (some #{"GraphicsAdapterMetal"} (:symbols context)))
          (is (some #{"Metal"} (:frameworks context)))
          (is (some #{"IOSurface"} (:frameworks context)))
          (is (some #{"QuartzCore"} (:frameworks context)))))
      (let [context (get-in manifest [:platforms :arm64-ios :context])]
        (is (some #{"graphics"} (:excludeLibs context)))
        (is (some #{"graphics_vulkan"} (:excludeLibs context)))
        (is (some #{"MoltenVK"} (:excludeLibs context)))
        (is (some #{"GraphicsAdapterOpenGL"} (:excludeSymbols context)))
        (is (some #{"GraphicsAdapterVulkan"} (:excludeSymbols context))))))
  (testing "Vulkan-only iOS leaves the simulator Metal default unchanged"
    (let [manifest (app-manifest/set-setting-value {} app-manifest/graphics-setting-ios :vulkan)
          arm64-context (get-in manifest [:platforms :arm64-ios :context])
          simulator-context (get-in manifest [:platforms :arm64_sim-ios :context])]
      (is (= :vulkan (app-manifest/get-setting-value manifest app-manifest/graphics-setting-ios)))
      (is (some #{"graphics_vulkan"} (:libs arm64-context)))
      (is (some #{"MoltenVK"} (:libs arm64-context)))
      (is (some #{"GraphicsAdapterVulkan"} (:symbols arm64-context)))
      (is (some #{"graphics"} (:excludeLibs arm64-context)))
      (is (some #{"GraphicsAdapterOpenGL"} (:excludeSymbols arm64-context)))
      (is (not-any? #{"graphics"} (:excludeLibs simulator-context)))
      (is (not-any? #{"GraphicsAdapterOpenGL"} (:excludeSymbols simulator-context)))
      (is (not-any? #{"graphics_vulkan"} (:libs simulator-context)))
      (is (not-any? #{"GraphicsAdapterVulkan"} (:symbols simulator-context)))
      (is (not-any? #{"graphics_metal"} (:libs simulator-context)))
      (is (not-any? #{"GraphicsAdapterMetal"} (:symbols simulator-context)))
      (is (nil? simulator-context))))
  (testing "Generic graphics changes do not clear iOS graphics"
    (let [manifest (-> {}
                       (app-manifest/set-setting-value app-manifest/graphics-setting-ios :metal)
                       (app-manifest/set-setting-value app-manifest/graphics-setting :open-gl))]
      (is (= :open-gl (app-manifest/get-setting-value manifest app-manifest/graphics-setting)))
      (is (= :metal (app-manifest/get-setting-value manifest app-manifest/graphics-setting-ios)))))
  (testing "iOS graphics changes do not clear generic graphics"
    (doseq [selection [:metal :vulkan :open-gl-metal :open-gl-vulkan]]
      (let [manifest (-> {}
                         (app-manifest/set-setting-value app-manifest/graphics-setting :open-gl)
                         (app-manifest/set-setting-value app-manifest/graphics-setting-ios selection))]
        (is (= :open-gl (app-manifest/get-setting-value manifest app-manifest/graphics-setting)))
        (is (= selection (app-manifest/get-setting-value manifest app-manifest/graphics-setting-ios)))))))

(deftest manifestation-compatibility-test
  (test-util/with-loaded-project
    (testing "/app_manifest/default.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/default.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-gui)))
        (is (= false (g/node-value manifest :exclude-particle-fx)))
        (is (= false (g/node-value manifest :exclude-tilemap)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :open-gl (g/node-value manifest :graphics-ios)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))
        (is (true? (g/node-value manifest :use-rich-text)))))
    (testing "/app_manifest/exclude_physics_2d.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/exclude_physics_2d.appmanifest")]
        (is (= :none (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/exclude_physics_3d.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/exclude_physics_3d.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :none (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/exclude_physics.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/exclude_physics.appmanifest")]
        (is (= :none (g/node-value manifest :physics-2d)))
        (is (= :none (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/physics_2d_box2dv3.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/physics_2d_box2dv3.appmanifest")]
        (is (= :v3 (g/node-value manifest :physics-2d)))
        (is (= :none (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/physics_box2dv3_3d.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/physics_box2dv3_3d.appmanifest")]
        (is (= :v3 (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/exclude_many.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/exclude_many.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= true (g/node-value manifest :exclude-record)))
        (is (= :none (g/node-value manifest :profiler)))
        (is (= true (g/node-value manifest :exclude-sound)))
        (is (= true (g/node-value manifest :exclude-input)))
        (is (= true (g/node-value manifest :exclude-liveupdate)))
        (is (= :none (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/vulkan.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/vulkan.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :vulkan (g/node-value manifest :graphics)))
        (is (= :vulkan (g/node-value manifest :graphics-osx)))
        (is (= :vulkan (g/node-value manifest :graphics-ios)))
        (is (= :vulkan (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/vulkan_and_opengl.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/vulkan_and_opengl.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (nil? (g/node-value manifest :graphics-osx)))
        (is (nil? (g/node-value manifest :graphics-ios)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/opengl_osx.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/opengl_osx.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :open-gl (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/vulkan_and_opengl_osx.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/vulkan_and_opengl_osx.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :open-gl-vulkan (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/metal_osx.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/metal_osx.appmanifest")]
        (is (= :metal (g/node-value manifest :graphics-osx)))))
    (testing "/app_manifest/metal_ios.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/metal_ios.appmanifest")]
        (is (= :metal (g/node-value manifest :graphics-ios)))))
    (testing "/app_manifest/webgpu.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/webgpu.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gpu (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/webgpu_and_webgl.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/webgpu_and_webgl.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= false (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :both (g/node-value manifest :graphics-web)))))
    (testing "/app_manifest/android_support.appmanifest"
      (let [manifest (test-util/resource-node project "/app_manifest/android_support.appmanifest")]
        (is (= :legacy (g/node-value manifest :physics-2d)))
        (is (= :bullet (g/node-value manifest :physics-3d)))
        (is (= false (g/node-value manifest :exclude-record)))
        (is (= :debug-only (g/node-value manifest :profiler)))
        (is (= false (g/node-value manifest :exclude-sound)))
        (is (= false (g/node-value manifest :exclude-input)))
        (is (= false (g/node-value manifest :exclude-liveupdate)))
        (is (= :uastc (g/node-value manifest :basis-transcoder)))
        (is (= true (g/node-value manifest :use-android-support-lib)))
        (is (= :both (g/node-value manifest :graphics)))
        (is (= :metal (g/node-value manifest :graphics-osx)))
        (is (= :both (g/node-value manifest :graphics-android)))
        (is (= :web-gl (g/node-value manifest :graphics-web)))))))

;; The editor checkbox must replace the datastore on every platform, survive
;; save/reload, and remove the replacement when the feature is enabled again.
(deftest exclude-datastore-test
  (let [content
        (test-util/with-loaded-project
          (let [node (test-util/resource-node project "/app_manifest/default.appmanifest")]
            (is (false? (g/node-value node :exclude-datastore)))
            (g/set-property! node :exclude-datastore true)
            (is (true? (g/node-value node :exclude-datastore)))
            (let [manifest (g/node-value node :manifest)
                  content (resource-node/save-data-content (g/node-value node :save-data))]
              (doseq [platform app-manifest/all-platforms]
                (is (= ["datastore"] (get-in manifest [:platforms platform :context :excludeLibs])))
                (is (= ["datastore_null"] (get-in manifest [:platforms platform :context :libs]))))
              (is (= manifest (yaml/load content keyword)))
              (g/set-property! node :exclude-datastore false)
              (is (false? (g/node-value node :exclude-datastore)))
              (doseq [platform app-manifest/all-platforms]
                (is (= [] (get-in (g/node-value node :manifest) [:platforms platform :context :excludeLibs])))
                (is (= [] (get-in (g/node-value node :manifest) [:platforms platform :context :libs]))))
              content)))]
    (test-util/with-temp-project-content
      {"/datastore.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/datastore.appmanifest")
            save-data (g/node-value node :save-data)]
        (is (true? (g/node-value node :exclude-datastore)))
        (is (false? (:dirty save-data)))
        (is (= content (resource-node/save-data-content save-data)))))))

;; Verifies independent screenshot and video exclusions in a saved app manifest.
(deftest independent-screenshot-exclusion-test
  (test-util/with-loaded-project
    (let [node
          (test-util/resource-node project "/app_manifest/default.appmanifest")]
      (g/set-property! node :exclude-screenshots true)
      (is (true? (g/node-value node :exclude-screenshots)))
      (is (false? (g/node-value node :exclude-record)))
      (let [saved
            (yaml/load (resource-node/save-data-content (g/node-value node :save-data)) keyword)]
        (doseq [platform app-manifest/desktop]
          (is (= ["screenshot" "screenshot_script" "screenshot_service"]
                 (get-in saved [:platforms platform :context :excludeLibs])))
          (is (= ["Screenshot" "ScriptScreenshot" "ScreenshotService"]
                 (get-in saved [:platforms platform :context :excludeSymbols])))))
      (g/set-property! node :exclude-record true)
      (g/set-property! node :exclude-screenshots false)
      (is (true? (g/node-value node :exclude-record)))
      (is (false? (g/node-value node :exclude-screenshots))))))

;; Toggling Exclude Screenshots must preserve lib-prefixed Windows exclusions.
(deftest preserve-custom-windows-screenshot-exclusions-test
  (let [path [:platforms :x86_64-win32 :context :excludeLibs]

        exclusions
        ["libscreenshot" "libscreenshot_script" "libscreenshot_service"]

        manifest (assoc-in {} path exclusions)
        initial-content (yaml/dump manifest)]
    (test-util/with-temp-project-content
      {"/custom.appmanifest" (data/string->lines initial-content)}
      (let [node (test-util/resource-node project "/custom.appmanifest")]
        (g/set-property! node :exclude-screenshots true)
        (g/set-property! node :exclude-screenshots false)
        (let [save-data (g/node-value node :save-data)
              content (resource-node/save-data-content save-data)
              saved (yaml/load content keyword)]
          (is (= exclusions (get-in saved path))))))))

;; Switching decoders must save one archive and preserve the exclusion setting.
(deftest basis-transcoder-choice-test
  (let [content
        (test-util/with-temp-project-content
          {"/textures.appmanifest" ["platforms: {}"]}
          (let [node (test-util/resource-node project "/textures.appmanifest")]
            (is (= :uastc (g/node-value node :basis-transcoder)))
            (g/set-property! node :basis-transcoder :none)
            (g/set-property! node :basis-transcoder :xuastc)
            (let [content
                  (resource-node/save-data-content (g/node-value node :save-data))

                  manifest (yaml/load content keyword)]
              (doseq [platform app-manifest/all-platforms
                      :let [context
                            (get-in manifest [:platforms platform :context])]]
                (is (= ["basis_transcoder"] (:excludeLibs context)))
                (is (= ["basis_transcoder_xuastc"] (:libs context))))
              content)))]
    (test-util/with-temp-project-content
      {"/textures.appmanifest" (data/string->lines content)}
      (let [node (test-util/resource-node project "/textures.appmanifest")]
        (is (= :xuastc (g/node-value node :basis-transcoder)))
        (doseq [[choice libs excluded-libs]
                [[:none ["graphics_transcoder_null"] #{"basis_transcoder" "graphics_transcoder_basisu"}]
                 [:uastc [] #{}]]]
          (g/set-property! node :basis-transcoder choice)
          (is (= choice (g/node-value node :basis-transcoder)))
          (let [manifest (g/node-value node :manifest)]
            (doseq [platform app-manifest/all-platforms
                    :let [context
                          (get-in manifest [:platforms platform :context])]]
              (is (= libs (:libs context)))
              (is (= excluded-libs (set (:excludeLibs context)))))))))))

(deftest modification-test
  (test-util/with-loaded-project
    (let [manifest (test-util/resource-node project "/app_manifest/default.appmanifest")
          text #(slurp (data/lines-reader (g/node-value manifest :modified-lines)))]
      (is (false? (string/includes? (text) "record_script")))
      (is (false? (g/node-value manifest :exclude-record)))
      (g/set-property! manifest :exclude-record true)
      (is (string/includes? (text) "record_script"))
      (is (true? (g/node-value manifest :exclude-record)))
      (g/set-property! manifest :exclude-record false)
      (is (false? (string/includes? (text) "record_script")))
      (is (false? (g/node-value manifest :exclude-record)))

      (g/set-property! manifest :exclude-gui true)
      (g/set-property! manifest :exclude-particle-fx true)
      (g/set-property! manifest :exclude-tilemap true)
      (is (string/includes? (text) "gui_null"))
      (is (string/includes? (text) "particle_null"))
      (is (string/includes? (text) "ResourceTypeTileMap"))
      (is (true? (g/node-value manifest :exclude-gui)))
      (is (true? (g/node-value manifest :exclude-particle-fx)))
      (is (true? (g/node-value manifest :exclude-tilemap)))

      (g/set-property! manifest :exclude-gui false)
      (g/set-property! manifest :exclude-particle-fx false)
      (g/set-property! manifest :exclude-tilemap false)
      (is (false? (string/includes? (text) "gui_null")))
      (is (false? (string/includes? (text) "particle_null")))
      (is (false? (string/includes? (text) "ResourceTypeTileMap")))

      (testing "indeterminate rich-text settings remain indeterminate"
        (g/set-property! manifest :manifest
          {:platforms {:arm64-osx {:context {:libs ["font_richtext_null"]}}}})
        (is (nil? (g/node-value manifest :use-rich-text)))))))

(deftest simulator-graphics-migration-test
  (let [manifest
        {:platforms
         {:arm64_sim-ios
          {:context
           {:libs ["graphics_metal" "custom"]
            :excludeLibs ["graphics_metal"]
            :excludeSymbols ["GraphicsAdapterMetal"]}}

          :arm64-ios
          {:context
           {:excludeLibs ["graphics_metal"]}}}}

        migrated (#'app-manifest/migrate-simulator-graphics manifest)]
    (is (= ["custom"] (get-in migrated [:platforms :arm64_sim-ios :context :libs])))
    (is (= [] (get-in migrated [:platforms :arm64_sim-ios :context :excludeLibs])))
    (is (= [] (get-in migrated [:platforms :arm64_sim-ios :context :excludeSymbols])))
    (is (= (get-in manifest [:platforms :arm64-ios]) (get-in migrated [:platforms :arm64-ios])))
    (is (= migrated (#'app-manifest/migrate-simulator-graphics migrated)))))
