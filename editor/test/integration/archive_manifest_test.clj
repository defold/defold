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

(ns integration.archive-manifest-test
  (:require [cljfx.api :as fx]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer [deftest is use-fixtures]]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.archive-manifest :as manifest]
            [editor.archive-manifest-view :as manifest-view]
            [editor.build :as build]
            [editor.code.view :as code-view]
            [editor.defold-project :as project]
            [editor.disk :as disk]
            [editor.editor-tab :as editor-tab]
            [editor.fs :as fs]
            [editor.graph-util :as gu]
            [editor.live-update-settings :as live-update-settings]
            [editor.localization :as localization]
            [editor.outline :as outline]
            [editor.progress :as progress]
            [editor.properties :as properties]
            [editor.properties-view :as properties-view]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.java :as java]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.defonce :as defonce])
  (:import [com.dynamo.bob ClassLoaderResourceScanner CompileExceptionError Platform Progress Project TaskResult]
           [com.dynamo.bob.archive.packages PackageArtifacts PackageBuilder PackageResolver$Diagnostic PackageResolver$Package PackageResolver$Plan PackageResolver$Problem$MissingDependency PackageResolver$Severity]
           [com.dynamo.bob.fs DefaultFileSystem]
           [com.dynamo.bob.pipeline.graph BuildGraph]
           [com.dynamo.liveupdate.proto LiveUpdateManifest$ManifestDesc]
           [java.net URI]
           [java.nio.charset StandardCharsets]
           [java.util UUID]
           [java.util.zip ZipEntry ZipOutputStream]
           [javafx.animation AnimationTimer PauseTransition]
           [javafx.event Event]
           [javafx.scene Parent Scene]
           [javafx.scene.control Button Label MenuItem ScrollPane SplitPane Tab TabPane TextField TreeItem TreeTableCell TreeTableColumn TreeTableView]
           [javafx.scene.input Clipboard]
           [javafx.scene.layout Pane]
           [javafx.stage Stage]
           [javafx.util Duration]
           [javax.tools ToolProvider]))

(set! *warn-on-reflection* true)

