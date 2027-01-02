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
(ns editor.app-manifest
  (:require [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.code.data :as data]
            [editor.code.resource :as r]
            [editor.code.util :as util]
            [editor.graph-util :as gu]
            [editor.localization :as localization]
            [editor.properties :as properties]
            [editor.resource-io :as resource-io]
            [editor.yaml :as yaml]
            [util.coll :as coll])
  (:import [com.dynamo.bob.util AppManifestMigration]
           [java.util LinkedHashMap]))

(def macos #{:x86_64-osx :arm64-osx})

(def windows #{:x86_64-win32})

(def android #{:armv7-android :arm64-android :x86_64-android})

(def ios #{:arm64-ios :arm64_sim-ios})

(def web #{:wasm-web :wasm_pthread-web})

(def linux #{:x86_64-linux :arm64-linux})

(def desktop (coll/into-> [macos windows linux] #{} cat))

(def vulkan-osx #{:x86_64-osx :arm64-osx})

(def vulkan-ios #{:arm64-ios})

(def metal-ios #{:arm64-ios})

(def all-platforms
  #{;; ios
    :arm64-ios :arm64_sim-ios
    ;; android
    :armv7-android :arm64-android :x86_64-android
    ;; osx
    :x86_64-osx :arm64-osx
    ;; linux
    :x86_64-linux :arm64-linux
    ;; windows
    :x86_64-win32
    ;; web
    :wasm-web :wasm_pthread-web})

(def windows-lib-name-overrides
  {"vpx" "vpx"
   "vulkan" "vulkan-1"})

(def legacy-windows-unprefixed-lib-names
  ;; App manifests authored before the CMake migration may still use Waf's
  ;; Windows library names. Keep reading them, but write current names.
  #{"gamesys"
    "gamesys_model"
    "gamesys_model_null"
    "gamesys_rig"
    "gamesys_rig_null"
    "hid"
    "hid_null"
    "input"
    "platform"
    "platform_null"
    "platform_vulkan"
    "script_box2d_defold"
    "vpx"})

(defn- windows-lib-name [lib]
  (or (windows-lib-name-overrides lib)
      (get AppManifestMigration/WINDOWS_LIBRARY_NAMES lib)
      (str "lib" lib)))

(defn- legacy-windows-lib-name [lib]
  (or (windows-lib-name-overrides lib)
      (and (contains? legacy-windows-unprefixed-lib-names lib) lib)
      (str "lib" lib)))

(defn platformify-excluded-lib [platform lib]
  (if (contains? windows platform)
    (windows-lib-name lib)
    lib))

(defn platformify-lib [platform lib]
  (platformify-excluded-lib platform lib))

(defn platformify-lib-filename [platform lib]
  (let [platform-lib (platformify-lib platform lib)]
    (if (contains? windows platform)
      (str platform-lib ".lib")
      platform-lib)))

(defn legacy-platformify-excluded-lib [platform lib]
  (if (contains? windows platform)
    (legacy-windows-lib-name lib)
    lib))

(defn legacy-platformify-lib [platform lib]
  (if (contains? windows platform)
    (str (legacy-platformify-excluded-lib platform lib) ".lib")
    lib))

;; region toggles

(defn contains-toggle
  "Create a toggle for membership in a platform context list.

  Optional :read-platforms searches those contexts when reading; writes still
  target :platform."
  ([platform key value]
   (contains-toggle platform key value [value]))
  ([platform key value values]
   {:toggle :contains
    :platform platform
    :key key
    :replacement-key (keyword (str (name key) "_replace"))
    :value value
    :values (vec (distinct values))}))

(defn boolean-toggle [platform key value]
  {:toggle :boolean :platform platform :key key :value value})

(defn exclude-libs-toggles [platforms libs]
  (for [p platforms
        l libs]
    (contains-toggle p :excludeLibs (platformify-excluded-lib p l)
                     [(platformify-excluded-lib p l)
                      (legacy-platformify-excluded-lib p l)])))

(defn libs-toggles [platforms libs]
  (for [p platforms
        l libs]
    (contains-toggle p :libs (platformify-lib p l)
                     [(platformify-lib p l)
                      (platformify-lib-filename p l)
                      (legacy-platformify-lib p l)])))

(defn generic-contains-toggles [platforms key values]
  (for [p platforms
        v values]
    (contains-toggle p key v)))

(defmacro ^{:arglists '([m & k+pred* default?])} get-in-guarded
  "Get value from nested map, performing an extra check after every get

  When either the key is absent or the check fails, the optional default value
  is returned

  Example:

    (get-in-guarded {:a 1} :a boolean?) => nil
    (get-in-guarded {:a 1} :a boolean? false) => false
    (get-in-guarded {:a true} :a boolean? false) => true"
  [m & args]
  (let [has-default (odd? (count args))
        default (if has-default (last args) nil)
        k+pred-pairs (partition 2 (if has-default (butlast args) args))
        m-sym (gensym "m")
        default-sym (gensym "default")]
    `(let [~m-sym ~m
           ~default-sym ~default]
       ~(reduce (fn [form [k pred]]
                  `(let [~m-sym (get ~m-sym ~k ::not-found)]
                     (if (or (identical? ::not-found ~m-sym)
                             (not (~pred ~m-sym)))
                       ~default-sym
                       ~form)))
                m-sym
                (reverse k+pred-pairs)))))

(defmacro ^{:arglists '([m pred fix & k+pred+fix* fn])} update-in-fixing
  "Update value in a nested map while performing nested checks + substitutions

  Args are:
  - a triplet of initial expr, pred, fix if pred fails
  - 0 or more triplets of key pred fix
  - fn that changes the value in a nested map

  Example:

    (update-in-fixing
      1 map? {}
      :foo number? 0
      inc)
    => {:foo 1}

    (update-in-fixing
      {:foo true} map? {}
      :foo number? 0
      inc)
    => {:foo 1}

    (update-in-fixing
      {:foo 1} map? {}
      :foo number? 0
      inc)
    => {:foo 2}"
  [m pred fix & args]
  {:pre [(= 1 (rem (count args) 3))]}
  (let [f-expr (last args)
        forms (partition 3 (butlast args))
        value-sym (gensym "value")
        map-sym (gensym "map")]
    `(let [~value-sym ~m
           ~value-sym (if (not (~pred ~value-sym))
                        ~fix
                        ~value-sym)]
       ~(reduce
          (fn [form [k pred fix]]
            `(let [~map-sym ~value-sym
                   ~value-sym (get ~map-sym ~k ::not-found)
                   ~value-sym (if (or (identical? ~value-sym ::not-found)
                                      (not (~pred ~value-sym)))
                                ~fix
                                ~value-sym)]
               (assoc ~map-sym ~k ~form)))
          `(~f-expr ~value-sym)
          (reverse forms)))))

(defn- effective-list-keys [context {:keys [key replacement-key]}]
  (if-not (vector? (get context replacement-key))
    [key]
    ;; Extender only appends the plain list if it follows its replacement.
    (if (and (vector? (get context key))
             (= replacement-key (coll/first-where #{key replacement-key} (coll/keys context))))
      [replacement-key key]
      [replacement-key])))

(defn- contains-list-value? [context list-keys accepted-values]
  (coll/any? (fn [list-key]
               (coll/any? accepted-values (get-in-guarded context list-key vector? [])))
             list-keys))

(defn get-toggle-value [manifest toggle]
  (case (:toggle toggle)
    :contains (let [{:keys [platform read-platforms value values]} toggle
                    accepted-values (set (or values [value]))]
                (coll/any? (fn [read-platform]
                             (let [context
                                   (get-in-guarded manifest :platforms map? read-platform map? :context map?)]
                               (contains-list-value? context (effective-list-keys context toggle) accepted-values)))
                           (or read-platforms [platform])))
    :boolean (let [{:keys [platform key value]} toggle
                   default-value (not value)]
               (= value (get-in-guarded manifest
                                        :platforms map?
                                        platform map?
                                        :context map?
                                        key boolean?
                                        default-value)))))

(defn- set-contains-toggle [context {:keys [key value values] :as toggle} enabled]
  (let [list-keys (effective-list-keys context toggle)
        accepted-values (set (or values [value]))]
    (cond
      (not enabled)
      (reduce (fn [context list-key]
                (let [items (get-in-guarded context list-key vector? [])]
                  (assoc context list-key (filterv #(not (contains? accepted-values %)) items))))
              context
              list-keys)

      (= key (first list-keys))
      (let [items (get-in-guarded context key vector? [])]
        (assoc context key (coll/into-> (conj items value) [] (distinct))))

      (contains-list-value? context list-keys accepted-values)
      context

      :else
      (update context (peek list-keys) conj value))))

(defn set-toggle-value [manifest toggle value]
  (case (:toggle toggle)
    :contains (update-in-fixing
                manifest map? {}
                :platforms map? {}
                (:platform toggle) map? {}
                :context map? {}
                #(set-contains-toggle % toggle value))

    :boolean (let [enabled value
                   {:keys [platform key value]} toggle]
               (update-in-fixing
                 manifest map? {}
                 :platforms map? {}
                 platform map? {}
                 :context map? {}
                 key boolean? false
                 (constantly (if enabled value (not value)))))))

;; endregion

;; region settings

(defn make-check-box-setting [toggles]
  {:setting :check-box :toggles toggles})

(defn make-choice-setting
  "Create a choice setting from alternating choice ids and toggles, ending with
  the id used when no choice is enabled

  Optional keys to assoc onto the result:
    :read-choices     [id toggles] pairs used instead of :choices when reading
    :cleanup-toggles  toggles disabled before any value is written"
  [& id+toggles-then-none]
  (let [none (last id+toggles-then-none)
        choices (into [] (partition-all 2) (butlast id+toggles-then-none))]
    (assert (or (keyword? none) (map? none)))
    (assert (every? (fn [[id toggles]]
                      (and (or (keyword? id) (map? id)) (coll? toggles) (every? map? toggles)))
                    choices))
    {:setting :choice
     :choices choices
     :none none}))

(defn get-setting-value [manifest setting]
  (case (:setting setting)
    :check-box
    (->> (:toggles setting)
         (mapv #(get-toggle-value manifest %))
         properties/unify-values)

    :choice
    (let [choices (or (:read-choices setting) (:choices setting))
          none (:none setting)
          first-fit-choice (some (fn [[_id toggles :as choice]]
                                   (when (properties/unify-values (mapv #(get-toggle-value manifest %) toggles))
                                     choice))
                                 choices)]
      (if first-fit-choice
        (let [[choice-id choice-toggles] first-fit-choice
              choice-toggle? (set choice-toggles)
              remaining-toggle-values (into []
                                            (comp
                                              (mapcat second)
                                              (remove choice-toggle?)
                                              (map #(get-toggle-value manifest %)))
                                            choices)]
          (if (or (zero? (count remaining-toggle-values))
                  (false? (properties/unify-values remaining-toggle-values)))
            choice-id
            nil))
        (let [all-toggles-unify-to-nil (nil? (properties/unify-values
                                               (into []
                                                     (comp
                                                       (mapcat second)
                                                       (map #(get-toggle-value manifest %)))
                                                     choices)))]
          (if all-toggles-unify-to-nil nil none))))))

(defn set-setting-value [manifest setting value]
  (case (:setting setting)
    :check-box (reduce #(set-toggle-value %1 %2 value) manifest (:toggles setting))
    :choice (let [manifest (reduce #(set-toggle-value %1 %2 false) manifest (:cleanup-toggles setting))
                  {:keys [choices none]} setting
                  enabled-toggles (if (= none value)
                                    nil
                                    (some (fn [[id toggles]]
                                            (when (= id value) toggles))
                                          choices))
                  disabled-toggles (if (= none value)
                                     (mapcat second choices)
                                     (into []
                                           (comp
                                             (remove #(= value (first %)))
                                             (mapcat second))
                                           choices))]
              (as-> manifest $
                (reduce #(set-toggle-value %1 %2 false) $ disabled-toggles)
                (reduce #(set-toggle-value %1 %2 true) $ enabled-toggles)))))

(defn setting-property-setter [setting]
  (fn [_evaluation-context self old new]
    (when-not (g/error? old)
      (g/update-property self :manifest set-setting-value setting new))))

(defmacro setting-property-getter [setting-sym]
  `(g/fnk [~'manifest]
     (get-setting-value ~'manifest ~setting-sym)))

(defn update-setting-value [manifest setting f & args]
  (let [v (get-setting-value manifest setting)
        v (if (nil? v)
            (case (:setting setting)
              :check-box false
              :choice (:none setting))
            v)]
    (set-setting-value manifest setting (apply f v args))))

(defn setting-property-updater [setting f & args]
  (fn [_evaluation-context self old new]
    (when-not (g/error? old)
      (apply g/update-property self :manifest update-setting-value setting f (concat args [new])))))

;; endregion

(def record-setting
  (make-check-box-setting
    (coll/into-> [(exclude-libs-toggles all-platforms ["record" "record_script"])
                  (exclude-libs-toggles desktop ["record_service"])
                  (exclude-libs-toggles linux ["openh264"])
                  (generic-contains-toggles all-platforms :excludeSymbols ["ScriptRecord"])
                  (generic-contains-toggles desktop :excludeSymbols ["EngineRecord"])]
      []
      cat)))

(def screenshot-setting
  (make-check-box-setting
    (coll/into-> [(generic-contains-toggles desktop :excludeLibs ["screenshot" "screenshot_script" "screenshot_service"])
                  (generic-contains-toggles desktop :excludeSymbols ["Screenshot" "ScriptScreenshot" "ScreenshotService"])]
      []
      cat)))

(def profiler-setting
  (let [none-toggles (concat
                       (libs-toggles all-platforms ["profile_null", "profilerext_null"])
                       (generic-contains-toggles all-platforms :excludeSymbols ["ProfilerBasic", "ProfilerRemotery", "ProfilerJS"])
                       (exclude-libs-toggles all-platforms ["profile", "profilerext", "profiler_remotery", "profiler_js"]))
        always-toggles (concat
                         (exclude-libs-toggles all-platforms ["profile_null", "profilerext_null"])
                         (generic-contains-toggles all-platforms :symbols ["ProfilerExt" "ProfilerBasic"])
                         (generic-contains-toggles windows :symbols ["ProfilerRemotery"])
                         (generic-contains-toggles macos :symbols ["ProfilerRemotery"])
                         (generic-contains-toggles linux :symbols ["ProfilerRemotery"])
                         (generic-contains-toggles android :symbols ["ProfilerRemotery"])
                         (generic-contains-toggles ios :symbols ["ProfilerRemotery"])
                         (generic-contains-toggles web :symbols ["ProfilerJS"])
                         (libs-toggles all-platforms ["profile", "profilerext"])
                         (libs-toggles windows ["profiler_remotery"])
                         (libs-toggles macos ["profiler_remotery"])
                         (libs-toggles linux ["profiler_remotery"])
                         (libs-toggles android ["profiler_remotery"])
                         (libs-toggles ios ["profiler_remotery"])
                         (libs-toggles web ["profiler_js"]))]
    (make-choice-setting
      :none none-toggles
      :always always-toggles
      :debug-only)))

(def font-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["font"])
      (libs-toggles all-platforms ["font_skribidi", "harfbuzz", "sheenbidi", "unibreak", "skribidi"]))))

(def rich-text-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["font_richtext"])
      (libs-toggles all-platforms ["font_richtext_null"]))))

(def sound-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["sound"])
      ;; Sound and Ogg need separate filters for the Vorbis registration.
      (generic-contains-toggles all-platforms :excludeSymbols
                                [AppManifestMigration/SOUND_DEVICE_AND_VORBIS "AudioDecoderWav"])
      (libs-toggles all-platforms ["sound_null"]))))

(def gui-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["gamesys_gui" "gui"])
      (libs-toggles all-platforms ["gui_null"])
      (generic-contains-toggles all-platforms :excludeSymbols ["ResourceTypeGui" "ResourceTypeGuiScript" "ComponentTypeGui"]))))

