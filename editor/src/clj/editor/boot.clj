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

(ns editor.boot
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.stacktrace :as stack]
            [clojure.tools.cli :as cli]
            [editor.analytics :as analytics]
            [editor.connection-properties :refer [connection-properties]]
            [editor.dialogs :as dialogs]
            [editor.error-reporting :as error-reporting]
            [editor.fs :as fs]
            [editor.gl :as gl]
            [editor.launcher :as launcher]
            [editor.localization :as localization]
            [editor.os :as os]
            [editor.prefs :as prefs]
            [editor.progress :as progress]
            [editor.system :as system]
            [editor.ui :as ui]
            [editor.updater :as updater]
            [editor.welcome :as welcome]
            [service.log :as log]
            [util.coll :as coll]
            [util.path :as path]
            [util.repo :as repo])
  (:import [com.defold.editor MacOSDockMenu Shutdown]
           [com.dynamo.bob.archive EngineVersion]
           [java.time Instant]
           [java.util Arrays]
           [javax.imageio ImageIO]))

(set! *warn-on-reflection* true)

(def namespace-counter (atom 0))
(def namespace-progress-reporter (atom nil))

(alter-var-root
  (var clojure.core/load-lib)
  (fn [core-load-lib-fn]
    (fn [prefix lib & options]
      (when-let [progress-reporter @namespace-progress-reporter]
        (let [pos (swap! namespace-counter inc)
              msg (localization/message
                    "progress.initializing-editor"
                    {"lib" (if prefix
                             (str prefix "." lib)
                             (str lib))})]
          (progress-reporter
            #(progress/jump % pos msg))))
      (apply core-load-lib-fn prefix lib options))))

(defn- open-project!
  [namespace-loader user-prefs localization cli-options updater project newly-created?]
  (let [headless (system/defold-headless?)
        project-file (io/file project)
        project-dir (.getParentFile project-file)

        updater
        (some-> updater
                (update :restart-arguments conj "--" (.getAbsolutePath project-file)))]
    (letfn [(load-project! [render-project-progress! report-namespace-progress!]
              (let [project-prefs (prefs/project project-dir user-prefs)]
                (when-not headless
                  (welcome/add-recent-project! project-prefs project-file))
                (reset! namespace-progress-reporter report-namespace-progress!)

                ;; Ensure that namespace loading has completed.
                @namespace-loader

                ;; Disable namespace progress reporting after the built-in
                ;; namespaces finish loading. Reporting progress from plugin
                ;; namespaces would "roll back" the progress bar.
                (reset! namespace-progress-reporter nil)
                (log/info :message "Finished loading editor namespaces." :namespace-counter @namespace-counter)

                ;; Initialize the system and load the project.
                (let [localization
                      (or localization
                          (localization/make-editor project-prefs error-reporting/report-exception!))

                      system-config
                      ((resolve `editor.shared-editor-settings/load-project-system-config) project-dir localization)]
                  (when-not headless
                    ((resolve `editor.boot-open-project/initialize-systems!) project-prefs))
                  ((resolve `editor.boot-open-project/initialize-project!) system-config)
                  ((resolve `editor.boot-open-project/open-project!)
                   project-file project-prefs localization cli-options render-project-progress! updater newly-created?))))]
      (if headless
        (load-project! progress/null-render-progress! nil)
        (dialogs/make-load-project-dialog
          localization
          (fn render-load-progress! [render-progress!]
            (let [;; Count namespaces after loading to calibrate this value.
                  ;; Connecting a REPL skews the result.
                  namespace-progress
                  (progress/make (localization/message "progress.loading-editor") 2867)

                  render-namespace-progress!
                  (progress/nest-render-progress
                    render-progress!
                    (progress/make (localization/message "progress.loading") 5 0)
                    1)

                  render-project-progress!
                  (progress/nest-render-progress
                    render-progress!
                    (progress/make (localization/message "progress.loading") 5 1)
                    4)]
              (load-project! render-project-progress! #(render-namespace-progress! (% namespace-progress))))))))))

(defn notify-user
  [localization ex-map sentry-id-promise]
  (when (.isShowing (ui/main-stage))
    (ui/run-now
      (dialogs/make-unexpected-error-dialog ex-map sentry-id-promise localization))))

(defn- set-sha1-revisions-from-repo! []
  ;; Use the sha1 of the HEAD commit as the editor revision.
  (when (coll/empty? (system/defold-editor-sha1))
    (when-some [editor-sha1 (repo/detect-editor-sha1)]
      (system/set-defold-editor-sha1! editor-sha1)))

  ;; If we don't have an engine sha1 specified, use the sha1 from Bob.
  (when (coll/empty? (system/defold-engine-sha1))
    (system/set-defold-engine-sha1! EngineVersion/sha1)))

(defn disable-imageio-cache!
  []
  ;; Disabling ImageIO cache speeds up reading images from disk significantly
  (ImageIO/setUseCache false))

(extend-type MacOSDockMenu
  localization/Localizable
  (apply-localization [dock-menu label]
    (.setLabel dock-menu label)))

(defn- install-dock-menu! [localization]
  (when (os/is-mac-os?)
    (try
      (localization/localize!
        (MacOSDockMenu/install #(ui/run-later (launcher/start!)))
        localization
        (localization/message "menu.dock.new-window"))
      (catch Exception e
        (log/warn :message "Failed to install macOS Dock menu."
                  :exception e)))))

(def cli-options
  ;; Path to preference file, mainly used for testing
  [["-prefs" "--preferences PATH" "Path to preferences file"]
   ["-p" "--port PORT" "Editor server port" :default 0 :parse-fn ^[String] Long/valueOf]
   [nil "--headless" "Start without UI or a display"]])

(defn write-installations-json! [launcher-path resources-path]
  (try
    (let [os (os/os)
          launcher-path (str (path/real launcher-path))
          registry-path (path/of
                          (case os
                            :macos (fs/evaluate-path "~/Library/Application Support")
                            :linux (or (fs/evaluate-path "$XDG_STATE_HOME")
                                       (fs/evaluate-path "~/.local/state"))
                            :win32 (or (fs/evaluate-path "$LOCALAPPDATA")
                                       (fs/evaluate-path "~/AppData/Local")))
                          "Defold"
                          "installations.json")]
      (path/atomic-replace!
        registry-path
        (fn write-installations-json-temp-file [temp-path]
          (with-open [writer (io/writer temp-path :encoding "UTF-8")]
            (-> (when (path/exists? registry-path)
                  (try
                    (with-open [reader (io/reader registry-path :encoding "UTF-8")]
                      (json/read reader :key-fn keyword))
                    (catch Exception _)))
                (coll/into->
                  [{:launcherPath launcher-path
                    :installPath (str (case os
                                        :macos (path/real resources-path "../..")
                                        (:linux :win32) (path/real resources-path)))
                    :lastLaunchedAt (str (Instant/now))}]
                  (remove #(= launcher-path (:launcherPath %))))
                (json/write writer))))))
    (catch Exception e
      (log/warn :message "Failed to write installations.json." :exception e))))

(defn- start-desktop-services! [user-prefs localization {:keys [preferences port]}]
  (let [analytics-url (:analytics-url connection-properties)
        analytics-send-interval 300

        client-id
        (analytics/start! analytics-url localization analytics-send-interval)]
    (when-not (system/defold-dev?)
      (when-let [launcher-path (system/defold-launcherpath)]
        (when-let [resources-path (system/defold-resourcespath)]
          (write-installations-json! launcher-path resources-path))))
    (Shutdown/addShutdownAction analytics/shutdown!)
    (error-reporting/setup-error-reporting!
      {:notifier {:notify-fn (partial notify-user localization)}
       :sentry (-> connection-properties
                   :sentry
                   (assoc :user {:id client-id}))}))
  (install-dock-menu! localization)
  (when-let [support-error (gl/gl-support-error)]
    (when (= (dialogs/make-gl-support-error-dialog support-error localization) :quit)
      (System/exit -1)))
  (let [restart-arguments
        (cond-> []
          preferences (conj "--preferences" (str (path/absolute preferences)))
          (not= 0 port) (conj "--port" (str port)))]
    (when-let [updater (updater/start! user-prefs restart-arguments)]
      (updater/delete-backup-files! updater)
      updater)))

;; Java's EditorApplication reaches this entry point via editor.bootloader/main.
(defn main [args namespace-loader]
  (when (system/defold-dev?)
    (set-sha1-revisions-from-repo!))
  (let [{:keys [options arguments errors]}
        (cli/parse-opts (Arrays/asList args) cli-options)

        headless (system/defold-headless?)
        project-file (some-> arguments first io/file .getAbsoluteFile)]
    (when headless
      (when-let [errors (coll/not-empty errors)]
        (throw (IllegalArgumentException. ^String (coll/join-to-string \newline errors))))
      (when-not (= 1 (count arguments))
        (throw (IllegalArgumentException. "Headless mode requires a game.project path.")))
      (when-not (and (.isFile project-file) (= "game.project" (.getName project-file)))
        (throw (IllegalArgumentException. "Headless mode requires an existing game.project file."))))

    (disable-imageio-cache!)
    (let [user-prefs
          (if-let [prefs-path (:preferences options)]
            (prefs/global prefs-path)
            (prefs/global))

          localization
          (when-not headless
            (localization/make-editor user-prefs error-reporting/report-exception!))

          updater
          (when-not headless
            (start-desktop-services! user-prefs localization options))

          open-project
          (partial open-project! namespace-loader user-prefs localization options updater)]
      (when headless
        (error-reporting/setup-error-reporting! {}))
      (cond
        headless
        (open-project project-file false)

        (and project-file (.exists project-file))
        ;; Let Start.java close the splash after boot returns, before the
        ;; project-loading dialog enters its nested JavaFX event loop.
        (ui/run-later
          (try
            (open-project project-file false)
            (catch Throwable error
              (log/error :exception error)
              (stack/print-stack-trace error)
              (.flush *out*)
              ;; note - i'm not sure System/exit is a good idea here. it
              ;; means that failing to open one project causes the whole
              ;; editor to quit, maybe losing unsaved work in other open
              ;; projects.
              (System/exit -1))))

        :else
        (ui/run-later
          (welcome/show-welcome-dialog! user-prefs localization updater open-project))))))