(defn- with-editor-window [run-tests!]
  (let [^Stage stage (ui/run-now
                       (let [scene (Scene. (ui/load-fxml "editor.fxml") 1100.0 700.0)]
                         (ui/user-data! scene :localization test-util/localization)
                         (let [stage (doto (Stage.) (.setScene scene))]
                           (.applyCss (.getRoot scene))
                           stage)))]
    (binding [ui/*main-stage* (atom stage)]
      (try
        (run-tests!)
        (finally
          (ui/run-now (.close stage)))))))

(use-fixtures :once with-editor-window)

(defn- await-ui! [ready?]
  ;; Keep the scratch project's dynamic bindings on the JavaFX thread while
  ;; real view timers and completion callbacks run. The deadline covers UI work
  ;; as well as background builds; no test advances the production clock.
  (let [key (Object.)
        timeout-error (ex-info "Timed out waiting for editor completion" {})
        completed (volatile! false)
        finish! (fn [value]
                  (when-not @completed
                    (vreset! completed true)
                    (ui/run-later (javafx.application.Platform/exitNestedEventLoop key value))))
        timer (proxy [AnimationTimer] []
                (handle [_]
                  (try
                    (when-let [value (ready?)]
                      (finish! value))
                    (catch Throwable error
                      (finish! error)))))
        timeout (doto (PauseTransition. (Duration/seconds 30))
                  (.setOnFinished (ui/event-handler _
                                    (finish! timeout-error))))]
    (try
      (.start timer)
      (.play timeout)
      (let [value (javafx.application.Platform/enterNestedEventLoop key)]
        (if (instance? Throwable value)
          (throw value)
          value))
      (finally
        (.stop timer)
        (.stop timeout)))))

(defn- open-manifest-view! [project app-view path preferences]
  (let [workspace (project/workspace project)
        scene (.getScene (ui/main-stage))
        split ^SplitPane (.lookup (.getRoot scene) "#editor-tabs-split")]
    (when (.isEmpty (.getItems split))
      (.add (.getItems split) (TabPane.)))
    (g/transact
      {:undoable false}
      (concat
        (manifest-view/register-view-types workspace)
        (code-view/register-view-types workspace)
        (g/set-property app-view :stage (ui/main-stage))
        (g/set-property app-view :scene scene)
        (g/set-property app-view :editor-tabs-split split)
        (g/set-property app-view :localization test-util/localization)))
    (g/transact (manifest/register-resource-types workspace))
    (ui/context! (.getRoot scene) :global
                 {:app-view app-view :workspace workspace :project project
                  :prefs preferences :localization test-util/localization} nil)
    (is (true? (app-view/open-resource! app-view preferences test-util/localization project
                                        (workspace/find-resource workspace path))))
    (.applyCss (.getRoot scene))
    (.layout (.getRoot scene))
    (let [tab (.getSelectedItem (.getSelectionModel ^TabPane (first (.getItems split))))
          view (editor-tab/view-node-id tab)]
      {:tab tab :view view :parent (.getContent ^Tab tab)
       :preferences preferences :state (g/user-data view :preview-state)})))

(defn- close-manifest-view! [{:keys [^Tab tab view state]}]
  (let [job (:job @state)]
    (Event/fireEvent tab (Event. Tab/CLOSED_EVENT))
    (.remove (.getTabs (.getTabPane tab)) tab)
    (await-ui! #(nil? (g/node-by-id view)))
    (when job (is (future-done? job)))
    (is (= {} @state))))

(defn- await-preview! [state previous]
  (await-ui!
    (fn []
      (let [{:keys [job result error]} @state]
        (when error (throw error))
        (when (and (nil? job) result (not (identical? result previous)))
          (:compiled result))))))

(defn- await-diagnostics! [node]
  (await-ui! #(= (g/node-value node :selection-inputs)
                 (:inputs (g/node-value node :matched-diagnostics)))))

(defn- resource-table
  ^TreeTableView [^Pane parent]
  (.lookup parent "#liveupdate-resources"))

(defn- resource-cell
  ^TreeTableCell [^TreeTableView table path]
  (let [^Parent root (.. table getScene getRoot)]
    (.applyCss root)
    (.layout root))
  (coll/some (fn [^TreeTableCell cell]
               (when (= path (.getText cell))
                 cell))
             (.lookupAll table ".tree-table-cell")))

(defn- source-button
  ^Button [table path]
  (some-> (resource-cell table path) .getGraphic))

(defn- table-tree [^TreeTableView table]
  (letfn [(children [^TreeItem item]
            (mapv (fn [^TreeItem child] [(:path (.getValue child)) (children child)])
                  (.getChildren item)))]
    (children (.getRoot table))))

(defn- table-rows [^TreeTableView table]
  (coll/into-> [(.getRoot table)] []
    (coll/tree-xf (constantly true) #(.getChildren ^TreeItem %))
    (keep #(.getValue ^TreeItem %))))

(defonce/record OutlineIterator [root-node path]
  outline/ItemIterator
  (value [_]
    (reduce #(nth (:children %1) %2) (g/node-value root-node :node-outline) path))
  (parent [_]
    (when (coll/not-empty path)
      (OutlineIterator. root-node (pop path)))))

(defn- with-manifest-view! [project app-view path f]
  (ui/run-now
    (let [preferences (test-util/make-test-prefs)
          view (open-manifest-view! project app-view path preferences)]
      (try
        (let [compiled (await-preview! (:state view) nil)]
          (await-ui! #(when-let [table (resource-table (:parent view))]
                        (= (.base ^PackageResolver$Plan (:plan compiled))
                           (coll/into-> (table-rows table) #{} (map :path))))))
        (f view)
        (finally
          (close-manifest-view! view)
          ;; A cancelled future can report done while its worker is unwinding.
          (when (pos? (g/evaluation-context-count))
            (await-ui! #(zero? (g/evaluation-context-count)))))))))

(defn- build-bob-plan!
  ^PackageResolver$Plan [project contents manifest-path]
  (let [workspace (project/workspace project)
        generated-paths (PackageArtifacts/generatedPaths (.toPath (workspace/project-directory workspace)))]
    (test-util/with-temp-dir! snapshot
      (doseq [[path source] (g/node-value workspace :resource-map)
              :when (and (= :file (resource/source-type source))
                         (not (.startsWith ^String path "/builtins/"))
                         (not (PackageArtifacts/isGeneratedPath path generated-paths)))]
        (let [destination (io/file snapshot (subs path 1))]
          (fs/create-parent-directories! destination)
          (if-let [content (get contents path)]
            (spit destination content :encoding "UTF-8")
            (with-open [input (io/input-stream source)]
              (io/copy input destination)))))
      (spit (io/file snapshot "game.project")
            (str "\n[archive]\nmanifest = " manifest-path "\n\n[liveupdate]\nsettings =\n")
            :append true)
      (with-open [bob (Project. java/class-loader (DefaultFileSystem.) (str snapshot) "build")]
        (doseq [[key value] {"platform" (.getPair (Platform/getHostPlatform))
                             "variant" "debug"
                             "all-packages" "true"}]
          (.setOption bob key value))
        (.mount bob (ClassLoaderResourceScanner.) [])
        (doseq [^TaskResult result (.build bob (Progress/discarding) (into-array String ["build"]))]
          (when-not (.isOk result)
            (throw (CompileExceptionError. (.input (.getTask result) 0) (.getLineNumber result)
                                           (.getMessage result) (.getException result)))))
        (let [graph (BuildGraph/load bob)]
          (.resolve (PackageBuilder. bob) bob graph (.graph graph bob)))))))

;; Archive Manifest selects manifests independently of the legacy Live Update
;; Settings picker and preserves the resource path when saving.
(deftest archive-manifest-setting
  (test-util/with-scratch-project "test/resources/live_update_packages_project"
    (let [node (project/get-resource-node project "/game.project")
          fields (coll/into-> (:sections (g/node-value node :form-data)) {}
                   (mapcat :fields)
                   (map (juxt :path identity)))
          setting-path ["archive" "manifest"]
          manifest (workspace/find-resource workspace "/liveupdate.archivemanifest")]
      (is (= "archivemanifest" (:filter (get fields setting-path))))
      (is (= "settings" (:filter (get fields ["liveupdate" "settings"]))))
      (test-util/set-setting! node setting-path nil)
      (is (nil? (get (project/settings project) setting-path)))
      (test-util/set-setting! node setting-path manifest)
      (is (= manifest (get (project/settings project) setting-path)))
      (is (= "/liveupdate.archivemanifest" (:value (coll/first-where #(= setting-path (:path %)) (g/node-value node :save-value)))))
      (is (= "/liveupdate.settings" (live-update-settings/get-live-update-settings-path project))))))

;; Package/rule edits must use graph history and preserve the authoring format
;; on reload.
(deftest authoring-and-history
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          original (g/node-value node :save-value)
          [levels copy] (g/node-value node :packages)
          package-node (:node-id levels)
          [episode data] (:rules levels)]
      (is (= "folder" (get-in copy [:value :container-preset])))
      (is (:read-only (first (:children (g/node-value node :node-outline)))))
      (is (= #{"/episode.collection" "/extra.json"} (g/node-value node :selected-paths)))
      (test-util/handler-run :edit.reorder-up
                             [{:name :workbench :env {:selection [(:node-id data)]}}] nil)
      (is (= ["Data" "Episode"] (mapv :name (get-in (g/node-value node :save-value) [:packages 0 :rules]))))
      (g/undo! :undo/global)
      (is (= original (g/node-value node :save-value)))
      (g/redo! :undo/global)
      (g/transact (g/set-property package-node :id "renamed"))
      (is (= "renamed" (get-in (g/node-value node :save-value) [:packages 1 :rules 0 :package])))
      (is (= "+ Package: renamed"
             (@test-util/localization (:label (g/node-value (get-in copy [:rules 0 :node-id]) :node-outline)))))
      (test-util/prop! package-node :container-preset "folder")
      (is (= "folder" (get-in (g/node-value node :save-value) [:packages 0 :container-preset])))
      (g/transact (g/set-property (:node-id episode) :no-match :error))
      (is (= :error (get-in (g/node-value node :save-value) [:packages 0 :rules 1 :no-match])))
      (let [value (g/node-value node :save-value)
            text (resource-node/save-data-content (g/node-value node :save-data))]
        (is (= value (protobuf/read-map-without-defaults LiveUpdateManifest$ManifestDesc (java.io.StringReader. text))))
        (test-util/make-resource! workspace "/reloaded.archivemanifest" value)
        (workspace/resource-sync! workspace)
        (is (= value (g/node-value (project/get-resource-node project "/reloaded.archivemanifest") :save-value)))))))

;; New manifests group compression types without exposing manifest properties
;; or package commands when the display-only heading is selected.
(deftest archive-compression-outline
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/new.archivemanifest")
    (workspace/resource-sync! workspace)
    (let [node (test-util/open-tab! project app-view "/new.archivemanifest")
          compression-types (get-in (g/node-value node :node-outline) [:children 1])
          [container file] (:children compression-types)
          selection (outline/selection-id (outline/selection-path [node] compression-types))]
      (is (= "Compression Types" (@test-util/localization (:label compression-types))))
      (is (= ["Container" "File"] (mapv #(@test-util/localization (:label %)) [container file])))
      (is (= ["Zip" "Folder"] (mapv :label (:children container))))
      (is (= ["None" "LZ4 hc9"] (mapv :label (:children file))))
      (is (:read-only compression-types))
      (g/transact (app-view/select app-view node [selection]))
      (is (= {} (get-in (g/node-value project :selected-node-properties-by-resource-node) [node 0 :properties])))
      (is (not (test-util/handler-enabled? :edit.add-embedded-component
                                           [{:name :workbench :env {:selection [selection] :app-view app-view}}] nil)))
      (is (coll/empty? (g/node-value node :diagnostics))))))

;; Preset creation, selection, rename, validation and deletion use ordinary
;; outline/property transactions, including undo and protobuf save/reload.
(deftest archive-file-compression-presets
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (test-util/open-tab! project app-view "/packages.archivemanifest")
          base (get-in (g/node-value node :node-outline) [:children 0 :node-id])
          group (get-in (g/node-value node :node-outline) [:children 1 :children 1 :node-id])
          package (:node-id (first (g/node-value node :packages)))
          contexts [{:name :workbench :env {:selection [group] :app-view app-view}}]]
      (is (= "" (g/node-value base :file-compression-preset)))
      (is (test-util/handler-enabled? :edit.add-embedded-component contexts nil))
      (test-util/handler-run :edit.add-embedded-component contexts nil)
      (let [preset (:node-id (first (g/node-value node :file-presets)))
            property (fn [node-id key] (get-in (properties/coalesce [(g/node-value node-id :_properties)]) [:properties key]))]
        (is (= [{:name "preset"}] (:file-compression-presets (g/node-value node :save-value))))
        (is (= [preset] (get (g/node-value project :selected-node-ids-by-resource-node) node)))
        (is (= ["" "preset"] (mapv first (get-in (property package :file-compression-preset) [:edit-type :options]))))
        (test-util/prop! base :file-compression-preset "preset")
        (test-util/prop! package :file-compression-preset "preset")
        (ui/run-now
          (let [control (:desc (properties-view/make-control-view (property preset :lz4-level) {} @test-util/localization))]
            (is (= (vec (range 1 13)) (:items control)))
            ((:on-value-changed control) 12)))
        (test-util/prop! preset :id "small")
        (is (= "small" (:base-file-compression-preset (g/node-value node :save-value))))
        (is (= "small" (get-in (g/node-value node :save-value) [:packages 0 :file-compression-preset])))
        (g/undo! :undo/global)
        (is (= "preset" (g/node-value package :file-compression-preset)))
        (g/redo! :undo/global)
        (test-util/prop! preset :id "")
        (is (= "small" (g/node-value package :file-compression-preset)))
        (is (= :fatal (:severity (properties/validation-message (property preset :id)))))
        (let [message (g/error-message (test-util/prop-error preset :id))]
          (is (localization/message-pattern? message))
          (is (= "A compression preset name is required" (test-util/localization message))))
        (g/undo! :undo/global)
        (test-util/prop! preset :lz4-level 13)
        (is (= :fatal (:severity (properties/validation-message (property preset :lz4-level)))))
        (let [message (g/error-message (test-util/prop-error preset :lz4-level))]
          (is (localization/message-pattern? message))
          (is (= "LZ4 compression level must be between 1 and 12" (test-util/localization message))))
        (is (= ["Compression preset 'small': LZ4 compression level must be between 1 and 12"]
               (mapv (comp test-util/localization manifest/diagnostic-message) (g/node-value node :diagnostics))))
        (is (:outline-error? (g/node-value preset :node-outline)))
        (test-util/prop! preset :lz4-level 12)
        (test-util/prop! preset :file-compression :none)
        (is (not (contains? (:properties (properties/coalesce [(g/node-value preset :_properties)])) :lz4-level)))
        (let [value (g/node-value node :save-value)]
          (is (= [{:name "small" :file-compression :none :lz4-level 12}] (:file-compression-presets value)))
          (test-util/make-resource! workspace "/compression.archivemanifest" value)
          (workspace/resource-sync! workspace)
          (is (= value (g/node-value (project/get-resource-node project "/compression.archivemanifest") :save-value))))
        (g/transact (g/delete-node preset))
        (is (:outline-error? (g/node-value base :node-outline)))
        (is (:outline-error? (g/node-value package :node-outline)))
        (is (= :fatal (:severity (properties/validation-message (property base :file-compression-preset)))))
        (is (= :fatal (:severity (properties/validation-message (property package :file-compression-preset)))))
        (g/undo! :undo/global)
        (is (nil? (properties/validation-message (property package :file-compression-preset))))))))

;; Container presets have their own selection, settings and name scope; edits
;; never rename or invalidate Base's independently selected file preset.
(deftest archive-container-presets
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (test-util/open-tab! project app-view "/packages.archivemanifest")
          base (get-in (g/node-value node :node-outline) [:children 0 :node-id])
          package (:node-id (first (g/node-value node :packages)))
          property (fn [node-id key] (get-in (properties/coalesce [(g/node-value node-id :_properties)]) [:properties key]))]
      (doseq [index [1 0]]
        (test-util/handler-run :edit.add-embedded-component
                               [{:name :workbench :env {:selection [(get-in (g/node-value node :node-outline) [:children 1 :children index :node-id])]
                                                        :app-view app-view}}] nil))
      (let [file (:node-id (first (g/node-value node :file-presets)))
            container (:node-id (last (g/node-value node :container-presets)))]
        (test-util/prop! base :file-compression-preset "preset")
        (test-util/prop! package :file-compression-preset "preset")
        (test-util/prop! package :container-preset "preset")
        (is (nil? (property base :container-preset)))
        (is (nil? (property file :zip-level)))
        (is (nil? (property container :lz4-level)))
        (is (= "Type" (@test-util/localization (:label (property container :provider)))))
        (is (= [:zip :folder :custom] (mapv first (get-in (property container :provider) [:edit-type :options]))))
        (is (nil? (property container :custom-provider)))
        (test-util/prop! container :zip-level 10)
        (is (= :fatal (:severity (properties/validation-message (property container :zip-level)))))
        (let [message (g/error-message (test-util/prop-error container :zip-level))]
          (is (localization/message-pattern? message))
          (is (= "ZIP compression level must be between -1 and 9" (test-util/localization message))))
        (is (:outline-error? (g/node-value container :node-outline)))
        (ui/run-now
          (let [control (:desc (properties-view/make-control-view (property container :zip-level) {} @test-util/localization))]
            (is (= (vec (range -1 10)) (:items control)))
            (is (= 10 (:value control)))
            ((:on-value-changed control) 9)))
        (test-util/prop! container :id "packed")
        (is (= "packed" (g/node-value package :container-preset)))
        (is (= "preset" (g/node-value package :file-compression-preset)))
        (is (= "preset" (g/node-value base :file-compression-preset)))
        (g/undo! :undo/global)
        (is (= "preset" (g/node-value package :container-preset)))
        (g/redo! :undo/global)
        (test-util/prop! container :provider :custom)
        (is (g/error-fatal? (test-util/prop-error container :custom-provider)))
        (properties/set-values! (property container :custom-provider) ["manifest-test"])
        (is (nil? (test-util/prop-error container :custom-provider)))
        (is (= "manifest-test" (get-in (g/node-value node :save-value) [:container-presets 1 :provider])))
        (test-util/prop! container :zip-level 10)
        (properties/set-values! (property container :custom-provider) ["zip"])
        (is (= :zip (g/node-value container :provider)))
        (is (nil? (property container :custom-provider)))
        (is (= :fatal (:severity (properties/validation-message (property container :zip-level)))))
        (properties/set-values! (property container :zip-level) [9])
        (test-util/prop! container :provider :custom)
        (is (= "" (g/node-value container :custom-provider)))
        (properties/set-values! (property container :custom-provider) ["folder"])
        (is (= :folder (g/node-value container :provider)))
        (is (nil? (property container :custom-provider)))
        (is (nil? (property container :zip-level)))
        (let [value (g/node-value node :save-value)]
          (is (= [{:name "folder" :provider "folder"} {:name "packed" :provider "folder" :zip-level 9}]
                 (:container-presets value)))
          (is (= [{:name "preset"}] (:file-compression-presets value)))
          (test-util/make-resource! workspace "/containers.archivemanifest" value)
          (workspace/resource-sync! workspace)
          (is (= value (g/node-value (project/get-resource-node project "/containers.archivemanifest") :save-value))))
        (g/transact (g/delete-node container))
        (is (:outline-error? (g/node-value package :node-outline)))
        (is (= :fatal (:severity (properties/validation-message (property package :container-preset)))))
        (is (nil? (properties/validation-message (property base :file-compression-preset))))
        (g/undo! :undo/global)
        (is (nil? (properties/validation-message (property package :container-preset))))))))

;; Correcting duplicate names in either compression group must preserve
;; Base and package selections.
(deftest preset-rename-name-conflicts
  (doseq [presets-output [:container-presets :file-presets]]
    (test-util/with-scratch-project "test/resources/live_update_project"
      (test-util/make-resource! workspace "/presets.archivemanifest"
                                {:base-file-compression-preset "a"
                                 :container-presets [{:name "a"} {:name "b" :provider "folder"}]
                                 :file-compression-presets [{:name "a"} {:name "b" :file-compression :none}]
                                 :packages [{:name "one" :container-preset "a" :file-compression-preset "a"}
                                            {:name "two" :container-preset "b" :file-compression-preset "b"}]})
      (workspace/resource-sync! workspace)
      (let [node (project/get-resource-node project "/presets.archivemanifest")
            original (g/node-value node :save-value)
            preset (get-in (g/node-value node presets-output) [1 :node-id])]
        (test-util/prop! preset :id "a")
        (is (coll/not-empty (g/node-value node :diagnostics)))
        (let [message (g/error-message (test-util/prop-error preset :id))]
          (is (localization/message-pattern? message))
          (is (= (if (= :container-presets presets-output)
                   "Duplicate container preset: a"
                   "Duplicate compression preset: a")
                 (test-util/localization message))))
        (is (= (:packages original) (:packages (g/node-value node :save-value))))
        (test-util/prop! preset :id "b")
        (is (= original (g/node-value node :save-value)))
        (is (coll/empty? (g/node-value node :diagnostics)))
        (g/undo! :undo/global)
        (is (= (:packages original) (:packages (g/node-value node :save-value))))
        (g/redo! :undo/global)
        (is (= original (g/node-value node :save-value)))))))

;; Output directories preserve authored variables through property edits, undo
;; and reload. Previews resolve unsaved values against the real project without
;; creating output folders.
(deftest output-directory-property
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          root (workspace/project-directory workspace)
          original (g/node-value node :save-value)
          property #(get-in (properties/coalesce [(g/node-value node :_properties)]) [:properties :output-directory])]
      (is (= "build/packages" (g/node-value node :output-directory)))
      (ui/run-now
        (let [description (properties-view/make-control-view (property) {} @test-util/localization)
              change! (get-in description [:children 0 :on-value-changed])]
          (change! "${HOME}/liveupdate/packages")
          (is (= "${HOME}/liveupdate/packages" (:output-directory (g/node-value node :save-value))))
          (is (= (.toPath (io/file (System/getenv "HOME") "liveupdate/packages")) (g/node-value node :resolved-output-directory)))
          (g/undo! :undo/global)
          (is (= original (g/node-value node :save-value)))
          (g/redo! :undo/global)
          (doseq [literal ["exports/$HOME" "exports/%HOME%" "exports/${DEFOLD_TEST_UNDEFINED_PACKAGE_OUTPUT}"]]
            (let [directory->value (get-in (property) [:edit-type :directory->value])]
              (properties/set-values! (property) [(directory->value literal)])
              (is (= (.toPath (io/file root literal)) (g/node-value node :resolved-output-directory)))))
          (change! "${DEFOLD_TEST_UNDEFINED_PACKAGE_OUTPUT}")
          (is (= :fatal (:severity (properties/validation-message (property)))))
          (change! "exported packages")))
      (is (not (.exists (io/file root "exported packages"))))
      (test-util/make-resource! workspace "/reloaded.archivemanifest" (g/node-value node :save-value))
      (workspace/resource-sync! workspace)
      (is (= "exported packages" (g/node-value (project/get-resource-node project "/reloaded.archivemanifest") :output-directory))))))

;; Export-directory edits update the saved path without invalidating manifest
;; validation, inventory matching, or the outline.
(deftest output-directory-edit-preserves-validation
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [manifest (project/get-resource-node project "/packages.archivemanifest")
          labels [:package-references
                  :container-preset-errors
                  :file-preset-errors
                  :selection
                  :diagnostics
                  :node-outline]]
      (doseq [label labels]
        (g/node-value manifest label))
      (test-util/prop! manifest :output-directory "export")
      (let [evaluated (atom #{})

            trace-manifest
            (fn trace-manifest [event node type label]
              (when (and (= :begin event)
                         (= :output type)
                         (= node manifest))
                (swap! evaluated conj label)))]
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:tracer trace-manifest})]
          (is (= "export" (:output-directory (g/node-value manifest :save-value evaluation-context))))
          (doseq [label labels]
            (g/node-value manifest label evaluation-context))
          (is (= #{} (coll/into-> labels #{} (filter @evaluated)))))))))

;; Unused and unavailable provider settings survive form edits and reload, so
;; changing providers does not silently erase authored configuration.
(deftest preserve-provider-settings
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/provider-settings.archivemanifest"
                              {:container-presets [{:name "custom" :provider "unavailable"} {:name "folder" :provider "folder"}]
                               :packages [{:name "custom" :container-preset "custom"}]
                               :providers [{:provider "another-provider" :properties [{:name "quality" :value "4"}]}
                                           {:provider "unavailable" :properties [{:name "format" :value "a"}]}]})
    (workspace/resource-sync! workspace)
    (let [node (project/get-resource-node project "/provider-settings.archivemanifest")
          package (:node-id (first (g/node-value node :packages)))
          property #(get-in (properties/coalesce [(g/node-value node :_properties)]) [:properties :live-update-provider.unavailable/format])]
      (is (= ["a"] (properties/values (property))))
      (properties/set-values! (property) ["b"])
      (is (= "4" (get-in (g/node-value node :save-value) [:providers 0 :properties 0 :value])))
      (is (= "b" (get-in (g/node-value node :save-value) [:providers 1 :properties 0 :value])))
      (g/transact (g/set-property package :container-preset "folder"))
      (is (nil? (property)))
      (g/transact (g/set-property package :container-preset "custom"))
      (is (= ["b"] (properties/values (property))))
      (test-util/make-resource! workspace "/provider-reloaded.archivemanifest" (g/node-value node :save-value))
      (workspace/resource-sync! workspace)
      (is (= (g/node-value node :save-value) (g/node-value (project/get-resource-node project "/provider-reloaded.archivemanifest") :save-value))))))

;; A newly opened manifest sees providers added while no manifest was present.
;; Unsaved settings preserve the text of numeric choices that parse to the same
;; number, as well as unrestricted numeric values.
(deftest custom-provider-properties
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [root (workspace/project-directory workspace)
          suffix (string/replace (str (UUID/randomUUID)) "-" "")
          provider-id (str "manifest-test-" suffix)
          class-name (str "ManifestTestProvider" suffix)
          source (io/file root "build" (str class-name ".java"))
          classes (io/file root "build/provider-test-classes")
          jar (workspace/file-resource workspace "/provider/plugins/share/provider.jar")
          class-path (str "com/defold/extension/pipeline/" class-name ".class")
          path "/provider.ARCHIVEMANIFEST"]
      (fs/delete-file! (io/file root "packages.archivemanifest"))
      (workspace/resource-sync! workspace)
      (fs/create-directories! classes)
      (spit source (-> (slurp "test/resources/live_update_provider/ManifestTestProvider.java")
                       (string/replace "ManifestTestProvider" class-name)
                       (string/replace "manifest-test" provider-id)))
      (is (zero? (.run (ToolProvider/getSystemJavaCompiler) nil nil nil
                       (into-array String ["-classpath" (System/getProperty "java.class.path") "-d" (str classes)
                                           (str source)]))))
      (io/make-parents (io/file jar))
      (spit (workspace/file-resource workspace "/provider/ext.manifest") "name: ManifestTestProvider\n")
      (with-open [output (ZipOutputStream. (io/output-stream jar))]
        (doseq [path ["com/" "com/defold/" "com/defold/extension/" "com/defold/extension/pipeline/" class-path]]
          (.putNextEntry output (ZipEntry. ^String path))
          (when (= class-path path)
            (io/copy (io/file classes path) output))
          (.closeEntry output)))
      (ui/run-now (workspace/resource-sync! workspace))
      (test-util/make-resource! workspace path
                                {:container-presets [{:name "custom" :provider provider-id}]
                                 :packages [{:name "custom" :container-preset "custom"
                                             :rules [{:name "Data" :path "/extra[.]json"}]}]})
      (let [node (ui/run-now
                   (workspace/resource-sync! workspace)
                   (test-util/resource-node project path))
            property (fn property [id]
                       (get-in (properties/coalesce [(g/node-value node :_properties)])
                               [:properties (keyword (str "live-update-provider." provider-id) id)]))]
        (ui/run-now (await-ui! #(property "extension")))
        (is (= "build/packages" (get-in (g/node-value node :_properties) [:properties :output-directory :value])))
        (is (= ["custom"] (properties/values (property "extension"))))
        (is (= ["2"] (properties/values (property "quality"))))
        (is (= [1.0] (properties/values (property "scale"))))
        (doseq [[id value] [["extension" "alternate"] ["quality" 7] ["scale" 0.5]]]
          (properties/set-values! (property id) [value]))
        (is (= [{:provider provider-id
                 :properties [{:name "extension" :value "alternate"}
                              {:name "quality" :value "7"}
                              {:name "scale" :value "0.5"}]}]
               (:providers (g/node-value node :save-value))))
        (doseq [text ["3000000000" "-3000000000"]]
          (let [description (properties-view/make-control-view (property "quality") {} @test-util/localization)]
            ((:on-value-changed description) ((:to-value description) text))
            (is (nil? (properties/validation-message (property "quality"))))
            (is (= text (get-in (g/node-value node :save-value) [:providers 0 :properties 1 :value])))))
        (is (= ["1"] (properties/values (property "ratio"))))
        (doseq [[index choice] [[2 "2"] [1 "1.0"] [0 "1"]]]
          (let [description (properties-view/make-control-view (property "ratio") {} @test-util/localization)
                options (get-in description [:desc :items])
                change! (get-in description [:desc :on-value-changed])]
            (is (= ["1" "1.0" "2"] options))
            (change! (nth options index))
            (is (nil? (properties/validation-message (property "ratio"))))
            (is (= choice (get-in (g/node-value node :save-value) [:providers 0 :properties 3 :value])))))))))

;; Rule choices edit the graph through normal property transactions, preserve
;; undo/redo, and leave mixed targets unselected until the user chooses one.
;; Target is first. Package references use their target as the outline label.
(deftest rule-choice-properties
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          packages (g/node-value node :packages)
          path-rule (get-in packages [0 :rules 0 :node-id])
          package-rule (get-in packages [1 :rules 0 :node-id])
          original (g/node-value node :save-value)]
      (is (= [:target :id :operation :path :no-match]
             (:display-order (properties/coalesce [(g/node-value path-rule :_properties)]))))
      (is (= [:target :operation :package]
             (:display-order (properties/coalesce [(g/node-value package-rule :_properties)]))))
      (is (= "+ Package: levels" (@test-util/localization (:label (g/node-value package-rule :node-outline)))))
      (ui/run-now
        (doseq [[prop-kw node-ids options initial-values initial-selection]
                [[:operation [path-rule] [[:add "Add"] [:remove "Remove"]] [:add] :add]
                 [:target [path-rule] [[:path "Path"] [:package "Package"]] [:path] :path]
                 [:target [path-rule package-rule] [[:path "Path"] [:package "Package"]] [:path :package] nil]
                 [:no-match [path-rule] [[:warn "Warn"] [:error "Error"] [:ignore "Ignore"]] [:warn] :warn]]]
          (let [description (fn []
                              (properties-view/make-control-view
                                (get-in (properties/coalesce (mapv #(g/node-value % :_properties) node-ids))
                                        [:properties prop-kw])
                                {} @test-util/localization))
                {:keys [args desc]} (description)
                choice (first (second options))
                selected (fn selected [] (get-in (description) [:desc :value]))]
            (is (= [options] args))
            (is (= (mapv first options) (:items desc)))
            (is (= initial-selection (:value desc)))
            (is (= original (g/node-value node :save-value)))
            ((:on-value-changed desc) choice)
            (is (= (mapv (constantly choice) node-ids) (mapv #(g/node-value % prop-kw) node-ids)))
            (let [saved-rule (get-in (g/node-value node :save-value) [:packages 0 :rules 0])]
              (case prop-kw
                :operation (is (= :remove (:operation saved-rule)))
                :no-match (is (= :error (:no-match saved-rule)))
                :target (do (is (= "" (:package saved-rule)))
                            (is (not (contains? saved-rule :path)))
                            (is (= [:target :operation :package]
                                   (:display-order (properties/coalesce [(g/node-value path-rule :_properties)])))))))
            (is (= choice (selected)))
            (g/undo! :undo/global)
            (is (= initial-values (mapv #(g/node-value % prop-kw) node-ids)))
            (is (= initial-selection (selected)))
            (is (= original (g/node-value node :save-value)))
            (is (= [:target :id :operation :path :no-match]
                   (:display-order (properties/coalesce [(g/node-value path-rule :_properties)]))))
            (is (= "+ Episode" (:label (g/node-value path-rule :node-outline))))
            (g/redo! :undo/global)
            (is (= choice (selected)))
            (g/undo! :undo/global)))))))

;; Package choices come from Bob and follow unsaved reference changes, undo,
;; and renames without offering self-references or indirect cycles.
(deftest package-reference-properties
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/references.archivemanifest"
                              {:packages [{:name "a" :rules [{:name "Include b" :package "b"}]}
                                          {:name "b" :rules [{:name "Subtract c" :operation :remove :package "c"}]}
                                          {:name "c" :rules [{:name "Include independent" :package "independent"}]}
                                          {:name "independent"}]})
    (workspace/resource-sync! workspace)
    (let [node (project/get-resource-node project "/references.archivemanifest")
          [a b c] (g/node-value node :packages)
          rule (get-in b [:rules 0 :node-id])
          property (fn [rule]
                     (get-in (properties/coalesce [(g/node-value rule :_properties)]) [:properties :package]))
          choices (fn [package]
                    (get-in (property (get-in package [:rules 0 :node-id])) [:edit-type :options]))]
      (is (= :choicebox (get-in (property rule) [:edit-type :type])))
      (is (= [["b" "b"] ["c" "c"] ["independent" "independent"]] (choices a)))
      (is (= [["c" "c"] ["independent" "independent"]] (choices b)))
      (is (= [["independent" "independent"]] (choices c)))
      (ui/run-now
        (let [control (:desc (properties-view/make-control-view (property rule) {} @test-util/localization))]
          (is (= ["c" "independent"] (:items control)))
          (is (= "c" (:value control)))
          ((:on-value-changed control) "independent")))
      (is (= "independent" (get-in (g/node-value node :save-value) [:packages 1 :rules 0 :package])))
      (is (= "− Package: independent" (@test-util/localization (:label (g/node-value rule :node-outline)))))
      (is (= [["a" "a"] ["b" "b"] ["independent" "independent"]] (choices c)))
      (g/undo! :undo/global)
      (is (= [["independent" "independent"]] (choices c)))
      (g/transact (g/set-property (:node-id c) :id "renamed"))
      (is (= [["renamed" "renamed"] ["independent" "independent"]] (choices b)))
      (is (= "renamed" (g/node-value rule :package)))
      (is (nil? (test-util/prop-error rule :package)))
      (is (coll/empty? (g/node-value node :diagnostics))))))

;; Cycles authored in text remain visible and editable, but fail validation
;; until repaired. Property errors and local build validation use Bob's result.
(deftest invalid-package-references
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [value {:packages [{:name "a" :rules [{:name "Include b" :package "b"}]}
                            {:name "b" :rules [{:name "Include c" :package "c"}]}
                            {:name "c" :rules [{:name "Subtract a" :operation :remove :package "a"}]}
                            {:name "independent"}]}]
      (test-util/make-resource! workspace "/references.archivemanifest" value)
      (workspace/resource-sync! workspace)
      (let [node (project/get-resource-node project "/references.archivemanifest")
            packages (g/node-value node :packages)
            rule (get-in packages [2 :rules 0 :node-id])
            error-message "Package reference cycle in rule \"Subtract a\" of package \"c\": c -> a -> b -> c"]
        (is (= value (g/node-value node :save-value)))
        (doseq [package packages
                rule (:rules package)]
          (is (g/error-fatal? (test-util/prop-error (:node-id rule) :package))))
        (is (= error-message (test-util/localization (g/error-message (test-util/prop-error rule :package)))))
        (is (g/error-value? (g/node-value node :selected-paths)))
        (let [property (get-in (properties/coalesce [(g/node-value rule :_properties)]) [:properties :package])
              control (:desc (properties-view/make-control-view property {} @test-util/localization))]
          (is (= "a" (:value control)))
          (is (= ["independent"] (:items control)))
          (ui/run-now ((:on-value-changed control) "independent")))
        (is (coll/empty? (g/node-value node :diagnostics)))
        (is (nil? (test-util/prop-error rule :package)))
        (is (= #{} (g/node-value node :selected-paths)))
        (g/undo! :undo/global)
        (is (= value (g/node-value node :save-value)))
        (is (= error-message (test-util/localization (g/error-message (test-util/prop-error rule :package)))))
        (g/transact (g/set-property rule :package "absent"))
        (is (= "Unknown package \"absent\" in rule \"Subtract a\" of package \"c\""
               (test-util/localization (g/error-message (test-util/prop-error rule :package)))))))))

;; Returning to Package mode preserves valid choices and clears a retained
;; choice if unsaved edits made it cyclic while the rule was in Path mode.
(deftest package-target-mode-restoration
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          packages (g/node-value node :packages)
          levels-rule (get-in packages [0 :rules 0 :node-id])
          copy-rule (get-in packages [1 :rules 0 :node-id])]
      (g/transact [(g/set-property copy-rule :target :path)
                   (g/set-property copy-rule :path "/extra[.]json")])
      (g/transact [(g/set-property levels-rule :package "copy")
                   (g/set-property levels-rule :target :package)])
      (is (coll/empty? (g/node-value node :diagnostics)))
      (g/transact (g/set-property copy-rule :target :package))
      (is (= "" (g/node-value copy-rule :package)))
      (is (= "Select a package in rule \"Levels\" of package \"copy\""
             (test-util/localization (g/error-message (test-util/prop-error copy-rule :package)))))
      (g/undo! :undo/global)
      (is (= :path (g/node-value copy-rule :target)))
      (is (= "levels" (g/node-value copy-rule :package)))
      (g/transact (g/set-property levels-rule :target :path))
      (g/transact (g/set-property copy-rule :target :package))
      (is (= "levels" (g/node-value copy-rule :package)))
      (is (coll/empty? (g/node-value node :diagnostics))))))

;; Outline commands create and select nodes in one undo step, and cannot edit
;; the base or a mixed selection.
(deftest outline-commands
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (test-util/open-tab! project app-view "/packages.archivemanifest")
          base (get-in (g/node-value node :node-outline) [:children 0 :node-id])
          contexts (fn [selection] [{:name :workbench :env {:selection selection :app-view app-view}}])]
      (is (test-util/handler-enabled? :edit.add-embedded-component (contexts [node]) nil))
      (is (false? (test-util/handler-enabled? :edit.add-embedded-component (contexts [base]) nil)))
      (is (false? (test-util/handler-enabled? :edit.add-embedded-component (contexts [node base]) nil)))
      (test-util/handler-run :edit.add-embedded-component (contexts [node]) nil)
      (let [package-node (get-in (g/node-value node :packages) [2 :node-id])]
        (is (= ["levels" "copy" "package"] (mapv :name (:packages (g/node-value node :save-value)))))
        (is (= [package-node] (get (g/node-value project :selected-node-ids-by-resource-node) node)))
        (test-util/handler-run :edit.add-embedded-component (contexts [node]) nil)
        (is (= ["levels" "copy" "package" "package1"] (mapv :name (:packages (g/node-value node :save-value)))))
        (g/undo! :undo/global)
        (is (= ["levels" "copy" "package"] (mapv :name (:packages (g/node-value node :save-value)))))
        (is (= [package-node] (get (g/node-value project :selected-node-ids-by-resource-node) node)))

        (test-util/handler-run :edit.add-embedded-component (contexts [package-node]) nil)
        (let [rule (get-in (g/node-value node :packages) [2 :rules 0 :node-id])]
          (is (= [{:name "Rule" :path "/.*[.]collection"}] (get-in (g/node-value node :save-value) [:packages 2 :rules])))
          (is (false? (.hasErrors (build-bob-plan! project
                                                   {"/packages.archivemanifest" (protobuf/map->str LiveUpdateManifest$ManifestDesc (g/node-value node :save-value))}
                                                   "/packages.archivemanifest"))))
          (is (= [rule] (get (g/node-value project :selected-node-ids-by-resource-node) node)))
          (g/undo! :undo/global)
          (is (nil? (get-in (g/node-value node :save-value) [:packages 2 :rules])))
          (is (= [package-node] (get (g/node-value project :selected-node-ids-by-resource-node) node)))
          (g/redo! :undo/global)
          (is (= [rule] (get (g/node-value project :selected-node-ids-by-resource-node) node)))

          (test-util/handler-run :edit.add-embedded-component (contexts [rule]) nil)
          (let [second-rule (get-in (g/node-value node :packages) [2 :rules 1 :node-id])]
            (is (false? (test-util/handler-enabled? :edit.reorder-up (contexts [rule]) nil)))
            (is (test-util/handler-enabled? :edit.reorder-up (contexts [second-rule]) nil))
            (test-util/handler-run :edit.reorder-up (contexts [second-rule]) nil)
            (is (= [second-rule rule] (mapv :node-id (get-in (g/node-value node :packages) [2 :rules]))))))))))

;; Resolver diagnostics must follow unsaved manifest edits.
;; No-match policies update property and outline diagnostics
;; when files appear or disappear; regex errors expose one-based columns.
(deftest validation-and-inventory
  (test-util/with-scratch-project "test/resources/live_update_project"
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [_]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              rule (get-in (g/node-value node :packages) [0 :rules 0 :node-id])]
          (doseq [[path column reason] [["[" 1 "Unclosed character class"]
                                        ["/episodes/[" 11 "Unclosed character class"]
                                        ["/episodes/(" 12 "Unclosed group"]]]
            (g/transact (g/set-property rule :path path))
            (let [error (test-util/prop-error rule :path)]
              (is (g/error-fatal? error))
              (is (= (str "Invalid regex in rule \"Episode\" of package \"levels\" at column "
                          column ": " reason ". Path: " path)
                     (test-util/localization (g/error-message error)))))
            (is (g/error-value? (g/node-value node :selected-paths)))
            (is (= (str "Invalid regex in rule 'Episode' of package 'levels' at column " column ": " reason ". Path: " path)
                   (.message ^com.dynamo.bob.archive.packages.PackageResolver$Diagnostic (first (g/node-value node :diagnostics))))))
          (g/transact (g/set-property rule :path "/absent/.*"))
          (await-diagnostics! node)
          (is (coll/any? #(= PackageResolver$Severity/WARNING (.severity ^com.dynamo.bob.archive.packages.PackageResolver$Diagnostic %))
                         (g/node-value node :diagnostics)))
          (is (g/error-warning? (test-util/prop-error rule :path)))
          (is (= "icons/32/Icons_04-Project-file.png" (:icon (g/node-value rule :node-outline))))
          (is (= "Rule 'Episode' in package 'levels' matches no source files for Path '/absent/.*'. Patterns match the entire source path, including its leading '/'."
                 (.message ^com.dynamo.bob.archive.packages.PackageResolver$Diagnostic (first (g/node-value node :diagnostics)))))
          (doseq [[policy fatal warning] [[:error true false] [:ignore false false] [:warn false true]]]
            (g/transact (g/set-property rule :no-match policy))
            (await-diagnostics! node)
            (let [error (test-util/prop-error rule :path)]
              (is (= fatal (g/error-fatal? error)))
              (is (= warning (g/error-warning? error))))
            (is (= fatal (:outline-error? (g/node-value rule :node-outline))))
            (is (= fatal (g/error-value? (g/node-value node :selected-paths)))))
          (g/transact (g/set-property rule :no-match :error))
          (let [file (io/file (workspace/project-directory workspace) "absent/config.txt")]
            (io/make-parents file)
            (spit file "Custom configuration")
            (workspace/resource-sync! workspace)
            (await-diagnostics! node)
            (is (nil? (test-util/prop-error rule :path)))
            (is (false? (:outline-error? (g/node-value rule :node-outline))))
            (is (contains? (g/node-value node :selected-paths) "/absent/config.txt"))
            (is (.delete file))
            (workspace/resource-sync! workspace)
            (await-diagnostics! node)
            (is (g/error-fatal? (test-util/prop-error rule :path))))
          (g/transact (g/set-property rule :no-match :warn))
          (g/transact (g/set-property rule :path "/episode[.]collection"))
          (is (nil? (test-util/prop-error rule :path)))
          (await-diagnostics! node)
          (is (= #{"/episode.collection" "/extra.json"} (g/node-value node :selected-paths))))))))

;; Ineligible paths are reported on the matching rule while valid resources
;; remain visible in the preview. Bob still rejects the manifest.
(deftest preview-reports-ineligible-rule-matches
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [path "/packages.archivemanifest"
          node (project/get-resource-node project path)
          rule (get-in (g/node-value node :packages) [0 :rules 0 :node-id])
          original (g/node-value node :save-value)
          pattern "/(episode[.]collection|game[.]project|packages[.]archivemanifest)"]
      (with-manifest-view! project app-view path
        (fn [{:keys [^Pane parent state]}]
          (let [previous (:result @state)
                messages ["Rule \"Episode\" in package \"levels\" matches build configuration: /game.project"
                          "Rule \"Episode\" in package \"levels\" matches build configuration: /packages.archivemanifest"]]
            (test-util/prop! rule :path pattern)
            (await-preview! state previous)
            (await-diagnostics! node)
            (is (= #{"/episode.collection" "/extra.json"} (g/node-value node :selected-paths)))
            (is (:outline-error? (g/node-value rule :node-outline)))
            (let [error (test-util/prop-error rule :path)]
              (is (g/error-fatal? error))
              (is (= (coll/join-to-string "\n" messages)
                     (test-util/localization (g/error-message error)))))
            (g/transact {:undoable false} (app-view/select app-view node [rule]))
            (await-ui! #(= "Package: levels" (.getText ^Label (.lookup parent "#liveupdate-package-heading"))))
            (is (= #{"/episode.collectionc" "/extra.json"}
                   (coll/into-> (table-rows (resource-table parent)) #{} (map :path))))
            (is (= "2 resources" (.getText ^Label (.lookup parent "#liveupdate-resource-summary"))))
            (is (await-ui!
                  #(when-let [^ScrollPane diagnostics (.lookup parent "#liveupdate-diagnostics")]
                     (let [text (.getText ^Label (.getContent diagnostics))]
                       (coll/every? (partial string/includes? text) messages)))))
            (test-util/prop! rule :path (get-in original [:packages 0 :rules 0 :path]))
            (await-diagnostics! node)
            (is (nil? (test-util/prop-error rule :path)))
            (is (false? (:outline-error? (g/node-value rule :node-outline)))))))
      (let [manifest (assoc-in original [:packages 0 :rules 0 :path] pattern)]
        (is (thrown-with-msg? CompileExceptionError #"Package rule selects build configuration: /game\.project"
                              (build-bob-plan! project {path (protobuf/map->str LiveUpdateManifest$ManifestDesc manifest)} path)))))))

;; Missing dependencies from the same resource keep distinct, actionable
;; messages after localization.
(deftest missing-dependency-messages
  (let [messages (mapv (fn [path]
                         (test-util/localization
                           (manifest/diagnostic-message
                             (PackageResolver$Diagnostic. PackageResolver$Severity/ERROR "" -1 path
                                                          (PackageResolver$Problem$MissingDependency. path "/level.collectionc")))))
                       ["/missing.goc" "/missing.scriptc"])]
    (is (= ["Resource /missing.goc, required by /level.collectionc, is absent from the base and all packages."
            "Resource /missing.scriptc, required by /level.collectionc, is absent from the base and all packages."]
           messages))))

;; Package names use Bob's validation in Properties and Outline, including
;; reserved filenames and duplicates. Repairing the name clears both errors.
(deftest package-name-validation
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [manifest (project/get-resource-node project "/packages.archivemanifest")
          [levels copy] (g/node-value manifest :packages)
          node (:node-id copy)]
      (doseq [[name message] [["CON" "Invalid or reserved package name: CON"]
                              ["levels" "Duplicate package: levels"]]]
        (test-util/prop! node :id name)
        (is (= message (test-util/localization (g/error-message (test-util/prop-error node :id)))))
        (is (g/error-fatal? (test-util/prop-error node :id)))
        (is (:outline-error? (g/node-value node :node-outline))))
      (is (:outline-error? (g/node-value (:node-id levels) :node-outline)))
      (test-util/prop! node :id "copy")
      (doseq [node [node (:node-id levels)]]
        (is (nil? (test-util/prop-error node :id)))
        (is (false? (:outline-error? (g/node-value node :node-outline))))))))

;; Rule errors stay on their own rules when two packages have the same name.
(deftest duplicate-package-names-preserve-rule-diagnostics
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [path "/duplicate.archivemanifest"]
      (test-util/make-resource! workspace path
                                {:packages [{:name "levels"
                                             :rules [{:name "Episode" :path "/episode[.]collection"}]}
                                            {:name "levels"
                                             :rules [{:name "Episode" :path "["}]}]})
      (workspace/resource-sync! workspace)
      (let [manifest (project/get-resource-node project path)
            [valid-package invalid-package] (g/node-value manifest :packages)
            valid-rule (get-in valid-package [:rules 0 :node-id])
            invalid-rule (get-in invalid-package [:rules 0 :node-id])]
        (is (nil? (test-util/prop-error valid-rule :path)))
        (is (false? (:outline-error? (g/node-value valid-rule :node-outline))))
        (is (g/error-fatal? (test-util/prop-error invalid-rule :path)))
        (is (:outline-error? (g/node-value invalid-rule :node-outline)))))))

;; Correcting a duplicate package name must preserve rule targets
;; and undo history.
(deftest package-rename-name-conflicts
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/rename.archivemanifest"
                              {:packages [{:name "a" :rules [{:name "Data" :path "/extra[.]json"}]}
                                          {:name "b" :rules [{:name "Scene" :path "/episode[.]collection"}]}
                                          {:name "copies" :rules [{:name "First" :package "a"}
                                                                  {:name "Second" :package "b"}]}]})
    (workspace/resource-sync! workspace)
    (let [node (project/get-resource-node project "/rename.archivemanifest")
          original (g/node-value node :save-value)
          package (get-in (g/node-value node :packages) [1 :node-id])]
      (test-util/prop! package :id "a")
      (is (g/error-fatal? (test-util/prop-error package :id)))
      (is (= (get-in original [:packages 2 :rules])
             (get-in (g/node-value node :save-value) [:packages 2 :rules])))
      (test-util/prop! package :id "b")
      (is (= original (g/node-value node :save-value)))
      (is (coll/empty? (g/node-value node :diagnostics)))
      (g/undo! :undo/global)
      (is (= (get-in original [:packages 2 :rules])
             (get-in (g/node-value node :save-value) [:packages 2 :rules])))
      (g/redo! :undo/global)
      (is (= original (g/node-value node :save-value))))))

;; Committing a package name in Properties must not turn a dangling rule into
;; a self-reference.
(deftest package-rename-cycle-in-properties
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/rename.archivemanifest"
                              {:packages [{:name "first" :rules [{:name "Reference" :package "second"}]}
                                          {:name "second"}]})
    (workspace/resource-sync! workspace)
    (let [node (project/get-resource-node project "/rename.archivemanifest")
          [source target] (mapv :node-id (g/node-value node :packages))]
      (g/transact (g/delete-node target))
      (let [original (g/node-value node :save-value)
            property (get-in (properties/coalesce [(g/node-value source :_properties)]) [:properties :id])]
        (ui/run-now
          (let [component (fx/create-component
                            (properties-view/make-control-view property {} @test-util/localization))
                field (fx/instance component)]
            (try
              (test-util/set-control-value! field "second")
              (is (= original (g/node-value node :save-value)))
              (test-util/set-control-value! field "renamed")
              (is (= (assoc-in original [:packages 0 :name] "renamed")
                     (g/node-value node :save-value)))
              (g/undo! :undo/global)
              (is (= original (g/node-value node :save-value)))
              (finally
                (fx/delete-component component)))))))))

;; Pasting a rule or a whole package clears only targets that would create
;; cycles in the destination and remains undoable.
(deftest outline-paste-clears-cyclic-package-targets
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [cycle-rule {:name "First" :operation :remove :package "first"}
          shared-rule {:name "Shared" :package "shared"}]
      (test-util/make-resource! workspace "/source.archivemanifest"
                                {:packages [{:name "first"}
                                            {:name "second" :rules [cycle-rule shared-rule]}
                                            {:name "shared"}]})
      (test-util/make-resource! workspace "/destination.archivemanifest"
                                {:packages [{:name "first" :rules [{:name "Second" :package "second"}]}
                                            {:name "second"}
                                            {:name "shared"}]})
      (workspace/resource-sync! workspace)
      (let [source (project/get-resource-node project "/source.archivemanifest")
            dest (project/get-resource-node project "/destination.archivemanifest")
            original (g/node-value dest :save-value)
            rules [(assoc cycle-rule :package "") shared-rule]
            copied-rules (outline/copy project [(OutlineIterator. source [3 0])
                                                (OutlineIterator. source [3 1])])
            copied-package (outline/copy project [(OutlineIterator. source [3])])]
        (outline/paste! project (OutlineIterator. dest [3]) copied-rules nil)
        (is (= (assoc-in original [:packages 1 :rules] rules)
               (g/node-value dest :save-value)))
        (g/undo! :undo/global)
        (is (= original (g/node-value dest :save-value)))

        (g/transact (g/delete-node (get-in (g/node-value dest :packages) [1 :node-id])))
        (outline/paste! project (OutlineIterator. dest []) copied-package nil)
        (is (= [{:name "first" :rules [{:name "Second" :package "second"}]}
                {:name "shared"}
                {:name "second" :rules rules}]
               (:packages (g/node-value dest :save-value))))))))

;; An unnamed package leaves unassigned rules alone and accepts valid pasted
;; targets before and after its name is repaired.
(deftest blank-package-rename-preserves-unassigned-rules
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/rename.archivemanifest"
                              {:packages [{:name ""}
                                          {:name "levels" :rules [{:name "Unassigned" :path "/extra[.]json"}]}]})
    (workspace/resource-sync! workspace)
    (let [source (project/get-resource-node project "/packages.archivemanifest")
          node (project/get-resource-node project "/rename.archivemanifest")
          [unnamed levels] (g/node-value node :packages)
          rule (:node-id (first (:rules levels)))
          clipboard (outline/copy project [(OutlineIterator. source [3 0])])]
      (test-util/prop! rule :target :package)
      (is (g/error-fatal? (test-util/prop-error rule :package)))
      (outline/paste! project (OutlineIterator. node [2]) clipboard nil)
      (is (= "levels" (get-in (g/node-value node :save-value) [:packages 0 :rules 0 :package])))
      (test-util/prop! (:node-id unnamed) :id "repaired")
      (is (= "repaired" (get-in (g/node-value node :save-value) [:packages 0 :name])))
      (is (= "levels" (get-in (g/node-value node :save-value) [:packages 0 :rules 0 :package])))
      (is (= "" (g/node-value rule :package)))
      (is (g/error-fatal? (test-util/prop-error rule :package))))))

;; Preview lists custom files by their source paths, including known extensions,
;; and agrees with Bob without producing compiled files.
(deftest custom-resources-preview
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [game-project (project/get-resource-node project "/game.project")
          raw (project/get-resource-node project "/extra.json")
          manifest-node (project/get-resource-node project "/packages.archivemanifest")
          rule (get-in (g/node-value manifest-node :packages) [0 :rules 1 :node-id])
          opaque-file (workspace/file-resource workspace "/opaque/data.script")
          opaque "This is custom data, not Lua."]
      (io/make-parents opaque-file)
      (spit opaque-file opaque)
      (workspace/resource-sync! workspace)
      (test-util/set-setting! game-project ["project" "custom_resources"] "/extra.json,/opaque")
      (g/transact (g/set-property rule :path "/(extra[.]json|opaque/.*)"))
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state]}]
          (doseq [index (range 2)]
            (let [previous (:result @state)]
              (test-util/set-code-editor-source! raw (str "{\"review\":" index "}"))
              (let [plan ^PackageResolver$Plan (:plan (await-preview! state previous))
                    paths (.resources ^PackageResolver$Package (get (.packages plan) "levels"))]
                (is (contains? paths "/extra.json"))
                (is (contains? paths "/opaque/data.script"))
                (is (not (contains? paths "/opaque/data.scriptc"))))))))
      (is (not (.exists (io/file (workspace/build-path workspace "/extra.json")))))
      (is (not (.exists (io/file (workspace/build-path workspace "/opaque/data.script")))))
      (let [contents (coll/into-> (g/node-value project :dirty-save-data) {}
                       (keep (fn [save-data]
                               (when-let [content (resource-node/save-data-content save-data)]
                                 [(resource/proj-path (:resource save-data)) content]))))
            plan (build-bob-plan! project contents "/packages.archivemanifest")]
        (is (contains? (.resources ^PackageResolver$Package (get (.packages plan) "levels")) "/opaque/data.script"))
        (is (not (contains? (.resources plan) "/opaque/data.scriptc")))))))

;; A package rule keeps both forms of a script referenced by a game object
;; and listed as a custom resource.
(deftest preview-includes-raw-and-compiled-custom-resource
  (test-util/with-scratch-project "test/resources/live_update_packages_project"
    (test-util/set-setting! (test-util/resource-node project "/game.project")
                            ["project" "custom_resources"] "/common/shared.script")
    (with-manifest-view! project app-view "/liveupdate.archivemanifest"
      (fn [{:keys [state]}]
        (let [^PackageResolver$Plan plan (:plan (get-in @state [:result :compiled]))
              ^PackageResolver$Package package (get (.packages plan) "common")]
          (is (= #{"/common/messages.txt" "/common/shared.script" "/common/shared.scriptc"}
                 (.resources package))))))))

;; An open manifest picks up an index-only change regardless of extension case.
;; An invalid index is reported without losing independent rule diagnostics.
(deftest exported-artifacts-are-not-sources
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [root (workspace/project-directory workspace)
          path "/exports.ARCHIVEMANIFEST"
          game-project (io/file root "game.project")]
      (fs/delete-file! (io/file root "packages.archivemanifest"))
      (spit game-project (string/replace (slurp game-project) "/packages.archivemanifest" path))
      (test-util/make-resource! workspace path
                                {:output-directory "."
                                 :packages [{:name "episode" :rules [{:name "Files" :path "/.*[.](json|zip)"}]}]})
      (workspace/resource-sync! workspace)
      (with-open [bob (Project. java/class-loader (DefaultFileSystem.) (str root) "build")]
        (doseq [[k v] {"platform" (.getPair (Platform/getHostPlatform))
                       "variant" "debug" "package" "episode"}]
          (.setOption bob k v))
        (.mount bob (ClassLoaderResourceScanner.) [])
        (doseq [^TaskResult result (.build bob (Progress/discarding) (into-array String ["build" "bundle"]))]
          (is (.isOk result) (str result))))
      (let [node (test-util/resource-node project path)
            {:keys [node-id rules]} (first (g/node-value node :packages))
            index-directory (io/file root ".internal/liveupdate")
            index (coll/first-where #(string/ends-with? (.getName ^java.io.File %) ".outputs")
                                    (vec (.listFiles index-directory)))
            pending (io/file index-directory "pending")]
        (fs/move-file! index pending)
        (workspace/resource-sync! workspace)
        (with-manifest-view! project app-view path
          (fn [{:keys [parent state]}]
            (let [table (resource-table parent)
                  resource-paths (fn resource-paths []
                                   (coll/into-> (table-rows table) #{} (map :path)))
                  reloaded (promise)]
              (g/transact {:undoable false} (app-view/select app-view node [node-id]))
              (await-ui! #(= #{"/episode.zip" "/extra.json"} (resource-paths)))
              (fs/move-file! pending index)
              (disk/async-reload! progress/null-render-progress! workspace [] nil reloaded)
              (await-ui! #(realized? reloaded))
              (is (true? @reloaded))
              (await-ui! #(= #{"/extra.json"} (resource-paths)))
              (spit index "invalid output index")
              (workspace/resource-sync! workspace)
              (await-ui! #(some? (:error @state)))
              (is (string/includes? (ex-message (:error @state)) "Invalid Live Update artifact index"))
              (let [rule (:node-id (first rules))]
                (test-util/prop! rule :path "[")
                (is (g/error-fatal? (test-util/prop-error rule :path)))
                (is (map? (g/node-value node :node-outline)))))))))))

;; The example separates both episode ranges from shared content, keeps custom
;; text paths, and agrees between the editor graph and Bob with unsaved text.
(deftest episode-packages-example
  (test-util/with-scratch-project "test/resources/live_update_packages_project"
    (let [raw (project/get-resource-node project "/episodes/00/description.txt")
          unsaved "Episode 00: Välkommen till skogen!"
          expected {"common" #{"/common/messages.txt" "/common/shared.scriptc"}
                    "episodes_common" #{"/episodes/common/actor.goc" "/episodes/common/rules.txt" "/common/shared.scriptc"}
                    "episodes_00_09" #{"/episodes/00/episode.collectionc" "/episodes/00/episode.goc" "/episodes/00/episode.scriptc" "/episodes/00/description.txt"
                                       "/episodes/09/episode.collectionc" "/episodes/09/episode.goc" "/episodes/09/episode.scriptc" "/episodes/09/description.txt"}
                    "episodes_10_19" #{"/episodes/10/episode.collectionc" "/episodes/10/episode.goc" "/episodes/10/episode.scriptc" "/episodes/10/description.txt"
                                       "/episodes/19/episode.collectionc" "/episodes/19/episode.goc" "/episodes/19/episode.scriptc" "/episodes/19/description.txt"}
                    "halloween" #{"/halloween/halloween.collectionc" "/halloween/pumpkin.goc" "/halloween/event.txt" "/common/shared.scriptc"}}]
      (test-util/set-code-editor-source! raw unsaved)
      (let [contents (coll/into-> (g/node-value project :save-data) {}
                       (keep (fn [data]
                               (when-let [content (resource-node/save-data-content data)]
                                 [(resource/proj-path (:resource data)) content]))))
            plan (build-bob-plan! project contents "/liveupdate.archivemanifest")]
        (with-manifest-view! project app-view "/liveupdate.archivemanifest"
          (fn [{:keys [state]}]
            (let [graph-plan ^PackageResolver$Plan (:plan (get-in @state [:result :compiled]))]
              (is (= (set (coll/keys expected)) (set (.keySet (.packages plan)))))
              (doseq [[name paths] expected]
                (is (= paths (set (.resources ^PackageResolver$Package (get (.packages plan) name)))) name)
                (is (= paths (set (.resources ^PackageResolver$Package (get (.packages graph-plan) name)))) name))
              (is (= (.base plan) (.base graph-plan)))
              (is (= (.requirements plan) (.requirements graph-plan)))
              (doseq [name ["episodes_00_09" "episodes_10_19"]]
                (is (= {"/episodes/common/actor.goc" ["episodes_common"]
                        "/common/shared.scriptc" ["common" "episodes_common" "halloween"]}
                       (get (.requirements plan) name))))
              (is (= #{"common" "episodes_common" "halloween"}
                     (coll/into-> (.packages plan) #{}
                       (keep (fn [[name package]]
                               (when (contains? (.resources ^PackageResolver$Package package) "/common/shared.scriptc")
                                 name)))))))))))))

;; Unrelated edits preserve invalid preset references for validation and saving.
(deftest preserve-invalid-preset-references
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [value {:packages [{:name "invalid" :container-preset " " :file-compression-preset " "}]}]
      (test-util/make-resource! workspace "/invalid.archivemanifest" value)
      (workspace/resource-sync! workspace)
      (let [node (project/get-resource-node project "/invalid.archivemanifest")
            expected (assoc value :output-directory "exports")]
        (is (= value (g/node-value node :save-value)))
        (test-util/prop! node :output-directory "exports")
        (is (= expected (g/node-value node :save-value)))
        (spit (workspace/file-resource workspace "/reloaded.archivemanifest")
              (resource-node/save-data-content (g/node-value node :save-data)))
        (workspace/resource-sync! workspace)
        (let [reloaded (project/get-resource-node project "/reloaded.archivemanifest")
              package (:node-id (first (g/node-value reloaded :packages)))]
          (is (= expected (g/node-value reloaded :save-value)))
          (is (g/error-fatal? (test-util/prop-error package :container-preset)))
          (is (g/error-fatal? (test-util/prop-error package :file-compression-preset))))))))

;; Hiding the no-match control on a package rule must preserve its authored
;; policy across loading and unrelated edits.
(deftest preserve-package-rule-no-match-policy
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [path "/packages.archivemanifest"
          value {:packages [{:name "first"}
                            {:name "second" :rules [{:name "First" :package "first" :no-match :error}]}]}]
      (test-util/make-resource! workspace path value)
      (workspace/resource-sync! workspace)
      (test-util/clear-cached-save-data! project)
      (let [node (test-util/resource-node project path)]
        (is (not (g/node-value node :dirty)))
        (test-util/prop! node :output-directory "exports")
        (is (= (assoc value :output-directory "exports") (g/node-value node :save-value)))))))

;; Malformed rules remain editable without dropping either authored target.
(deftest preserve-invalid-rule-target
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [value {:packages [{:name "invalid" :rules [{:name "Both" :path "/extra[.]json" :package "missing"}]}]}]
      (test-util/make-resource! workspace "/invalid.archivemanifest" value)
      (workspace/resource-sync! workspace)
      (let [node (project/get-resource-node project "/invalid.archivemanifest")
            rule (get-in (g/node-value node :packages) [0 :rules 0 :node-id])]
        (is (= value (g/node-value node :save-value)))
        (is (g/error-value? (g/node-value node :selected-paths)))
        (ui/run-now
          (let [property (get-in (properties/coalesce [(g/node-value rule :_properties)]) [:properties :target])
                {:keys [value items on-value-changed]} (:desc (properties-view/make-control-view property {} @test-util/localization))]
            (is (= :invalid value))
            (is (= [:path :package] items))
            (on-value-changed :path)))
        (is (= #{"/extra.json"} (g/node-value node :selected-paths)))
        (is (not (contains? (get-in (g/node-value node :save-value) [:packages 0 :rules 0]) :package)))))))

;; Empty rule targets retain their presence through loading and saving, so the
;; editor agrees with Bob about valid no-ops and invalid dual targets.
(deftest preserve-empty-rule-targets
  (test-util/with-scratch-project "test/resources/live_update_project"
    (doseq [[name rule invalid] [["empty-path" {:name "Empty" :path "" :no-match :ignore} false]
                                 ["empty-package" {:name "Both" :path "/extra[.]json" :package ""} true]
                                 ["empty-both" {:name "Both" :path "" :package ""} true]]]
      (let [path (str "/" name ".archivemanifest")
            value {:packages [{:name "content" :rules [rule]}]}]
        (test-util/make-resource! workspace path value)
        (workspace/resource-sync! workspace)
        (let [node (project/get-resource-node project path)
              reloaded-path (str "/" name "-reloaded.archivemanifest")]
          (is (= value (g/node-value node :save-value)))
          (is (= invalid (g/error-value? (g/node-value node :selected-paths))))
          (spit (workspace/file-resource workspace reloaded-path)
                (resource-node/save-data-content (g/node-value node :save-data)))
          (workspace/resource-sync! workspace)
          (let [reloaded (project/get-resource-node project reloaded-path)]
            (is (= value (g/node-value reloaded :save-value)))
            (is (= invalid (g/error-value? (g/node-value reloaded :selected-paths))))))))))

;; The editor graph preserves factory loading boundaries and shared startup
;; locks, including unsaved factory and script dependency edits.
(deftest graph-loading-and-unsaved-dependencies
  (test-util/with-scratch-project "test/resources/live_update_project"
    (doseq [[path value] {"/regular.factory" {:prototype "/regular.go"}
                          "/dynamic.factory" {:prototype "/dynamic.go" :load-dynamically true}
                          "/dynamic.collectionfactory" {:prototype "/payload.collection" :load-dynamically true}
                          "/regular.go" {:components [{:id "shared" :component "/shared.script"}]}
                          "/dynamic.go" {}
                          "/child.go" {:components [{:id "shared" :component "/shared.script"}]}
                          "/payload.collection" {:name "payload" :instances [{:id "child" :prototype "/child.go"}]}
                          "/main.go" {:components [{:id "regular" :component "/regular.factory"}
                                                   {:id "dynamic" :component "/dynamic.factory"}
                                                   {:id "collection" :component "/dynamic.collectionfactory"}]}
                          "/main.collection" {:name "main" :instances [{:id "main" :prototype "/main.go"}]}
                          "/packages.archivemanifest" {:packages [{:name "content" :rules [{:name "Content" :path "/(regular|dynamic|child)[.]go|/payload[.]collection"}]}]}}]
      (test-util/make-resource! workspace path value))
    (spit (workspace/file-resource workspace "/shared.script") "function init(self) end\n")
    (spit (workspace/file-resource workspace "/extra.lua") "return {}\n")
    (workspace/resource-sync! workspace)
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [state]}]
        (let [initial ^PackageResolver$Plan (:plan (get-in @state [:result :compiled]))]
          (is (contains? (.locks initial) "/regular.goc"))
          (is (contains? (.locks initial) "/payload.collectionc"))
          (is (contains? (.locks initial) "/shared.scriptc"))
          (is (not (contains? (.locks initial) "/child.goc")))
          (is (not (contains? (.locks initial) "/dynamic.goc"))))
        (let [previous (:result @state)]
          (test-util/prop! (project/get-resource-node project "/dynamic.factory") :load-dynamically false)
          (is (contains? (.locks ^PackageResolver$Plan (:plan (await-preview! state previous))) "/dynamic.goc")))
        (let [previous (:result @state)]
          (test-util/set-code-editor-source! (project/get-resource-node project "/shared.script") "local extra = require 'extra'\n")
          (let [changed ^PackageResolver$Plan (:plan (await-preview! state previous))]
            (is (contains? (.base changed) "/extra.luac"))
            (is (contains? (.resources ^PackageResolver$Package (get (.packages changed) "content")) "/extra.luac"))))))))

;; UI reads must not scan the file inventory or evaluate project save data.
;; Syntax errors remain available immediately, before the preview worker runs.
(deftest validation-does-not-scan-inventory
  (test-util/with-scratch-project "test/resources/live_update_project"
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [view]}]
        (let [manifest (project/get-resource-node project "/packages.archivemanifest")
              rule (get-in (g/node-value manifest :packages) [0 :rules 0 :node-id])
              evaluated (atom #{})

              trace-manifest
              (fn trace-manifest [event node _type label]
                (when (and (= :begin event) (contains? #{manifest project} node))
                  (swap! evaluated conj label)))]
          (test-util/prop! rule :path "[")
          (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:tracer trace-manifest})]
            (is (map? (g/node-value manifest :node-outline evaluation-context)))
            (is (map? (g/node-value view :model evaluation-context)))
            (is (map? (g/node-value rule :_properties evaluation-context)))
            (is (g/error-fatal? (test-util/prop-error rule :path)))
            (is (not (contains? @evaluated :selection)))
            (is (not (contains? @evaluated :source-paths)))
            (is (not (contains? @evaluated :dirty-save-data)))))))))

;; Registered views refresh from unsaved edits and inventory without compiling.
;; Reordering retains the controls and cached editor targets; closing and
;; reopening disposes the old view and creates a fresh preview.
(deftest graph-preview
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          raw (project/get-resource-node project "/extra.json")
          packages (g/node-value node :packages)
          episode (get-in packages [0 :rules 0 :node-id])
          old-state (atom nil)]
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state parent]}]
          (reset! old-state state)
          (let [initial (:result @state)
                compiled (:compiled initial)
                table (resource-table parent)
                form (first (.getChildren ^Pane parent))
                children (vec (.getChildren ^Pane form))
                episode-node (project/get-resource-node project "/episode.collection")
                episode-targets (g/node-value episode-node :build-targets)]
            (is (= #{"/episode.collectionc" "/extra.json"}
                   (set (.resources ^PackageResolver$Package (get (.packages ^PackageResolver$Plan (:plan compiled)) "levels")))))
            (g/transact {:undoable false} (app-view/select app-view node [episode]))
            (await-ui! #(= "Package: levels" (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
            (is (identical? compiled (get-in @state [:result :compiled])))
            (is (nil? (:job @state)))
            (let [previous (:result @state)
                  _ (test-util/handler-run :edit.reorder-down
                                           [{:name :workbench :env {:selection [episode]}}] nil)
                  result (await-preview! state previous)]
              (is (= "Data" (.getName (.getRules (.description ^PackageResolver$Package (get (.packages ^PackageResolver$Plan (:plan result)) "levels")) 0))))
              (is (identical? episode-targets (g/node-value episode-node :build-targets))))
            (is (= children (vec (.getChildren ^Pane form))))
            (is (identical? table (resource-table parent))))
          (let [previous (:result @state)]
            (g/transact (g/set-property node :output-directory "exports/packages"))
            (await-preview! state previous)
            (await-ui! #(= "exports/packages/levels.zip" (.getText ^Label (.lookup ^Pane parent "#liveupdate-export-path")))))
          (let [^Label path-label (.lookup ^Pane parent "#liveupdate-export-path")
                clipboard (Clipboard/getSystemClipboard)
                previous (coll/pair-map-by identity #(.getContent clipboard %) (.getContentTypes clipboard))]
            (is (= ["Copy Path" "Open Folder"]
                   (mapv #(.getText ^MenuItem %) (.getItems (.getContextMenu path-label)))))
            (try
              (.fire ^MenuItem (first (.getItems (.getContextMenu path-label))))
              (is (= (io/file (workspace/project-directory workspace) "exports/packages/levels.zip")
                     (io/file (.getString clipboard))))
              (finally
                (.setContent clipboard previous))))
          (let [previous (:result @state)]
            (g/transact (g/set-property episode :path "/nothing[.]collection"))
            (test-util/set-code-editor-source! raw "{\"unsaved\":true}")
            (await-preview! state previous)
            (await-ui! #(= [["/extra.json" []]] (table-tree (resource-table parent))))
            (let [row (.getValue ^TreeItem (first (.getChildren (.getRoot (resource-table parent)))))]
              (is (= "/extra.json" (:source row)))
              (is (= [(get-in packages [0 :rules 1 :node-id])] (:rule-nodes row)))
              (is (= "Data" (:added-by row)))))
          (let [previous (:result @state)]
            (test-util/make-resource! workspace "/nothing.collection" {:name "new"})
            (workspace/resource-sync! workspace)
            (let [result (await-preview! state previous)]
              (is (= #{"/nothing.collectionc" "/extra.json"}
                     (set (.resources ^PackageResolver$Package (get (.packages ^PackageResolver$Plan (:plan result)) "levels")))))))))
      (is (= {} @@old-state))
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state]}]
          (is (not (identical? @old-state state)))
          (is (instance? PackageResolver$Plan (get-in @state [:result :compiled :plan]))))))))

;; Resource highlighting must not retain a package's old name across undo/redo.
(deftest graph-preview-package-rename
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [node (project/get-resource-node project "/packages.archivemanifest")
          package (:node-id (first (g/node-value node :packages)))]
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state parent]}]
          (g/transact {:undoable false} (app-view/select app-view node [package]))
          (await-ui! #(= "Package: levels" (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
          (properties/set-values!
            (get-in (properties/coalesce [(g/node-value package :_properties)]) [:properties :id])
            ["renamed"])
          (await-ui! #(= "Package: renamed" (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
          (let [table (resource-table parent)
                ^TreeItem item (coll/first-where #(= "/extra.json" (:path (.getValue ^TreeItem %)))
                                                 (.getChildren (.getRoot table)))]
            (.select (.getSelectionModel table) item)
            (doseq [[edit! name] [[g/undo! "levels"]
                                  [g/redo! "renamed"]]]
              (let [previous (:result @state)]
                (edit! :undo/global)
                (await-preview! state previous)
                (is (= name (get-in @state [:result :package-name])))
                (is (= #{"/episode.collectionc" "/extra.json"}
                       (coll/into-> (get-in @state [:result :rows]) #{} (map :path))))
                (await-ui! #(= (str "Package: " name) (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))))))))))

(g/defnode PausedBuildTargets
  (inherits resource-node/ResourceNode)
  (input targets g/Any)
  (input save-value g/Any)
  (output save-value g/Any (gu/passthrough save-value))
  (property gate g/Any)
  (output build-targets g/Any :cached
          (g/fnk [targets gate]
            (when gate
              (deliver (:started gate) (not (ui/on-ui-thread?)))
              (try
                (when (= :timeout (deref (:release gate) 30000 :timeout))
                  (throw (ex-info "Timed out waiting to release build targets" {})))
                (finally
                  (deliver (:finished gate) true))))
            targets)))

(defn- pause-preview! [project manifest-path]
  ;; Insert a graph node into the actual dependency traversal. This exercises
  ;; cancellation through the view without replacing functions or its worker.
  (let [source (project/get-resource-node project "/episode.collection")
        manifest (project/get-resource-node project manifest-path)
        rule (get-in (g/node-value manifest :packages) [0 :rules 0 :node-id])
        gate {:started (promise) :release (promise) :finished (promise)}
        node (first (g/tx-nodes-added
                      (g/transact
                        (g/make-nodes [paused [PausedBuildTargets :resource (g/node-value source :resource) :gate gate]]
                          (g/connect source :build-targets paused :targets)
                          (g/connect source :save-value paused :save-value)
                          (g/disconnect source :node-id+resource project :node-id+resources)
                          (g/connect paused :node-id+resource project :node-id+resources)
                          (g/update-property rule :id str " updated")))))]
    (assoc gate :node node)))

;; Edits and search input remain usable during traversal. Cancelled results
;; cannot replace newer content, and a validation error preserves the table.
(deftest preview-superseded-and-failed
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/bonus.collection" {:name "bonus"})
    (workspace/resource-sync! workspace)
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [state parent]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              rule (get-in (g/node-value node :packages) [0 :rules 0 :node-id])
              table (resource-table parent)
              filter-control ^TextField (.lookup ^Pane parent "#liveupdate-filter")
              previous (:result @state)
              work (pause-preview! project "/packages.archivemanifest")]
          (try
            (await-ui! #(realized? (:started work)))
            (is (true? @(:started work)))
            (let [job (:job @state)]
              (g/transact (g/set-property (:node work) :gate nil)
                (g/set-property rule :path "/bonus[.]collection"))
              (.setText filter-control "episode")
              (.setText filter-control "extra.json")
              (is (= "extra.json" (.getText filter-control)))
              (is (identical? previous (:result @state)))
              (await-ui! #(realized? (:finished work)))
              (is (future-cancelled? job)))
            (let [result (await-preview! state previous)]
              (is (= #{"/bonus.collectionc" "/extra.json"}
                     (set (.resources ^PackageResolver$Package (get (.packages ^PackageResolver$Plan (:plan result)) "levels")))))
              (await-ui! #(= [["/extra.json" []]] (table-tree table)))
              (.setText filter-control "bonus")
              (await-ui! #(= [["/bonus.collectionc" []]] (table-tree table)))
              (is (identical? result (get-in @state [:result :compiled]))))
            (let [previous (:result @state)]
              (g/set-property! rule :path "[")
              (await-ui! #(some? (:error @state)))
              (is (identical? previous (:result @state)))
              (is (identical? table (resource-table parent)))
              (is (identical? filter-control (.lookup ^Pane parent "#liveupdate-filter")))
              (g/set-property! rule :path "/bonus[.]collection")
              (await-ui! #(nil? (:error @state)))
              (await-preview! state previous)
              (is (nil? (:error @state))))
            (finally
              (deliver (:release work) true)
              (await-ui! #(realized? (:finished work))))))))))

;; Closing also accepts a completed worker whose UI callback is still queued.
(deftest close-completed-preview
  (test-util/with-scratch-project "test/resources/live_update_project"
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [state]}]
        (let [work (pause-preview! project "/packages.archivemanifest")]
          (try
            (await-ui! #(realized? (:started work)))
            (let [job (:job @state)]
              (deliver (:release work) true)
              ;; Keep the UI callback queued until the view's cleanup runs.
              (is (not= ::timeout (deref job 30000 ::timeout)))
              (is (not (future-cancelled? job))))
            (finally
              (deliver (:release work) true)
              (is (= true (deref (:finished work) 30000 :timeout))))))))))

;; Closing a tab interrupts active graph evaluation. Reopening creates a fresh
;; view after the old worker has signalled completion.
(deftest close-active-preview
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [active (atom nil)]
      (try
        (with-manifest-view! project app-view "/packages.archivemanifest"
          (fn [{:keys [state]}]
            (let [work (pause-preview! project "/packages.archivemanifest")]
              (reset! active work)
              (swap! active assoc :job
                     (await-ui! #(when (realized? (:started work))
                                   (:job @state)))))))
        (is (future-cancelled? (:job @active)))
        (is (= true (deref (:finished @active) 30000 :timeout)))
        (g/set-property! (:node @active) :gate nil)
        (with-manifest-view! project app-view "/packages.archivemanifest"
          (fn [{:keys [state]}]
            (is (instance? PackageResolver$Plan (get-in @state [:result :compiled :plan])))))
        (finally
          (when-let [work @active]
            (deliver (:release work) true)
            (is (= true (deref (:finished work) 30000 :timeout)))))))))

;; A slow preview shows progress beside the previous result's resource count.
;; Completing a preview in another tab leaves the first view's progress alone.
(deftest delayed-preview-progress
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/other.archivemanifest"
                              {:packages [{:name "other" :rules [{:name "Data" :path "/extra[.]json"}]}]})
    (workspace/resource-sync! workspace)
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [^Pane parent state preferences]}]
        (let [manifest (project/get-resource-node project "/packages.archivemanifest")
              package (get-in (g/node-value manifest :packages) [1 :node-id])
              _ (g/transact {:undoable false} (app-view/select app-view manifest [package]))
              export-path (await-ui! #(.lookup parent "#liveupdate-export-path"))
              previous (:result @state)
              work (pause-preview! project "/packages.archivemanifest")
              table (resource-table parent)
              tree (table-tree table)
              summary (.lookup parent "#liveupdate-resource-summary")]
          (try
            (await-ui! #(realized? (:started work)))
            (let [spinner (await-ui! #(.lookup parent "#liveupdate-preview-spinner"))]
              (is (identical? (.getParent ^javafx.scene.Node export-path) (.getParent summary)))
              (is (identical? (.getParent summary) (.getParent ^javafx.scene.Node spinner)))
              (is (identical? previous (:result @state)))
              (is (= tree (table-tree table)))
              (let [{second-parent :parent :as second-view} (open-manifest-view! project app-view "/other.archivemanifest" preferences)]
                (try
                  (await-preview! (:state second-view) nil)
                  (await-ui! #(nil? (.lookup ^Pane second-parent "#liveupdate-preview-spinner")))
                  (is (identical? spinner (.lookup parent "#liveupdate-preview-spinner")))
                  (finally
                    (close-manifest-view! second-view))))
              (deliver (:release work) true)
              (await-preview! state previous)
              (await-ui! #(nil? (.lookup parent "#liveupdate-preview-spinner"))))
            (finally
              (deliver (:release work) true)
              (await-ui! #(realized? (:finished work))))))))))

;; Package views show dependency trees; global searches list all supplying
;; packages and rules. Selecting a resource highlights its rules, and the source
;; arrow opens its actual resource through the editor command context.
(deftest graph-preview-tree
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/shared.script")
    (test-util/make-resource! workspace "/shared.go"
                              {:components [{:id "script" :component "/shared.script"}]})
    (doseq [name ["episode" "bonus" "main"]]
      (test-util/make-resource! workspace (str "/" name ".collection")
                                {:name name :instances [{:id "shared" :prototype "/shared.go"}]}))
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "levels"
                                           :rules [{:name "Episodes" :path "/(episode|bonus)[.]collection"}
                                                   {:name "Data" :path "/extra[.]json"}
                                                   {:name "Script" :path "/shared[.]script"}]}
                                          {:name "copy" :container-preset "folder" :rules [{:name "Levels" :package "levels"}]}]
                               :container-presets [{:name "folder" :provider "folder"}]})
    (workspace/resource-sync! workspace)
    (test-util/set-setting! (project/get-resource-node project "/game.project")
                            ["project" "custom_resources"] "/extra.json")
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [parent ^Tab tab]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              packages (g/node-value node :packages)
              table (resource-table parent)
              filter-control ^TextField (.lookup ^Pane parent "#liveupdate-filter")
              clear-button ^Button (.lookup ^Pane parent "#liveupdate-clear-search")
              heading ^Label (.lookup ^Pane parent "#liveupdate-package-heading")
              expected [["/bonus.collectionc" [["/shared.goc" [["/shared.scriptc" []]]]]]
                        ["/episode.collectionc" [["/shared.goc" [["/shared.scriptc" []]]]]]
                        ["/extra.json" []]
                        ["/shared.scriptc" []]]]
          (g/transact {:undoable false} (app-view/select app-view node [(get-in packages [0 :node-id])]))
          (await-ui! #(= expected (table-tree table)))
          (is (= "Package: levels" (.getText heading)))
          (is (false? (.isShowRoot table)))
          (let [^TreeItem collection (first (.getChildren (.getRoot table)))
                ^TreeItem go (first (.getChildren collection))
                ^TreeItem script (first (.getChildren go))
                button (await-ui! #(source-button table "/shared.scriptc"))]
            (.select (.getSelectionModel table) script)
            (is (= #{(get-in packages [0 :rules 0 :node-id]) (get-in packages [0 :rules 2 :node-id])}
                   (set (get (g/node-value project :selected-node-ids-by-resource-node) node))))
            (is (= "Package: levels" (.getText heading)))
            (.clearSelection (.getSelectionModel table))
            (is (identical? button (source-button table "/shared.scriptc"))))
          (.setText filter-control "SHARED.SCRIPT")
          (await-ui! #(= [["/shared.scriptc" []]] (table-tree table)))
          (is (= "Search results" (.getText heading)))
          (is (nil? (.lookup ^Pane parent "#liveupdate-export-path")))
          (let [^TreeItem match (first (.getChildren (.getRoot table)))
                ^TreeTableColumn packages-column (nth (.getColumns table) 1)]
            (is (= ["base" "copy" "levels"] (:packages (.getValue match))))
            (is (= "Base, copy, levels" (.getCellData packages-column match)))
            (is (= #{(get-in packages [0 :rules 0 :node-id])
                     (get-in packages [0 :rules 2 :node-id])
                     (get-in packages [1 :rules 0 :node-id])}
                   (set (:rule-nodes (.getValue match)))))
            (.select (.getSelectionModel table) match))
          (.fire clear-button)
          (await-ui! #(= expected (table-tree table)))
          (is (= "" (.getText filter-control)))
          (is (.isDisabled clear-button))
          (g/transact {:undoable false} (app-view/select app-view node [(get-in packages [1 :node-id])]))
          (await-ui! #(= "Package: copy" (.getText heading)))
          (is (= expected (table-tree table)))
          (is (= "build/packages/copy" (.getText ^Label (.lookup ^Pane parent "#liveupdate-export-path"))))
          (is (nil? (.getSelectedItem (.getSelectionModel table))))
          (g/transact {:undoable false} (app-view/select app-view node [node]))
          (await-ui! #(= "Package: Base" (.getText heading)))
          (is (= [["/shared.goc" [["/shared.scriptc" []]]]] (get (into {} (table-tree table)) "/main.collectionc")))
          (is (not (contains? (into {} (table-tree table)) "/extra.json")))
          (.setText filter-control "episode.collection")
          (await-ui! #(= [["/episode.collectionc" []]] (table-tree table)))
          (is (= ["copy" "levels"] (:packages (.getValue ^TreeItem (first (.getChildren (.getRoot table)))))))
          (.setText filter-control "no-match")
          (await-ui! #(= "0 resources" (.getText ^Label (.lookup ^Pane parent "#liveupdate-resource-summary"))))
          (is (coll/empty? (.getChildren (.getRoot table))))
          (.setText filter-control "shared.script")
          (await-ui! #(= [["/shared.scriptc" []]] (table-tree table)))
          (.fire ^Button (await-ui! #(source-button table "/shared.scriptc")))
          (let [pane (.getTabPane tab)
                source-tab (await-ui! #(let [selected (.getSelectedItem (.getSelectionModel pane))]
                                         (when (not (identical? selected tab)) selected)))
                source-view (editor-tab/view-node-id source-tab)]
            (try
              (is (= (project/get-resource-node project "/shared.script")
                     (g/node-value source-view :resource-node)))
              (finally
                (Event/fireEvent source-tab (Event. Tab/CLOSED_EVENT))
                (.remove (.getTabs pane) source-tab)
                (await-ui! #(nil? (g/node-by-id source-view)))))))))))

;; Whitespace-only search edits preserve selection and the inline source action.
;; Removing the selected resource removes its action and clears selection.
(deftest graph-preview-source-actions
  (test-util/with-scratch-project "test/resources/live_update_project"
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [state parent]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              package (first (g/node-value node :packages))
              rule (get-in package [:rules 1 :node-id])
              table (resource-table parent)
              filter-control ^TextField (.lookup ^Pane parent "#liveupdate-filter")
              clear-button ^Button (.lookup ^Pane parent "#liveupdate-clear-search")]
          (g/transact {:undoable false} (app-view/select app-view node [(:node-id package)]))
          (let [^TreeItem item (await-ui! #(coll/first-where
                                             (fn [^TreeItem item] (= "/extra.json" (:path (.getValue item))))
                                             (.getChildren (.getRoot table))))]
            (.select (.getSelectionModel table) item))
          (await-ui! #(source-button table "/extra.json"))
          (doseq [query [" " ""]]
            (.setText filter-control query)
            (await-ui! #(= (= "" query) (.isDisabled clear-button)))
            (is (some? (source-button table "/extra.json")))
            (is (= "/extra.json" (:path (.getValue ^TreeItem (.getSelectedItem (.getSelectionModel table)))))))
          (let [previous (:result @state)]
            (g/transact (g/set-property rule :path "/episode[.]collection"))
            (await-preview! state previous))
          (await-ui! #(nil? (source-button table "/extra.json")))
          (is (coll/not-any? #(= "/extra.json" (:path %)) (table-rows table)))
          (is (nil? (.getSelectedItem (.getSelectionModel table)))))))))

;; Cut/paste can restore identical content with new rule nodes. Refresh their
;; highlighting without resolving the unchanged dependency graph again.
(deftest graph-preview-pasted-rule-highlighting
  (test-util/with-scratch-project "test/resources/live_update_project"
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [state parent]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              package (first (g/node-value node :packages))
              table (resource-table parent)]
          (g/transact {:undoable false} (app-view/select app-view node [(:node-id package)]))
          (await-ui! #(= "Package: levels" (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
          (let [previous (:result @state)
                original (g/node-value node :save-value)
                data (outline/cut! project [(OutlineIterator. node [2 1])])]
            (outline/paste! project (OutlineIterator. node [2]) data nil)
            (is (= original (g/node-value node :save-value)))
            (let [rule (get-in (g/node-value node :packages) [0 :rules 1 :node-id])
                  compiled (await-preview! state previous)]
              (is (not= (get-in package [:rules 1 :node-id]) rule))
              (is (identical? (:compiled previous) compiled))
              (let [^TreeItem item (await-ui! #(coll/first-where
                                                 (fn [^TreeItem item]
                                                   (= [rule] (:rule-nodes (.getValue item))))
                                                 (.getChildren (.getRoot table))))]
                (.select (.getSelectionModel table) item)
                (is (= [rule] (get (g/node-value project :selected-node-ids-by-resource-node) node)))))))))))

;; Generated editor targets retain their atlas source in package, base, and
;; global views, even though the texture filename differs from Bob's output.
(deftest graph-preview-source-attribution
  (test-util/with-scratch-project "test/resources/live_update_project"
    (io/copy (io/file "test/resources/spine_project/assets/spineboy/images/muzzle01.png")
             (io/file (workspace/file-resource workspace "/test.png")))
    (test-util/make-resource! workspace "/atlas.atlas" {:images [{:image "/test.png"}]})
    (test-util/make-resource! workspace "/atlas.sprite"
                              {:default-animation "test"
                               :material "/builtins/materials/sprite.material"
                               :textures [{:sampler "texture_sampler" :texture "/atlas.atlas"}]})
    (test-util/make-resource! workspace "/main.go"
                              {:components [{:id "sprite" :component "/atlas.sprite"}]})
    (test-util/make-resource! workspace "/main.collection"
                              {:name "main" :instances [{:id "main" :prototype "/main.go"}]})
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "episode" :rules [{:name "Atlas" :path "/atlas[.]atlas"}]}]})
    (workspace/resource-sync! workspace)
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [parent]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              package-node (get-in (g/node-value node :packages) [0 :node-id])
              table (resource-table parent)
              ^TextField filter-control (.lookup ^Pane parent "#liveupdate-filter")]
          (doseq [[selection query heading] [[[package-node] "" "Package: episode"]
                                             [[node] "" "Package: Base"]
                                             [[node] "atlas" "Search results"]]]
            (g/transact {:undoable false} (app-view/select app-view node selection))
            (.setText filter-control query)
            (await-ui! #(= heading (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
            (let [atlas-rows (filterv (fn [{:keys [^String path]}]
                                        (or (= "/atlas.a.texturesetc" path) (.endsWith path ".texturec")))
                                      (table-rows table))]
              (is (= 2 (count atlas-rows)))
              (is (= #{"/atlas.atlas"} (set (mapv :source atlas-rows)))))))))))

;; Source images contribute their atlas outputs to every matching package,
;; while shader includes remain build inputs rather than raw package files.
(deftest preview-matches-bob-source-inputs
  (test-util/with-scratch-project "test/resources/live_update_project"
    (io/copy (io/file "test/resources/spine_project/assets/spineboy/images/muzzle01.png")
             (io/file (workspace/file-resource workspace "/image.png")))
    (test-util/make-resource! workspace "/icons.atlas" {:images [{:image "/image.png"}]})
    (let [include (workspace/file-resource workspace "/includes/common.glsl")]
      (io/make-parents (io/file include))
      (spit include "vec4 color() { return vec4(1.0); }\n"))
    (spit (workspace/file-resource workspace "/includes/readme.txt") "Custom text remains in the package.\n")
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "atlas" :rules [{:name "Atlas" :path "/icons[.]atlas"}]}
                                          {:name "image" :rules [{:name "Image" :path "/image[.]png"}]}
                                          {:name "includes" :rules [{:name "Folder" :path "/includes/.*"}]}]})
    (workspace/resource-sync! workspace)
    (let [bob (build-bob-plan! project {} "/packages.archivemanifest")]
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state]}]
          (let [preview ^PackageResolver$Plan (get-in @state [:result :compiled :plan])]
            (doseq [plan [bob preview]]
              (doseq [name ["atlas" "image"]]
                (is (contains? (.resources ^PackageResolver$Package (get (.packages ^PackageResolver$Plan plan) name))
                               "/icons.a.texturesetc")))
              (is (= #{"/includes/readme.txt"}
                     (set (.resources ^PackageResolver$Package (get (.packages ^PackageResolver$Plan plan) "includes"))))))))))))

;; A bitmap font's texture contributes to the compiled font even after loading
;; the .fnt has released its decoded metadata.
(deftest preview-bitmap-font-texture-input
  (test-util/with-scratch-project "test/resources/reload_unchanged_project"
    (let [manifest-path "/packages.archivemanifest"]
      (test-util/make-resource!
        workspace
        manifest-path
        {:packages [{:name "fonts"
                     :rules [{:name "Font" :path "/non-editable/bitmap-font[.]font"}]}]})
      (workspace/resource-sync! workspace)
      (g/materialize-node!
        (project/get-resource-node project "/non-editable/bitmap-font.fnt"))
      (with-manifest-view! project app-view manifest-path
        (fn check-texture-input [{:keys [state]}]
          (let [^PackageResolver$Plan plan
                (get-in @state [:result :compiled :plan])

                outputs (get (.sourceOutputs plan) "/non-editable/white.png")]
            (is (contains? (set outputs) "/non-editable/bitmap-font.fontc"))))))))

;; Nested GUI templates contribute to their owner's outputs, but dependencies
;; used only to render editor previews must not pull GUIs into font packages.
(deftest preview-matches-bob-gui-inputs
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/inner.gui" {:nodes [{:id "box" :type :type-box}]})
    (test-util/make-resource! workspace "/middle.gui"
                              {:nodes [{:id "inner" :type :type-template :template "/inner.gui"}]})
    (test-util/make-resource! workspace "/outer.gui"
                              {:nodes [{:id "middle" :type :type-template :template "/middle.gui"}]})
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "outer" :rules [{:name "Outer" :path "/outer[.]gui"}]}
                                          {:name "inner" :rules [{:name "Inner" :path "/inner[.]gui"}]}
                                          {:name "font" :rules [{:name "Font" :path "/builtins/fonts/default[.]font"}]}]})
    (workspace/resource-sync! workspace)
    (let [bob (build-bob-plan! project {} "/packages.archivemanifest")]
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state]}]
          (let [preview ^PackageResolver$Plan (get-in @state [:result :compiled :plan])]
            (doseq [^PackageResolver$Plan plan [bob preview]
                    [name expected] {"inner" #{"/inner.guic" "/outer.guic"} "font" #{}}]
              (is (= expected
                     (coll/into-> (.resources ^PackageResolver$Package (get (.packages plan) name)) #{}
                       (filter #(string/ends-with? % ".guic"))))))))))))

;; A nested collection is flattened from compiled content. Selecting its source
;; must not add any parent collection to the same package.
(deftest preview-matches-bob-nested-collections
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/inner.collection" {:name "inner"})
    (test-util/make-resource! workspace "/middle.collection"
                              {:name "middle" :collection-instances [{:id "inner" :collection "/inner.collection"}]})
    (test-util/make-resource! workspace "/outer.collection"
                              {:name "outer" :collection-instances [{:id "middle" :collection "/middle.collection"}]})
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "outer" :rules [{:name "Outer" :path "/outer[.]collection"}]}
                                          {:name "inner" :rules [{:name "Inner" :path "/inner[.]collection"}]}]})
    (workspace/resource-sync! workspace)
    (let [bob (build-bob-plan! project {} "/packages.archivemanifest")]
      (with-manifest-view! project app-view "/packages.archivemanifest"
        (fn [{:keys [state]}]
          (let [preview (get-in @state [:result :compiled :plan])]
            (doseq [^PackageResolver$Plan plan [bob preview]]
              (is (= #{"/inner.collectionc"}
                     (.resources ^PackageResolver$Package (get (.packages plan) "inner")))))))))))

;; Raw custom files can resemble editable resources. Selecting a reference in
;; their text must not move the opaque file out of Base.
(deftest preview-matches-bob-opaque-custom-inputs
  (test-util/with-scratch-project "test/resources/live_update_project"
    (test-util/make-resource! workspace "/extra.go" {})
    (test-util/make-resource! workspace "/data.collection"
                              {:name "data" :instances [{:id "extra" :prototype "/extra.go"}]})
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "extra" :rules [{:name "Extra" :path "/extra[.]go"}]}]})
    (workspace/resource-sync! workspace)
    (let [game-project (test-util/resource-node project "/game.project")]
      (test-util/set-setting! game-project ["project" "custom_resources"] "/data.collection")
      (let [contents {"/game.project" (resource-node/save-data-content (g/node-value game-project :save-data))}
            bob (build-bob-plan! project contents "/packages.archivemanifest")]
        (with-manifest-view! project app-view "/packages.archivemanifest"
          (fn [{:keys [state]}]
            (let [preview (get-in @state [:result :compiled :plan])]
              (doseq [^PackageResolver$Plan plan [bob preview]]
                (is (= #{"/extra.goc"} (.resources ^PackageResolver$Package (get (.packages plan) "extra"))))
                (is (contains? (.base plan) "/data.collection"))))))))))

;; Unloaded collections need a diagnostic whether selected directly by a rule
;; or reached through a collection proxy.
(deftest preview-reports-unloaded-resources
  (let [project-path (test-util/make-temp-project-copy! "test/resources/live_update_packages_project")
        unloaded "/episodes/00/episode.collection"]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/write-defunload-patterns! project-path [unloaded])
      (test-support/with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              project (test-util/setup-project! workspace)
              app-view (test-util/setup-app-view! project)
              manifest-path "/liveupdate.archivemanifest"
              manifest (project/get-resource-node project manifest-path)
              episode-rule (get-in (g/node-value manifest :packages) [2 :rules 0 :node-id])]
          (ui/run-now
            (let [{:keys [^Pane parent state] :as view} (open-manifest-view! project app-view manifest-path (test-util/make-test-prefs))]
              (try
                (await-ui! #(some? (:error @state)))
                (let [error (:error @state)]
                  (is (string/includes? (ex-message error) unloaded))
                  (is (string/includes? (ex-message error) ".defunload"))
                  (await-ui! #(some? (.lookup parent "#liveupdate-diagnostics")))
                  (is (nil? (.lookup parent "#liveupdate-resource-summary")))
                  (test-util/prop! episode-rule :path "/episodes/09/.*[.](collection|txt)")
                  (await-ui! #(when-let [current-error (:error @state)]
                                (not (identical? error current-error))))
                  (is (string/includes? (ex-message (:error @state)) unloaded)))
                (finally
                  (close-manifest-view! view))))))))))

;; Flattening a nested collection must not hide an unloaded input. A failed
;; refresh must also keep the heading and rows tied to the selected package.
(deftest preview-reports-unloaded-nested-collections
  (let [project-path (test-util/make-temp-project-copy! "test/resources/live_update_project")
        inner "/inner.collection"
        manifest-path "/packages.archivemanifest"]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/write-defunload-patterns! project-path [inner])
      (test-support/with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)]
          (test-util/write-file-resource! workspace "/inner.go" {})
          (test-util/write-file-resource! workspace inner {:name "inner" :instances [{:id "object" :prototype "/inner.go"}]})
          (test-util/write-file-resource! workspace "/middle.collection"
            {:name "middle" :collection-instances [{:id "inner" :collection inner}]})
          (test-util/write-file-resource! workspace "/outer.collection"
            {:name "outer" :collection-instances [{:id "middle" :collection "/middle.collection"}]})
          (test-util/write-file-resource! workspace manifest-path
            {:packages [{:name "outer" :rules [{:name "Extra" :path "/extra[.]json"}]}
                        {:name "episode" :rules [{:name "Episode" :path "/episode[.]collection"}]}]})
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                app-view (test-util/setup-app-view! project)
                manifest (project/get-resource-node project manifest-path)
                [outer episode] (g/node-value manifest :packages)
                outer-rule (get-in outer [:rules 0 :node-id])
                episode-rule (get-in episode [:rules 0 :node-id])]
            (is (not (resource-node/loaded? (project/get-resource-node project inner))))
            (with-manifest-view! project app-view manifest-path
              (fn [{:keys [^Pane parent state]}]
                (let [table (resource-table parent)]
                  (g/transact {:undoable false} (app-view/select app-view manifest [outer-rule]))
                  (await-ui! #(= [["/extra.json" []]] (table-tree table)))
                  (test-util/prop! outer-rule :path "/outer[.]collection")
                  (await-ui!
                    (fn []
                      (when-let [^ScrollPane diagnostic (.lookup parent "#liveupdate-diagnostics")]
                        (string/includes? (.getText ^Label (.getContent diagnostic)) inner))))
                  (let [error (:error @state)]
                    (g/transact {:undoable false} (app-view/select app-view manifest [episode-rule]))
                    (await-ui! #(when-let [new-error (:error @state)]
                                  (not (identical? error new-error))))
                    (is (= "Package: episode" (.getText ^Label (.lookup parent "#liveupdate-package-heading"))))
                    (is (coll/empty? (table-tree table)))
                    (is (nil? (.lookup parent "#liveupdate-resource-summary")))))))))))))

;; The preview shows generated Lua provenance without a source link. The next
;; normal build regenerates deleted outputs even with unchanged sources.
(deftest preview-includes-transpiled-modules
  (test-util/with-scratch-project "test/resources/transpile_teal_project"
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "script" :rules [{:name "Main" :path "/main/main[.]script"}]}]})
    (workspace/resource-sync! workspace)
    (ui/run-now
      (let [{:keys [^Pane parent state] :as view} (open-manifest-view!
                                                    project app-view "/packages.archivemanifest" (test-util/make-test-prefs))
            generated (io/file (workspace/project-directory workspace) "build/tr")]
        (letfn [(build! []
                  (let [building
                        (app-view/async-build! project :build-engine false :run-build-hooks false :lint false)]
                    (await-ui! #(future-done? building))
                    (is (nil? (:error @building)))))]
          (try
            (await-ui! #(some? (:error @state)))
            (is (string/includes? (ex-message (:error @state)) "Build the project to preview"))
            (is (not (.exists generated)))
            (build!)
            (await-ui! #(nil? (:error @state)))
            (let [plan ^PackageResolver$Plan (:plan (await-preview! state nil))]
              (is (= #{"/main/main.scriptc" "/modules/mathutils.luac" "/modules/vector.luac"}
                     (set (.resources ^PackageResolver$Package (get (.packages plan) "script"))))))
            (let [table (await-ui! #(resource-table parent))
                  path "/modules/mathutils.luac"]
              (.setText ^TextField (.lookup parent "#liveupdate-filter") path)
              (let [^TreeTableCell cell (await-ui! #(resource-cell table path))]
                (is (nil? (.getGraphic cell)))
                (is (some-> (.getTooltip cell) .getText (string/starts-with? "/modules/mathutils.lua")))))
            (fs/delete-directory! generated)
            (build!)
            (is (.isDirectory generated))
            (finally
              (close-manifest-view! view))))))))

;; An invalid, unused Teal source can fail a build while the archive preview
;; still has a complete dependency graph for its selected resources.
(deftest failed-transpilation-does-not-block-preview
  (test-util/with-scratch-project "test/resources/transpile_teal_project"
    (let [manifest-path "/packages.archivemanifest"]
      (test-util/make-resource! workspace manifest-path
                                {:packages [{:name "script" :rules [{:name "Main" :path "/main/main[.]script"}]}]})
      (workspace/resource-sync! workspace)
      (test-util/set-code-editor-source! (project/get-resource-node project "/main/main.script") "function init(self) end")
      (test-util/set-code-editor-source! (project/get-resource-node project "/modules/textutils.tl") "local function")
      (let [evaluation-context (g/make-evaluation-context)
            game-project (test-util/resource-node project "/game.project")
            result (build/build-project! project game-project {} {} evaluation-context)]
        (is (g/error? (:error result)))
        (ui/run-now (project/update-system-cache-build-targets! evaluation-context)))
      (with-manifest-view! project app-view manifest-path
        (fn [{:keys [state]}]
          (let [plan ^PackageResolver$Plan (get-in @state [:result :compiled :plan])]
            (is (= #{"/main/main.scriptc"} (.resources ^PackageResolver$Package (get (.packages plan) "script"))))))))))

;; Selected shader sources keep raw copies, while used includes select only the
;; compiled program. Unsaved include edits must refresh this attribution even
;; when the compiled shader contents stay the same.
(deftest preview-matches-bob-shader-inputs
  (test-util/with-scratch-project "test/resources/live_update_project"
    (let [color "vec4 make_color() { return vec4(1.0); }\n"
          edited "#include \"/other.glsl\"\n"]
      (doseq [[path content] {"/color.glsl" color
                              "/other.glsl" color
                              "/shared.glsl" "#include \"/color.glsl\"\n"
                              "/custom.fp" "#version 140\n#include \"/shared.glsl\"\nout vec4 color_out;\nvoid main() { color_out = make_color(); }\n"
                              "/custom.vp" "#version 140\nin vec4 position;\nvoid main() { gl_Position = position; }\n"
                              "/custom.cp" "#version 430\nlayout(local_size_x = 1) in;\nvoid main() {}\n"}]
        (spit (workspace/file-resource workspace path) content))
      (test-util/make-resource! workspace "/custom.material"
                                {:name "custom" :vertex-program "/custom.vp" :fragment-program "/custom.fp" :tags ["tile"]})
      (test-util/make-resource! workspace "/packages.archivemanifest"
                                {:packages [{:name "material" :rules [{:name "Material" :path "/custom[.]material"}]}
                                            {:name "shader" :rules [{:name "Shaders" :path "/custom[.](fp|vp|cp)"}]}
                                            {:name "include" :rules [{:name "Include" :path "/shared[.]glsl"}]}
                                            {:name "nested" :rules [{:name "Nested" :path "/color[.]glsl"}]}
                                            {:name "other" :rules [{:name "Other" :path "/other[.]glsl"}]}]})
      (workspace/resource-sync! workspace)
      (let [original-bob (build-bob-plan! project {} "/packages.archivemanifest")
            edited-bob (build-bob-plan! project {"/shared.glsl" edited} "/packages.archivemanifest")]
        (with-manifest-view! project app-view "/packages.archivemanifest"
          (fn [{:keys [state]}]
            (doseq [[bob source] [[original-bob nil] [edited-bob edited]]]
              (when source
                (let [previous (:result @state)]
                  (test-util/set-code-editor-source! (project/get-resource-node project "/shared.glsl") source)
                  (await-preview! state previous)))
              (let [preview ^PackageResolver$Plan (get-in @state [:result :compiled :plan])
                    expected {"material" #{"/custom.materialc" "program"}
                              "shader" #{"/custom.fp" "/custom.vp" "/custom.cp" "program"}
                              "include" #{"program"}
                              "nested" (if source #{} #{"program"})
                              "other" (if source #{"program"} #{})}]
                (doseq [^PackageResolver$Plan plan [bob preview]
                        [name paths] expected]
                  ;; Bob and the editor use different generated program names.
                  (is (= paths
                         (coll/into-> (.resources ^PackageResolver$Package (get (.packages plan) name)) #{}
                           (map #(if (string/ends-with? % ".spc") "program" %))))))))))))))

;; Base keeps deferred content and subtrees disconnected by package placement
;; nested and visible in a compiled project.
(deftest base-preview-tree
  (test-util/with-scratch-project "test/resources/live_update_project"
    (spit (workspace/file-resource workspace "/custom.json") "{}")
    (test-util/make-resource! workspace "/a.script")
    (test-util/make-resource! workspace "/z.go" {:components [{:id "script" :component "/a.script"}]})
    (test-util/make-resource! workspace "/resident.go" {})
    (test-util/make-resource! workspace "/resident.collection"
                              {:name "resident" :instances [{:id "resident" :prototype "/resident.go"}]})
    (test-util/make-resource! workspace "/episode.collection"
                              {:name "episode" :instances [{:id "z" :prototype "/z.go"}]})
    (doseq [name ["episode" "resident"]]
      (test-util/make-resource! workspace (str "/" name ".collectionproxy")
                                {:collection (str "/" name ".collection")}))
    (test-util/make-resource! workspace "/main.go"
                              {:components [{:id "episode" :component "/episode.collectionproxy"}
                                            {:id "resident" :component "/resident.collectionproxy"}]})
    (test-util/make-resource! workspace "/main.collection"
                              {:name "main" :instances [{:id "main" :prototype "/main.go"}]})
    (test-util/make-resource! workspace "/packages.archivemanifest"
                              {:packages [{:name "levels"
                                           :rules [{:name "Episode" :path "/episode[.]collection"}
                                                   {:name "Keep in base" :operation :remove :path "/z[.]go"}]}]})
    (workspace/resource-sync! workspace)
    (test-util/set-setting! (project/get-resource-node project "/game.project")
                            ["project" "custom_resources"] "/custom.json")
    (with-manifest-view! project app-view "/packages.archivemanifest"
      (fn [{:keys [parent]}]
        (let [node (project/get-resource-node project "/packages.archivemanifest")
              table (resource-table parent)]
          (g/transact {:undoable false} (app-view/select app-view node [node]))
          (await-ui! #(= "Package: Base" (.getText ^Label (.lookup ^Pane parent "#liveupdate-package-heading"))))
          (is (= {"/custom.json" []
                  "/main.collectionc" [["/main.goc" [["/episode.collectionproxyc" []]
                                                     ["/resident.collectionproxyc" [["/resident.collectionc" [["/resident.goc" []]]]]]]]]
                  "/z.goc" [["/a.scriptc" []]]}
                 (select-keys (into {} (table-tree table))
                              ["/custom.json" "/main.collectionc" "/z.goc"]))))))))

;; Library manifests expose the same outline and selection with read-only edits,
;; including paste targets for packages, rules, and compression presets.
(deftest library-manifest-read-only
  (test-util/with-project-default-library-directory
    (test-util/with-scratch-project "test/resources/live_update_project"
      (let [uri (URI/create "file:/liveupdate-manifest-test")
            library (test-support/library-file (workspace/project-directory workspace) uri "")]
        (io/make-parents library)
        (with-open [output (ZipOutputStream. (io/output-stream library))]
          (doseq [[path content] [["game.project" "[library]\ninclude_dirs = packages\n"]
                                  ["packages/library.archivemanifest" "packages { name: \"library\" rules { name: \"Data\" path: \"/packages/data[.]json\" } } file_compression_presets { name: \"preset\" } container_presets { name: \"zip\" }"]
                                  ["packages/data.json" "{}"]]]
            (.putNextEntry output (ZipEntry. ^String path))
            (.write output (.getBytes ^String content StandardCharsets/UTF_8))
            (.closeEntry output)))
        (test-util/set-cached-project-dependencies! workspace [uri])
        (workspace/resource-sync! workspace)
        (let [node (project/get-resource-node project "/packages/library.archivemanifest")
              base (:node-id (first (:children (g/node-value node :node-outline))))
              package (first (g/node-value node :packages))
              rule (first (:rules package))
              preset (:node-id (first (g/node-value node :file-presets)))
              container (:node-id (first (g/node-value node :container-presets)))]
          (is (get-in (g/node-value container :_properties) [:properties :zip-level :read-only?]))
          (is (get-in (g/node-value preset :_properties) [:properties :lz4-level :read-only?]))
          (is (= #{"/packages/data.json"} (g/node-value node :selected-paths)))
          (is (g/node-value node :read-only))
          (is (get-in (g/node-value node :_properties) [:properties :output-directory :read-only?]))
          (is (:read-only (g/node-value (:node-id package) :node-outline)))
          (is (:read-only (g/node-value (:node-id rule) :node-outline)))
          (is (get-in (g/node-value (:node-id package) :_properties) [:properties :container-preset :read-only?]))
          (is (get-in (g/node-value (:node-id package) :_properties) [:properties :file-compression-preset :read-only?]))
          (is (get-in (g/node-value base :_properties) [:properties :file-compression-preset :read-only?]))
          (is (get-in (g/node-value (:node-id rule) :_properties) [:properties :path :read-only?]))
          (ui/run-now
            (doseq [prop-kw [:operation :target :no-match]]
              (let [property (get-in (properties/coalesce [(g/node-value (:node-id rule) :_properties)]) [:properties prop-kw])
                    component (fx/create-component (properties-view/make-control-view property {} @test-util/localization))]
                (try
                  (is (.isDisabled ^Pane (fx/instance component)))
                  (finally
                    (fx/delete-component component))))))
          (doseq [selected [node (:node-id package) (:node-id rule)]
                  command [:edit.add-embedded-component :edit.reorder-up :edit.reorder-down]]
            (is (false? (test-util/handler-enabled? command
                                                    [{:name :workbench :env {:selection [selected]}}] nil))))
          (let [editable (project/get-resource-node project "/packages.archivemanifest")
                original (g/node-value node :save-value)]
            (doseq [[source-path target-path] [[[2] []] [[2 0] [2]] [[1 0 0] [1 0]] [[1 1 0] [1 1]]]]
              (let [data (outline/copy project [(OutlineIterator. node source-path)])
                    target (OutlineIterator. node target-path)]
                (is (outline/paste? project (OutlineIterator. editable target-path) data))
                (is (false? (outline/paste? project target data)))
                (outline/paste! project target data nil)
                (is (= original (g/node-value node :save-value)))))))))))