(def particle-fx-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["gamesys_particle" "particle"])
      (libs-toggles all-platforms ["particle_null"])
      (generic-contains-toggles all-platforms :excludeSymbols ["ResourceTypeParticleFX" "ComponentTypeParticleFX" "ScriptLibParticleFX"]))))

(def tilemap-setting
  (make-check-box-setting
    (generic-contains-toggles all-platforms :excludeSymbols ["ResourceTypeTileMap" "ComponentTypeTileMap" "ScriptLibTileMap"])))

(def sound-decoder-wav-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["decoder_wav"])
      (generic-contains-toggles all-platforms :excludeSymbols ["AudioDecoderWav" "ResourceTypeWav"]))))

(def sound-decoder-ogg-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["decoder_ogg" "decoder_ogg_nosimd"])
      (generic-contains-toggles all-platforms :excludeSymbols ["AudioDecoderVorbis" "ResourceTypeOgg"]))))

(def sound-decoder-opus-setting
  (make-check-box-setting
    (concat
      (libs-toggles all-platforms ["decoder_opus" "opus"])
      (generic-contains-toggles all-platforms :symbols ["AudioDecoderOpus" "ResourceTypeOpus"]))))

(def input-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["hid"])
      (libs-toggles all-platforms ["hid_null"]))))

(def liveupdate-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["liveupdate"])
      (libs-toggles all-platforms ["liveupdate_null"]))))

(def datastore-setting
  (make-check-box-setting
    (coll/into-> [(exclude-libs-toggles all-platforms ["datastore"])
                  (libs-toggles all-platforms ["datastore_null"])]
      []
      cat)))

(def types-setting
  (make-check-box-setting
    (concat
      (generic-contains-toggles all-platforms :excludeSymbols ["ScriptTypesExt"]))))

(def basis-transcoder-setting
  (make-choice-setting
    :xuastc
    (concat
      (exclude-libs-toggles all-platforms ["basis_transcoder"])
      (libs-toggles all-platforms ["basis_transcoder_xuastc"]))
    :none
    (concat
      (exclude-libs-toggles all-platforms ["graphics_transcoder_basisu" "basis_transcoder"])
      (libs-toggles all-platforms ["graphics_transcoder_null"]))
    :uastc))

(def use-android-support-lib-setting
  (make-check-box-setting
    [(boolean-toggle :armv7-android :jetifier false)
     (boolean-toggle :arm64-android :jetifier false)
     (boolean-toggle :x86_64-android :jetifier false)]))

(def ^:private box3d-backend
  (libs-toggles all-platforms ["physics_3d_box3d" "script_box3d"]))

(defn- physics-archive-toggles [lib web-libs]
  (mapv (fn [{:keys [platform] :as toggle}]
          (if-let [web-lib (get web-libs platform)]
            (contains-toggle platform :libs web-lib [lib (str lib "_nosimd")])
            toggle))
        (libs-toggles all-platforms [lib])))

(defn- stock-physics-setting [box2d-web-libs]
  ;; by default, legacy 2d and 3d are included in `physics` lib
  (let [;; must be used when excluding anything
        exclude-default (exclude-libs-toggles all-platforms ["physics"])

        ;; must use at least one of these when excluding default
        exclude-3d-legacy (exclude-libs-toggles all-platforms ["LinearMath" "BulletDynamics" "BulletCollision"])
        exclude-3d (into []
                         cat
                         [exclude-3d-legacy
                          (exclude-libs-toggles all-platforms ["script_bullet3d"])
                          (generic-contains-toggles all-platforms :excludeSymbols ["ScriptBullet3DExt"])])
        exclude-legacy-2d (exclude-libs-toggles all-platforms ["box2d_defold" "script_box2d_defold"])

        ;; must be used when excluding 2d completely:
        exclude-all-2d (generic-contains-toggles all-platforms :excludeSymbols ["ScriptBox2DExt"])

        ;; must be used when excluding all physics:
        exclude-all (libs-toggles all-platforms ["physics_null"])

        ;; can only be used when using exclude-default:
        include-legacy-2d (libs-toggles all-platforms ["physics_2d_defold"])

        include-2d-v3
        (coll/into-> [(libs-toggles all-platforms ["physics_2d"])
                      (physics-archive-toggles "box2d" box2d-web-libs)
                      (libs-toggles all-platforms ["script_box2d"])]
          [] cat)

        include-3d (libs-toggles all-platforms ["physics_3d"])]
    ;; The current signatures come first so writes include the Bullet script
    ;; exclusions. The duplicate legacy signatures keep old manifests readable.
    (make-choice-setting
      {:2d :none :3d :none}
      (concat exclude-all exclude-default exclude-3d exclude-legacy-2d exclude-all-2d)

      {:2d :none :3d :none}
      (concat exclude-all exclude-default exclude-3d-legacy exclude-legacy-2d exclude-all-2d)

      {:2d :legacy :3d :none}
      (concat exclude-default exclude-3d include-legacy-2d)

      {:2d :legacy :3d :none}
      (concat exclude-default exclude-3d-legacy include-legacy-2d)

      {:2d :v3 :3d :none}
      (concat exclude-default exclude-3d exclude-legacy-2d include-2d-v3)

      {:2d :v3 :3d :none}
      (concat exclude-default exclude-3d-legacy exclude-legacy-2d include-2d-v3)

      {:2d :none :3d :bullet}
      (concat exclude-default exclude-legacy-2d exclude-all-2d include-3d)

      {:2d :v3 :3d :bullet}
      (concat exclude-default exclude-legacy-2d include-2d-v3 include-3d)

      {:2d :legacy :3d :bullet})))

(defn- make-physics-setting [box2d-web-libs box3d-web-libs]
  (let [stock (stock-physics-setting box2d-web-libs)]
    (if (coll/empty? box3d-web-libs)
      stock
      (let [box3d
            (coll/into-> [box3d-backend
                          (physics-archive-toggles "box3d" box3d-web-libs)
                          (generic-contains-toggles all-platforms :symbols ["ScriptBox3DExt"])]
              [] cat)

            ;; Prepend Box3D to each 2D preset so it links before the 3D stubs.
            choices
            (mapv (fn [physics-2d]
                    (let [id {:2d physics-2d :3d :none}

                          [_ toggles]
                          (coll/first-where #(= id (first %)) (:choices stock))]
                      [(assoc id :3d :box3d) (into box3d toggles)]))
                  [:none :legacy :v3])]
        (assoc stock :choices (into choices (:choices stock)))))))

;; The keys contain only the two possible archive names for each web target.
(def ^:private physics-setting-for-archives (memoize make-physics-setting))

(defn- web-physics-archive [manifest platform lib]
  (let [includes?
        (fn includes? [key value]
          (get-toggle-value manifest
                            (assoc (contains-toggle platform key value)
                              :read-platforms [:common :web platform])))

        scalar (str lib "_nosimd")]
    (cond
      (includes? :libs scalar) scalar
      (includes? :linkFlags "-msimd128") lib
      ;; Stock V3 presets name "box2d" even when SIMD has not been selected.
      (and (includes? :libs lib)
           (or (includes? :libs "box3d") (includes? :libs "box3d_nosimd"))) lib
      :else scalar)))

(defn- physics-setting [manifest backend]
  (if (or (= :box3d backend) (coll/any? #(get-toggle-value manifest %) box3d-backend))
    (let [archives
          (fn archives [lib] (coll/pair-map-by identity #(web-physics-archive manifest % lib) web))]
      (physics-setting-for-archives (archives "box2d") (archives "box3d")))
    ;; Recognize a complete scalar V3 preset after switching away from Box3D.
    (let [box2d-web-libs
          (coll/into-> web {}
            (keep (fn [platform]
                    (let [has-lib?
                          #(get-toggle-value manifest (contains-toggle platform :libs %))]
                      (when (and (has-lib? "box2d_nosimd") (not (has-lib? "box2d")))
                        [platform "box2d_nosimd"])))))

          setting (physics-setting-for-archives box2d-web-libs nil)]
      (if (or (coll/empty? box2d-web-libs)
              (= :v3 (:2d (get-setting-value manifest setting))))
        setting
        (physics-setting-for-archives {} nil)))))

(defn get-physics-selection [manifest]
  (get-setting-value manifest (physics-setting manifest nil)))

(defn set-physics-selection [manifest selection]
  (set-setting-value manifest (physics-setting manifest (:3d selection)) selection))

(defn- physics-property-setter [dimension]
  (fn set-physics-property [_evaluation-context self old new]
    (when-not (g/error? old)
      (g/update-property self :manifest
                         (fn [manifest]
                           (let [selection
                                 (or (get-physics-selection manifest) {:2d :legacy :3d :bullet})]
                             (set-physics-selection manifest (assoc selection dimension new))))))))

(def image-setting
  (make-check-box-setting
    (concat
      (exclude-libs-toggles all-platforms ["image"])
      (libs-toggles all-platforms ["image_null"])
      (generic-contains-toggles all-platforms :excludeSymbols ["ScriptImageExt"]))))

(def rig-setting
  (make-choice-setting
    :none (concat (libs-toggles all-platforms ["gamesys_rig_null" "gamesys_model_null" "rig_null"]) (exclude-libs-toggles all-platforms ["gamesys_model" "gamesys_rig" "rig"]) (generic-contains-toggles all-platforms :excludeSymbols ["ScriptModelExt"]))
    :rig   (concat (libs-toggles all-platforms ["gamesys_model_null"])   (exclude-libs-toggles all-platforms ["gamesys_model"]) (generic-contains-toggles all-platforms :excludeSymbols ["ScriptModelExt"]))
    :model))

(def graphics-setting
  (let [exclude-gl-symbols [(contains-toggle :x86_64-linux :excludeSymbols "GraphicsAdapterOpenGL")
                            (contains-toggle :arm64-linux :excludeSymbols "GraphicsAdapterOpenGLES")]

        exclude-vulkan-symbols
        (generic-contains-toggles linux :excludeSymbols ["GraphicsAdapterVulkan"])

        cleanup-platforms (conj linux :linux)]
    (assoc
      (make-choice-setting
        :vulkan (coll/into-> [exclude-gl-symbols
                              (exclude-libs-toggles [:x86_64-linux] ["graphics"])
                              (exclude-libs-toggles [:arm64-linux] ["graphics_opengles"])
                              (generic-contains-toggles [:x86_64-linux] :excludeDynamicLibs ["GL" "GLU"])
                              (generic-contains-toggles [:arm64-linux] :excludeDynamicLibs ["EGL" "GLESv1_CM" "GLESv2"])] [] cat)
        :open-gl (coll/into-> [exclude-vulkan-symbols
                               (exclude-libs-toggles linux ["graphics_vulkan" "platform_vulkan"])
                               (libs-toggles linux ["platform"])
                               (generic-contains-toggles linux :excludeDynamicLibs ["vulkan" "X11-xcb"])] [] cat)
        :both)
      ;; Registration symbols also identify selections written by older editors.
      :read-choices (mapv (fn [[choice toggles]]
                            [choice (mapv #(assoc % :read-platforms [:linux (:platform %)]) toggles)])
                          [[:vulkan exclude-gl-symbols] [:open-gl exclude-vulkan-symbols]])
      :cleanup-toggles (coll/into-> [(libs-toggles cleanup-platforms ["platform_vulkan" "graphics_vulkan" "X11-xcb"])
                                     (generic-contains-toggles cleanup-platforms :symbols ["GraphicsAdapterVulkan"])
                                     (generic-contains-toggles cleanup-platforms :dynamicLibs ["vulkan"])
                                     (exclude-libs-toggles cleanup-platforms ["platform"])
                                     (exclude-libs-toggles [:arm64-linux] ["graphics"])
                                     [(contains-toggle :arm64-linux :excludeSymbols "GraphicsAdapterOpenGL")]
                                     (libs-toggles [:linux] ["platform"])
                                     (exclude-libs-toggles [:linux] ["graphics" "graphics_opengles" "graphics_vulkan" "platform_vulkan"])
                                     (generic-contains-toggles [:linux] :excludeSymbols ["GraphicsAdapterOpenGL" "GraphicsAdapterOpenGLES" "GraphicsAdapterVulkan"])
                                     (generic-contains-toggles [:linux] :excludeDynamicLibs ["GL" "GLU" "EGL" "GLESv1_CM" "GLESv2" "vulkan" "X11-xcb"])] [] cat))))

(def windows-graphics-choice-options
  [[:open-gl "OpenGL"]
   [:vulkan "Vulkan"]
   [:dx12 "DX12"]
   [:open-gl-vulkan "OpenGL & Vulkan"]
   [:open-gl-dx12 "OpenGL & DX12"]
   [:vulkan-dx12 "Vulkan & DX12"]
   [:open-gl-vulkan-dx12 "OpenGL & Vulkan & DX12"]])

(def graphics-setting-windows
  (let [vulkan
        (coll/into-> [(exclude-libs-toggles windows ["platform"])
                      (libs-toggles
                        windows
                        ["platform_vulkan" "graphics_vulkan" "vulkan"])
                      (generic-contains-toggles
                        windows :symbols ["GraphicsAdapterVulkan"])]
          []
          cat)

        ;; Clear current and legacy SDK names.
        legacy-dx12-sdk-library-toggles
        (coll/into-> windows
          []
          (mapcat
            (fn [platform]
              (mapv
                (fn [[library legacy-library]]
                  (let [library-filename (str library ".lib")
                        legacy-library-filename (str legacy-library ".lib")]
                    (contains-toggle
                      platform
                      :libs
                      library-filename
                      [library-filename library
                       legacy-library-filename legacy-library])))
                [["d3d12" "D3D12"]
                 ["dxgi" "DXGI"]
                 ["d3dcompiler" "d3dcompiler"]]))))

        legacy-dx12
        (coll/into-> [(libs-toggles windows ["graphics_dx12"])
                      legacy-dx12-sdk-library-toggles
                      (generic-contains-toggles
                        windows :symbols ["GraphicsAdapterDX12"])]
          []
          cat)

        open-gl
        (coll/into-> [(libs-toggles windows ["graphics"])
                      (generic-contains-toggles
                        windows :symbols ["GraphicsAdapterOpenGL"])]
          []
          cat)

        exclude-dx12
        (coll/into-> [(exclude-libs-toggles windows ["graphics_dx12"])
                      (generic-contains-toggles
                        windows :excludeSymbols ["GraphicsAdapterDX12"])]
          []
          cat)]
    (assoc
      ;; Match supersets before subsets. DX12 is supplied by engine defaults.
      (make-choice-setting
        :open-gl-vulkan (coll/into-> [open-gl vulkan exclude-dx12] [] cat)
        :open-gl-vulkan-dx12 (into open-gl vulkan)
        :open-gl (into open-gl exclude-dx12)
        :vulkan (into vulkan exclude-dx12)
        :open-gl-dx12 open-gl
        :vulkan-dx12 vulkan
        :dx12)
      :cleanup-toggles
      (coll/into-> [legacy-dx12
                    (exclude-libs-toggles windows ["graphics"])
                    (generic-contains-toggles
                      windows :excludeSymbols ["GraphicsAdapterOpenGL"])]
        []
        cat))))

(def open-gl-android-toggles
  (concat
    (libs-toggles android ["graphics_opengles" "platform"])
    (exclude-libs-toggles android ["platform_vulkan"])
    (generic-contains-toggles android :symbols ["GraphicsAdapterOpenGLES"])
    (generic-contains-toggles android :dynamicLibs ["EGL" "GLESv1_CM" "GLESv2"])))

;; Vulkan-only Android: graphics_vulkan + Vulkan adapter. libvulkan.so is loaded
;; dynamically at runtime, so none of the Android choices should link -lvulkan.
;; Use platform_vulkan to avoid linking the Android OpenGL ES/EGL system libs.
;; Order: :both (GLES+Vulkan), then :open-gl (GLES-only), then :vulkan (Vulkan-only).
;; Final :both is :none — empty / unspecified Android context defaults to GLES+Vulkan.
(def vulkan-android-toggles
  (concat
    (libs-toggles android ["graphics_vulkan" "platform_vulkan"])
    (exclude-libs-toggles android ["graphics_opengles" "platform"])
    (generic-contains-toggles android :symbols ["GraphicsAdapterVulkan"])
    (generic-contains-toggles android :excludeSymbols ["GraphicsAdapterOpenGLES"])
    (generic-contains-toggles android :excludeDynamicLibs ["vulkan" "EGL" "GLESv1_CM" "GLESv2"])))

(def graphics-setting-android
  (make-choice-setting
    :both (concat
            (libs-toggles android ["graphics_opengles" "graphics_vulkan" "platform"])
            (exclude-libs-toggles android ["platform_vulkan"])
            (generic-contains-toggles android :symbols ["GraphicsAdapterOpenGLES" "GraphicsAdapterVulkan"])
            (generic-contains-toggles android :excludeDynamicLibs ["vulkan"])
            (generic-contains-toggles android :dynamicLibs ["EGL" "GLESv1_CM" "GLESv2"]))
    :open-gl (concat
               open-gl-android-toggles
               (exclude-libs-toggles android ["graphics_vulkan"])
               (generic-contains-toggles android :excludeDynamicLibs ["vulkan"])
               (generic-contains-toggles android :excludeSymbols ["GraphicsAdapterVulkan"]))
    :vulkan vulkan-android-toggles
    :both))

(def apple-graphics-choice-options
  [[:open-gl "OpenGL"]
   [:metal "Metal"]
   [:vulkan "Vulkan"]
   [:open-gl-metal "OpenGL & Metal"]
   [:open-gl-vulkan "OpenGL & Vulkan"]])

;; Legacy macOS entries remain here so changing a choice can remove overrides
;; written by older editors, including libraries now supplied by engine defaults.
(def open-gl-osx-toggles
  (concat
    (libs-toggles vulkan-osx ["graphics" "platform"])
    (generic-contains-toggles vulkan-osx :symbols ["GraphicsAdapterOpenGL"])
    (generic-contains-toggles vulkan-osx :frameworks ["OpenGL"])))

(def explicit-vulkan-osx-toggles
  (concat
    (libs-toggles vulkan-osx ["graphics_vulkan" "platform_vulkan" "MoltenVK"])
    (exclude-libs-toggles vulkan-osx ["platform"])
    (generic-contains-toggles vulkan-osx :symbols ["GraphicsAdapterVulkan"])
    (generic-contains-toggles vulkan-osx :frameworks ["Metal" "IOSurface" "QuartzCore"])))

(def exclude-vulkan-osx-toggles
  (concat
    (exclude-libs-toggles vulkan-osx ["graphics_vulkan" "platform_vulkan" "MoltenVK"])
    (generic-contains-toggles vulkan-osx :excludeSymbols ["GraphicsAdapterVulkan"])))

(def metal-osx-toggles
  (concat
    (libs-toggles vulkan-osx ["graphics_metal"])
    (generic-contains-toggles vulkan-osx :engineLibs ["platform"])
    (generic-contains-toggles vulkan-osx :symbols ["GraphicsAdapterMetal"])
    (generic-contains-toggles vulkan-osx :frameworks ["Metal" "IOSurface" "QuartzCore"])))

(def exclude-metal-osx-toggles
  (concat
    (exclude-libs-toggles vulkan-osx ["graphics_metal"])
    (generic-contains-toggles vulkan-osx :excludeSymbols ["GraphicsAdapterMetal"])))

(def exclude-open-gl-osx-toggles
  (concat
    (exclude-libs-toggles vulkan-osx ["graphics"])
    (generic-contains-toggles vulkan-osx :excludeSymbols ["GraphicsAdapterOpenGL"])))

(def graphics-setting-osx
  (let [open-gl (concat
                  (libs-toggles vulkan-osx ["graphics"])
                  (generic-contains-toggles vulkan-osx :symbols ["GraphicsAdapterOpenGL"])
                  (generic-contains-toggles vulkan-osx :frameworks ["OpenGL"]))
        vulkan (concat
                 (libs-toggles vulkan-osx ["graphics_vulkan" "platform_vulkan" "MoltenVK"])
                 (exclude-libs-toggles vulkan-osx ["platform"])
                 (generic-contains-toggles vulkan-osx :symbols ["GraphicsAdapterVulkan"]))]
    (assoc
      ;; Match the combined choice first, before its subsets. Metal and its
      ;; frameworks/platform library are provided by the engine defaults.
      (make-choice-setting
        :open-gl-vulkan (concat open-gl vulkan exclude-metal-osx-toggles)
        :vulkan (concat vulkan exclude-metal-osx-toggles)
        :open-gl (concat open-gl exclude-metal-osx-toggles)
        :open-gl-metal open-gl
        :metal)
      ;; Clear both previous choices and redundant entries written by older
      ;; editors before writing the minimal overrides for the new selection.
      :cleanup-toggles (concat open-gl-osx-toggles explicit-vulkan-osx-toggles
                               metal-osx-toggles exclude-metal-osx-toggles
                               exclude-open-gl-osx-toggles exclude-vulkan-osx-toggles))))

(def open-gl-ios-toggles [])

(def explicit-vulkan-ios-toggles
  (concat
    (libs-toggles vulkan-ios ["graphics_vulkan" "MoltenVK"])
    (generic-contains-toggles vulkan-ios :symbols ["GraphicsAdapterVulkan"])
    (generic-contains-toggles vulkan-ios :frameworks ["Metal" "IOSurface" "QuartzCore"])))

(def exclude-vulkan-ios-toggles
  (concat
    (exclude-libs-toggles vulkan-ios ["graphics_vulkan" "MoltenVK"])
    (generic-contains-toggles vulkan-ios :excludeSymbols ["GraphicsAdapterVulkan"])))

(def metal-ios-toggles
  (concat
    (libs-toggles metal-ios ["graphics_metal"])
    (generic-contains-toggles metal-ios :symbols ["GraphicsAdapterMetal"])
    (generic-contains-toggles metal-ios :frameworks ["Metal" "IOSurface" "QuartzCore"])))

(def exclude-metal-ios-toggles
  (concat
    (exclude-libs-toggles metal-ios ["graphics_metal"])
    (generic-contains-toggles metal-ios :excludeSymbols ["GraphicsAdapterMetal"])))

(def exclude-open-gl-vulkan-ios-toggles
  (concat
    (exclude-libs-toggles vulkan-ios ["graphics"])
    (generic-contains-toggles vulkan-ios :excludeSymbols ["GraphicsAdapterOpenGL"])))

(def exclude-open-gl-metal-ios-toggles
  (concat
    (exclude-libs-toggles metal-ios ["graphics"])
    (generic-contains-toggles metal-ios :excludeSymbols ["GraphicsAdapterOpenGL"])))

(def graphics-setting-ios
  (make-choice-setting
    :open-gl (concat exclude-metal-ios-toggles exclude-vulkan-ios-toggles)
    :metal (concat metal-ios-toggles exclude-open-gl-metal-ios-toggles exclude-vulkan-ios-toggles)
    :vulkan (concat explicit-vulkan-ios-toggles exclude-open-gl-vulkan-ios-toggles exclude-metal-ios-toggles)
    :open-gl-metal (concat open-gl-ios-toggles metal-ios-toggles exclude-vulkan-ios-toggles)
    :open-gl-vulkan (concat open-gl-ios-toggles explicit-vulkan-ios-toggles exclude-metal-ios-toggles)
    :open-gl))

(def webgpu-toggles
  (concat
    (libs-toggles web ["graphics_webgpu"])
    (generic-contains-toggles web :symbols ["GraphicsAdapterWebGPU"])
    (generic-contains-toggles web :emscriptenLinkFlags ["USE_WEBGPU=1" "GL_WORKAROUND_SAFARI_GETCONTEXT_BUG=0"])
    (generic-contains-toggles [:wasm-web] :emscriptenLinkFlags ["ASYNCIFY=1" "ASYNCIFY_IGNORE_INDIRECT=1" "ASYNCIFY_ADD=[\"main\",\"dmEngineCreate(*)\",\"requestDeviceCallback(*)\",\"WebGPUCreateSwapchain(*)\",\"instanceRequestAdapterCallback(*)\"]"])
    (generic-contains-toggles [:wasm_pthread-web] :emscriptenLinkFlags ["ASYNCIFY=1" "ASYNCIFY_IGNORE_INDIRECT=1" "ASYNCIFY_ADD=[\"main\",\"dmEngineCreate(*)\",\"requestDeviceCallback(*)\",\"WebGPUCreateSwapchain(*)\",\"instanceRequestAdapterCallback(*)\"]" "PTHREAD_POOL_SIZE=1"])))

(def graphics-web-setting
  (make-choice-setting
    :web-gpu (concat
               webgpu-toggles
               (exclude-libs-toggles web ["graphics"])
               (generic-contains-toggles web :excludeSymbols ["GraphicsAdapterOpenGL"]))
    :both webgpu-toggles
    :web-gl))

(defn- app-manifest-key-order-pattern [manifest]
  (let [platform-pattern [[:context [;; defines
                                     :defines
                                     ;; excludes
                                     :excludeLibs
                                     :excludeJars
                                     :excludeJsLibs
                                     :excludeSymbols
                                     ;; lists
                                     :includes
                                     :symbols
                                     :libs
                                     :dynamicLibs
                                     :engineLibs
                                     :frameworks
                                     :weakFrameworks
                                     :flags
                                     :linkFlags
                                     ;; booleans
                                     :jetifier]]]]
    [[:platforms
      (mapv (fn [platform]
              (let [context
                    (get-in-guarded manifest :platforms map? platform map? :context map?)]
                ;; Extender applies replacements and appends in source order.
                (if (coll/any? #(and (keyword? %) (string/ends-with? (name %) "_replace"))
                               (coll/keys context))
                  [platform [:context]]
                  [platform platform-pattern])))
            [:arm64-ios :arm64_sim-ios
             :armv7-android :arm64-android :x86_64-android
             :arm64-osx :x86_64-osx
             :x86_64-linux :arm64-linux
             :x86_64-win32
             :wasm-web :wasm_pthread-web])]]))

(defn- migrate-windows-library-names [manifest]
  (reduce (fn [manifest platform]
            (reduce (fn [manifest key]
                      (if-let [libs (get-in-guarded manifest :platforms map? platform map? :context map? key vector?)]
                        (assoc-in manifest [:platforms platform :context key]
                                  (mapv #(get AppManifestMigration/WINDOWS_LIBRARY_NAMES % %) libs))
                        manifest))
                    manifest
                    [:excludeLibs :excludeLibs_replace :libs :libs_replace :engineLibs :engineLibs_replace]))
          manifest
          (conj windows :win32 :x86-win32)))

(defn- migrate-windows-vulkan-selection [manifest]
  (reduce
    (fn [manifest platform]
      (let [context
            (get-in-guarded manifest :platforms map? platform map? :context map?)

            enabled
            (coll/into-> [:libs :engineLibs :symbols]
              []
              (map #(get context %))
              (filter vector?)
              cat)

            excluded
            (coll/into-> [:excludeLibs :excludeSymbols]
              []
              (map #(get context %))
              (filter vector?)
              cat)]
        (if-not (AppManifestMigration/isLegacyWindowsVulkanSelection enabled excluded)
          manifest
          (-> manifest
              (update-in [:platforms platform :context :excludeLibs]
                         (fnil conj []) "graphics_dx12")
              (update-in [:platforms platform :context :excludeSymbols]
                         (fnil conj []) "GraphicsAdapterDX12")))))
    manifest
    (conj windows :win32 :x86-win32)))

(defn- migrate-mobile-library-names [manifest]
  (reduce (fn [manifest platform]
            (reduce (fn [manifest key]
                      (if-let [libs (get-in-guarded manifest :platforms map? platform map? :context map? key vector?)]
                        (assoc-in manifest [:platforms platform :context key]
                                  (mapv #(get AppManifestMigration/NATIVE_PLATFORM_LIBRARY_NAMES % %) libs))
                        manifest))
                    manifest
                    [:excludeLibs :excludeLibs_replace :libs :libs_replace :engineLibs :engineLibs_replace]))
          manifest
          (into #{:android :ios :web} cat [android ios web])))

(defn- migrate-macos-vulkan-platform [manifest]
  ;; platform_vulkan replaces the new default platform library. Keep old
  ;; explicit Vulkan manifests recognizable and link only the selected variant.
  (reduce (fn [manifest platform]
            (let [context (get-in-guarded manifest :platforms map? platform map? :context map?)
                  excluded (:excludeLibs context)
                  libraries (mapcat #(let [v (get context %)] (when (vector? v) v)) [:libs :engineLibs])]
              (if (and (or (nil? excluded) (vector? excluded))
                       (some #{"platform_vulkan"} libraries)
                       (not-any? #{"platform" "platform_vulkan"} excluded))
                (assoc-in manifest [:platforms platform :context :excludeLibs]
                          (conj (or excluded []) "platform"))
                manifest)))
          manifest
          (conj macos :osx)))

(defn- migrate-simulator-graphics [manifest]
  ;; Simulator graphics are fixed to Metal, independently of device settings.
  (let [path [:platforms :arm64_sim-ios :context]
        context (get-in manifest path)
        obsolete #{"graphics" "graphics_metal" "graphics_vulkan" "platform_vulkan" "MoltenVK"
                   "GraphicsAdapterOpenGL" "GraphicsAdapterMetal" "GraphicsAdapterVulkan"}]
    (if-not (map? context)
      manifest
      (assoc-in manifest path
                (reduce (fn [context key]
                          (if-not (vector? (get context key))
                            context
                            (update context key #(into [] (remove obsolete) %))))
                        context [:libs :engineLibs :excludeLibs :symbols :excludeSymbols])))))

;; Older 2D-only manifests exclude Bullet archives but predate its separate
;; script library and registration symbol.
(defn- migrate-bullet3d-context [context]
  (if-not (and (map? context)
               (vector? (:excludeLibs context))
               (or (nil? (:excludeSymbols context))
                   (vector? (:excludeSymbols context)))
               (= #{"LinearMath" "BulletDynamics" "BulletCollision"}
                  (into #{}
                        (keep (fn [library]
                                (when (string? library)
                                  (second (re-matches #"(?:lib)?(LinearMath|BulletDynamics|BulletCollision)(?:\.lib)?" library)))))
                        (:excludeLibs context))))
    context
    (cond-> context
      (not (contains? (set (:excludeLibs context)) "script_bullet3d"))
      (update :excludeLibs conj "script_bullet3d")

      (not (contains? (set (:excludeSymbols context)) "ScriptBullet3DExt"))
      (update :excludeSymbols (fnil conj []) "ScriptBullet3DExt"))))

(defn- migrate-bullet3d-exclusions [manifest]
  (if-not (map? manifest)
    manifest
    (cond-> manifest
      (contains? manifest :context)
      (update :context migrate-bullet3d-context)

      (map? (:platforms manifest))
      (update :platforms
              (fn [platforms]
                (reduce-kv (fn [platforms platform platform-value]
                             (if-not (and (map? platform-value)
                                          (contains? platform-value :context))
                               platforms
                               (update-in platforms [platform :context] migrate-bullet3d-context)))
                           platforms
                           platforms))))))

(defn- recording-library-name [library]
  (let [library-name (get AppManifestMigration/WINDOWS_LIBRARY_NAMES library)]
    (#{"record" "record_null" "record_script" "record_service"} library-name)))

(defn- migrate-record-context [context platform]
  ;; The null backend was removed. Explicit selections now exclude recording,
  ;; as do the legacy VPX toggle and its native-recorder migration.
  (let [excluded-libraries
        (mapv #(or (recording-library-name %) %) (:excludeLibs context))

        excluded-library-names (set excluded-libraries)
        excluded-symbols (:excludeSymbols context)
        obsolete #{"vpx" "vpx.lib" "libvpx" "libvpx.lib"}
        common-platform (or (nil? platform) (= :common platform))
        linux-platform (or common-platform (= :linux platform) (linux platform))

        desktop-platform
        (or linux-platform (desktop platform) (#{:osx :win32 :x86-win32} platform))

        included-library-names
        (coll/into-> [(:libs context) (:engineLibs context)]
          #{}
          (comp cat (keep recording-library-name)))

        excludes-recording
        (or (included-library-names "record_null")
            (and (excluded-library-names "record")
                 (or (coll/any? obsolete excluded-libraries)
                     (excluded-library-names "record_null")
                     (excluded-library-names "record_script")
                     (and (excluded-library-names "record_service")
                          (coll/any? #{"EngineRecord"} excluded-symbols)))))]
    (if-not excludes-recording
      (cond-> context
        (excluded-library-names "record_null")
        (update :excludeLibs #(coll/into-> % [] (remove (comp #{"record_null"} recording-library-name)))))
      (let [required-libraries
            (cond-> ["record" "record_script"]
              desktop-platform
              (conj "record_service")

              linux-platform
              (conj "openh264"))

            libraries
            (coll/into-> excluded-libraries [] (remove (conj obsolete "record_null")))

            required-symbols
            (cond-> ["ScriptRecord"]
              desktop-platform
              (conj "EngineRecord"))]
        (reduce (fn [context key]
                  (cond-> context
                    (get context key)
                    (update key #(coll/into-> % [] (remove recording-library-name)))))
                (assoc context
                  :excludeLibs
                  (coll/into-> required-libraries libraries (remove (set libraries)))

                  :excludeSymbols
                  (coll/into-> required-symbols
                    (or excluded-symbols [])
                    (remove (set excluded-symbols))))
                [:libs :engineLibs])))))

(defn- vorbis-context [context]
  (let [result (LinkedHashMap.)]
    (when (map? context)
      (doseq [[key value] context
              :when (keyword? key)]
        (.put result (name key) value)))
    result))

(defn- apply-vorbis-changes [context changes]
  (coll/into-> changes context
    (map (fn [[key items]] [(keyword key) (vec items)]))))

(defn- migrate-platform-filters [manifest migrate-filters]
  (let [platforms (get-in-guarded manifest :platforms map?)

        contexts
        (coll/into-> platforms {}
          (keep (fn [[platform value]]
                  (when (keyword? platform)
                    (when-let [context (get-in-guarded value :context map?)]
                      [(name platform) (vorbis-context context)])))))]
    (reduce (fn [manifest [platform filters]]
              (let [platform (keyword platform)
                    value (get platforms platform {})
                    context (get value :context {})]
                (if-not (and (map? value) (map? context))
                  manifest
                  (assoc-in manifest [:platforms platform :context]
                            (apply-vorbis-changes context filters)))))
            manifest
            (migrate-filters contexts))))

(defn- update-manifest-contexts [manifest migrate-context]
  (if-not (map? manifest)
    manifest
    (let [context-paths
          (coll/into-> (get-in-guarded manifest :platforms map?)
            [[nil [:context]]]
            (map (fn [[platform _]]
                   [platform [:platforms platform :context]])))]
      (reduce (fn [manifest [platform path]]
                (let [context (get-in manifest path)]
                  (if-not (map? context)
                    manifest
                    (assoc-in manifest path (migrate-context context platform)))))
              manifest
              context-paths))))

(defn- migrate-record-exclusions [manifest]
  (update-manifest-contexts
    manifest
    (fn [context platform]
      ;; Recording settings depend on several lists from arbitrary YAML.
      (if-not (coll/every? #(or (nil? (get context %))
                                (vector? (get context %)))
                           [:excludeLibs :excludeSymbols :libs :engineLibs])
        context
        (migrate-record-context context platform)))))

(defn- migrate-vorbis [manifest]
  (let [selects-scalar?
        (fn selects-scalar? [context]
          (AppManifestMigration/selectsScalarVorbis (vorbis-context context)))

        expand-archive-exclusions
        (not (or (selects-scalar? (:context manifest))
                 (coll/any? (comp selects-scalar? :context val)
                            (get-in-guarded manifest :platforms map?))))]
    (-> manifest
        (migrate-platform-filters #(AppManifestMigration/migrateVorbisFilters %))
        (update-manifest-contexts
          (fn [context _platform]
            (apply-vorbis-changes context
                                  (AppManifestMigration/migrateVorbisContext
                                    (vorbis-context context)
                                    expand-archive-exclusions))))
        (migrate-platform-filters #(AppManifestMigration/migrateSoundExclusions %)))))

(defn- load-app-manifest [_load-opts {self :node-id}]
  (g/expand-ec
    (fn [evaluation-context]
      (let [manifest (g/node-value self :manifest evaluation-context)]
        (when-not (g/error? manifest)
          (let [migrated-manifest
                (-> manifest
                    migrate-windows-library-names
                    migrate-windows-vulkan-selection
                    migrate-mobile-library-names
                    migrate-macos-vulkan-platform
                    migrate-simulator-graphics
                    migrate-bullet3d-exclusions
                    migrate-record-exclusions
                    migrate-vorbis)]
            (when-not (= manifest migrated-manifest)
              ;; Prevent the project loader from caching the original lines as save-data.
              (g/flag-nodes-as-migrated! evaluation-context [self])
              (g/set-property self :manifest migrated-manifest))))))))

(g/defnode AppManifestNode
  (inherits r/CodeEditorResourceNode)
  (output parsed-manifest g/Any :cached (g/fnk [lines _node-id resource]
                                          (resource-io/with-error-translation resource _node-id :manifest
                                            (yaml/with-error-translation _node-id :manifest resource
                                              (with-open [reader (data/lines-reader lines)]
                                                (yaml/load reader keyword true))))))
  (property manifest g/Any
            (dynamic visible (g/constantly false))
            (value (gu/passthrough parsed-manifest))
            (set (fn [evaluation-context self _old-value new-value]
                   (g/set-property
                     self
                     :modified-lines
                     (util/split-lines
                       (yaml/dump new-value
                                  :order-pattern (app-manifest-key-order-pattern new-value)
                                  :indent (case (g/node-value self :indent-type evaluation-context)
                                            :two-spaces 2
                                            4)))))))
  (property physics-2d g/Any
            (dynamic label (properties/label-dynamic :appmanifest :physics-2d))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :physics-2d))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:v3 "Box2D Version 3"]
                                                        [:legacy "Box2D (Legacy Defold version)"]
                                                        [:none "None"]]}))
            (value (g/fnk [manifest] (:2d (get-physics-selection manifest))))
            (set (physics-property-setter :2d)))
  (property physics-3d g/Any
            (dynamic label (properties/label-dynamic :appmanifest :physics-3d))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :physics-3d))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:bullet "Bullet"]
                                                        [:box3d "Box3D"]
                                                        [:none "None"]]}))
            (dynamic ext-edit-type
                     (g/constantly
                       {:type g/Bool
                        :to-type (fn physics-3d-enabled [backend]
                                   (some-> backend (not= :none)))
                        :set-fn (fn set-physics-3d-enabled [_evaluation-context node-id backend enabled]
                                  (g/set-property node-id :physics-3d
                                    (if enabled
                                      (if (= :box3d backend) :box3d :bullet)
                                      :none)))}))
            (value (g/fnk [manifest] (:3d (get-physics-selection manifest))))
            (set (physics-property-setter :3d)))
  (property rig+model g/Any
            (dynamic label (properties/label-dynamic :appmanifest :rig+model))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :rig+model))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:model "Rig & Model"]
                                                        [:rig "Rig only"]
                                                        [:none "None"]]}))
            (value (setting-property-getter rig-setting))
            (set (setting-property-setter rig-setting)))
  (property exclude-record g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-record))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-record))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter record-setting))
            (set (setting-property-setter record-setting)))
  (property exclude-screenshots g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-screenshots))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-screenshots))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter screenshot-setting))
            (set (setting-property-setter screenshot-setting)))
  (property profiler g/Any
            (dynamic label (properties/label-dynamic :appmanifest :profiler))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :profiler))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:debug-only "Debug Only"]
                                                        [:none "None"]
                                                        [:always "Always"]]}))
            (value (setting-property-getter profiler-setting))
            (set (setting-property-setter profiler-setting)))
  (property exclude-sound g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-sound))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-sound))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter sound-setting))
            (set (setting-property-setter sound-setting)))
  (property exclude-gui g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-gui))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-gui))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter gui-setting))
            (set (setting-property-setter gui-setting)))
  (property exclude-particle-fx g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-particle-fx))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-particle-fx))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter particle-fx-setting))
            (set (setting-property-setter particle-fx-setting)))
  (property exclude-tilemap g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-tilemap))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-tilemap))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter tilemap-setting))
            (set (setting-property-setter tilemap-setting)))
  (property exclude-sound-decoder-wav g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-sound-decoder-wav))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-sound-decoder-wav))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter sound-decoder-wav-setting))
            (set (setting-property-setter sound-decoder-wav-setting)))
  (property exclude-sound-decoder-ogg g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-sound-decoder-ogg))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-sound-decoder-ogg))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter sound-decoder-ogg-setting))
            (set (setting-property-setter sound-decoder-ogg-setting)))
  (property include-sound-decoder-opus g/Any
            (dynamic label (properties/label-dynamic :appmanifest :include-sound-decoder-opus))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :include-sound-decoder-opus))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter sound-decoder-opus-setting))
            (set (setting-property-setter sound-decoder-opus-setting)))
  (property exclude-input g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-input))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-input))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter input-setting))
            (set (setting-property-setter input-setting)))
  (property exclude-liveupdate g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-liveupdate))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-liveupdate))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter liveupdate-setting))
            (set (setting-property-setter liveupdate-setting)))
  (property exclude-datastore g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-datastore))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-datastore))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter datastore-setting))
            (set (setting-property-setter datastore-setting)))
  (property exclude-image g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-image))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-image))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter image-setting))
            (set (setting-property-setter image-setting)))
  (property exclude-types g/Any
            (dynamic label (properties/label-dynamic :appmanifest :exclude-types))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :exclude-types))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter types-setting))
            (set (setting-property-setter types-setting)))
  (property basis-transcoder g/Any
            (dynamic label (properties/label-dynamic :appmanifest :basis-transcoder))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :basis-transcoder))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:uastc "UASTC"]
                                                        [:xuastc "XUASTC"]
                                                        [:none "None"]]}))
            (value (setting-property-getter basis-transcoder-setting))
            (set (setting-property-setter basis-transcoder-setting)))
  (property use-android-support-lib g/Any
            (dynamic label (properties/label-dynamic :appmanifest :use-android-support-lib))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :use-android-support-lib))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter use-android-support-lib-setting))
            (set (setting-property-setter use-android-support-lib-setting)))
  (property graphics g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:both "OpenGL & Vulkan"]
                                                        [:open-gl "OpenGL"]
                                                        [:vulkan "Vulkan"]]}))
            (value (setting-property-getter graphics-setting))
            (set (setting-property-setter graphics-setting)))
  (property graphics-windows g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics-windows))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics-windows))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options windows-graphics-choice-options}))
            (value (setting-property-getter graphics-setting-windows))
            (set (setting-property-setter graphics-setting-windows)))
  (property graphics-osx g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics-osx))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics-osx))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options apple-graphics-choice-options}))
            (value (setting-property-getter graphics-setting-osx))
            (set (setting-property-setter graphics-setting-osx)))
  (property graphics-ios g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics-ios))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics-ios))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options apple-graphics-choice-options}))
            (value (setting-property-getter graphics-setting-ios))
            (set (setting-property-setter graphics-setting-ios)))
  (property graphics-android g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics-android))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics-android))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:both "OpenGL+Vulkan"]
                                                        [:open-gl "OpenGL"]
                                                        [:vulkan "Vulkan"]]}))
            (value (setting-property-getter graphics-setting-android))
            (set (setting-property-setter graphics-setting-android)))
  (property graphics-web g/Any
            (dynamic label (properties/label-dynamic :appmanifest :graphics-web))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :graphics-web))
            (dynamic edit-type (g/constantly {:type :choicebox
                                              :options [[:web-gl "WebGL"]
                                                        [:web-gpu "WebGPU"]
                                                        [:both "WebGL & WebGPU"]]}))
            (value (setting-property-getter graphics-web-setting))
            (set (setting-property-setter graphics-web-setting)))
  (property use-font-layout g/Any
            (dynamic label (properties/label-dynamic :appmanifest :use-font-layout))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :use-font-layout))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (setting-property-getter font-setting))
            (set (setting-property-setter font-setting)))
  (property use-rich-text g/Any
            (dynamic label (properties/label-dynamic :appmanifest :use-rich-text))
            (dynamic tooltip (properties/tooltip-dynamic :appmanifest :use-rich-text))
            (dynamic edit-type (g/constantly {:type g/Bool}))
            (value (g/fnk [manifest]
                     (some-> (get-setting-value manifest rich-text-setting) not)))
            (set (setting-property-updater rich-text-setting (fn [_ enabled]
                                                               (not enabled))))))

(defn register-resource-types [workspace]
  (r/register-code-resource-type
    workspace
    :ext "appmanifest"
    :language "yaml"
    :label (localization/message "resource.type.appmanifest")
    :icon "icons/32/Icons_05-Project-info.png"
    :category (localization/message "resource.category.project_settings")
    :node-type AppManifestNode
    :view-types [:code :default]
    :view-opts {:code {:use-custom-editor false}}
    :additional-load-fn load-app-manifest
    :lazy-loaded false))
