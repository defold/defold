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

(ns editor.boot-open-project
  (:require [clojure.java.io :as io]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.archive-manifest-view :as archive-manifest-view]
            [editor.asset-browser :as asset-browser]
            [editor.beta :as beta]
            [editor.breakpoints-view :as breakpoints-view]
            [editor.build-errors-view :as build-errors-view]
            [editor.changes-view :as changes-view]
            [editor.cljfx-form-view :as cljfx-form-view]
            [editor.code.view :as code-view]
            [editor.command-requests :as command-requests]
            [editor.console :as console]
            [editor.curve-view :as curve-view]
            [editor.debug-view :as debug-view]
            [editor.defold-project :as project]
            [editor.dialogs :as dialogs]
            [editor.disk :as disk]
            [editor.doc :as doc]
            [editor.editor-extensions :as extensions]
            [editor.editor-extensions.server :as ext.server]
            [editor.engine-profiler :as engine-profiler]
            [editor.git :as git]
            [editor.gl.shader :as shader]
            [editor.hot-reload :as hot-reload]
            [editor.html-view :as html-view]
            [editor.http-server.prefs :as http-server.prefs]
            [editor.icons :as icons]
            [editor.localization :as localization]
            [editor.lsp :as lsp]
            [editor.lsp.project :as lsp.project]
            [editor.mouse-binding :as mouse-binding]
            [editor.notifications :as notifications]
            [editor.notifications-view :as notifications-view]
            [editor.os :as os]
            [editor.outline-view :as outline-view]
            [editor.pipeline.bob :as bob]
            [editor.prefs :as prefs]
            [editor.properties-view :as properties-view]
            [editor.resource :as resource]
            [editor.resource-types :as resource-types]
            [editor.scene :as scene]
            [editor.scene-visibility :as scene-visibility]
            [editor.search-results-view :as search-results-view]
            [editor.shared-editor-settings :as shared-editor-settings]
            [editor.system :as system]
            [editor.targets :as targets]
            [editor.ui :as ui]
            [editor.ui.updater :as ui.updater]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [service.log :as log]
            [service.smoke-log :as slog]
            [util.coll :as coll]
            [util.debug-util :as du]
            [util.http-server :as http-server])
  (:import [java.io File]
           [javafx.scene Node Scene]
           [javafx.scene.control MenuBar SplitPane Tab TabPane TreeView]
           [javafx.scene.input DragEvent InputEvent KeyCombination KeyEvent MouseEvent]
           [javafx.scene.layout StackPane]
           [javafx.stage Stage]))

(set! *warn-on-reflection* true)

(def the-root (atom nil))

(defn initialize-systems! [prefs]
  (mouse-binding/set-user-overrides! (prefs/get prefs [:window :mouse-bindings]))
  (code-view/initialize! prefs))

(defn initialize-project! [system-config]
  (when (nil? @the-root)
    (g/initialize! (assoc system-config :cache-retain? project/cache-retain?))))

(defn- setup-workspace! [project-path build-settings workspace-config localization]
  (let [workspace (workspace/make-workspace project-path build-settings workspace-config localization)]
    (g/transact
      {:undoable false}
      (concat
        (code-view/register-view-types workspace)
        (scene/register-view-types workspace)
        (cljfx-form-view/register-view-types workspace)
        (html-view/register-view-types workspace)
        (archive-manifest-view/register-view-types workspace)))

    (workspace/clean-editor-plugins! workspace)
    (resource-types/register-resource-types! workspace)
    (workspace/load-build-cache! workspace)
    workspace))

(defn- find-tab [^TabPane tabs id]
  (some #(and (= id (.getId ^Tab %)) %) (.getTabs tabs)))

(defn- clean-up-resource-prefs [prefs changes]
  (let [moved (reduce (fn [settings [old new]]
                        (let [old-path-key (:project-path old)
                              new-path-key (:project-path new)]
                          (if-let [entry (get-in settings [:settings old-path-key])]
                            (-> settings
                                (update :settings dissoc old-path-key)
                                (update :settings assoc new-path-key entry)
                                (update :moved conj old-path-key))
                            settings)))
                      {:settings (prefs/get prefs [:scene :resource-settings])
                       :moved #{}}
                      (:moved changes))
        updated-settings (reduce (fn [settings entry]
                                   (let [path-key (:project-path entry)]
                                     (if (and (contains? settings path-key)
                                              (not (contains? (:moved moved) path-key)))
                                       (dissoc settings path-key)
                                       settings)))
                                 (:settings moved)
                                 (:removed changes))]
    (prefs/set! prefs [:scene :resource-settings] updated-settings)))

(defn- prune-resource-prefs! [prefs workspace]
  (let [basis (g/now)
        settings (prefs/get prefs [:scene :resource-settings])
        pruned (into {} (filter (fn [[path-key _]] (workspace/find-resource basis workspace path-key))) settings)]
    (prefs/set! prefs [:scene :resource-settings] pruned)))

(defn- handle-resource-changes! [app-scene tab-panes open-views changes-view]
  (ui/user-data! app-scene ::ui/refresh-requested? true)
  (app-view/remove-invalid-tabs! tab-panes open-views)
  (changes-view/refresh! changes-view))

(defn- init-pending-update-indicator! [^Stage stage link project changes-view updater localization]
  (let [render-reload-progress! (app-view/make-render-task-progress :resource-sync)
        render-save-progress! (app-view/make-render-task-progress :save-all)
        render-download-progress! (app-view/make-render-task-progress :download-update)
        install-and-restart! (fn install-and-restart! []
                               (ui/disable-ui!)
                               (disk/async-save!
                                 render-reload-progress!
                                 render-save-progress!
                                 project/dirty-save-data
                                 project
                                 nil ; Use nil for changes-view to skip refresh.
                                 (fn [successful?]
                                   (if successful?
                                     (ui.updater/install-and-restart! stage updater localization)
                                     (do (ui/enable-ui!)
                                         (changes-view/refresh! changes-view))))))]
    (ui.updater/init! stage link project updater install-and-restart! render-download-progress! localization)))

(defn- show-tracked-internal-files-warning! [localization]
  (dialogs/make-info-dialog
    localization
    {:title (localization/message "dialog.tracked-internal-files.title")
     :size :large
     :icon :icon/triangle-error
     :header (localization/message "dialog.tracked-internal-files.header")
     :content {:pref-row-count 6
               :wrap-text true
               :text (localization/message "dialog.tracked-internal-files.content")}}))

(def ^:private interaction-event-types
  #{DragEvent/DRAG_DONE
    KeyEvent/KEY_PRESSED
    KeyEvent/KEY_RELEASED
    MouseEvent/MOUSE_PRESSED
    MouseEvent/MOUSE_RELEASED})

(defn- restrict-headless-routes [routes]
  (coll/pair-map-by
    key
    (fn restrict-route [[path methods]]
      (if (contains? #{"/bob" "/command/compile" "/command/clean-build" "/command/fetch-libraries" "/command/reload-extensions"} path)
        methods
        (update-vals
          methods
          (constantly
            (fn unavailable-in-headless-mode [_request]
              (http-server/response 501 "This operation is unavailable in headless mode.\n"))))))
    routes))

(defn- load-stage! [workspace project prefs localization project-path cli-options updater newly-created?]
  (let [^StackPane root (ui/load-fxml "editor.fxml")
        stage (ui/make-stage)
        scene (Scene. root)]
    (ui/install-external-drag-guard! scene)
    (ui/set-main-stage stage)
    (.setScene stage scene)

    (.setFullScreenExitKeyCombination stage KeyCombination/NO_MATCH)
    (app-view/restore-window-dimensions stage prefs)

    (ui/show! stage localization)
    (targets/start)

    (let [^MenuBar menu-bar    (.lookup root "#menu-bar")
          ^Node menu-bar-space (.lookup root "#menu-bar-space")
          editor-tabs-split    (.lookup root "#editor-tabs-split")
          right-split          (.lookup root "#right-split")
          ^TabPane tool-tabs   (.lookup root "#tool-tabs")
          ^TreeView assets     (.lookup root "#assets")
          console-tab          (first (.getTabs tool-tabs))
          console-grid-pane    (.lookup root "#console-grid-pane")
          workbench            (.lookup root "#workbench")
          notifications        (.lookup root "#notifications")
          [app-view ui-timer]  (app-view/make-app-view project stage menu-bar editor-tabs-split right-split tool-tabs prefs localization)
          scene-visibility     (scene-visibility/make-scene-visibility-node! prefs app-view)
          outline-view         (outline-view/make-outline-view project app-view localization)
          asset-browser        (asset-browser/make-asset-browser workspace assets prefs localization)
          open-resource        (partial app-view/open-resource! app-view prefs localization project)
          console-view         (console/make-console! workspace console-tab console-grid-pane open-resource prefs localization)
          _                    (shader/init-failure-line-reporter! console/append-console-line!)
          _                    (notifications-view/init! (g/node-value workspace :notifications) notifications localization)
          build-errors-view    (build-errors-view/make-build-errors-view (.lookup root "#build-errors-tree")
                                                                         localization
                                                                         (fn [resource selected-node-ids opts]
                                                                           (when (open-resource resource opts)
                                                                             (app-view/select! app-view selected-node-ids))))
          search-results-view  (search-results-view/make-search-results-view! (.lookup root "#search-results-container")
                                                                              open-resource)
          properties-view      (properties-view/make-properties-view workspace project app-view search-results-view prefs)
          changes-view         (changes-view/make-changes-view workspace prefs localization (.lookup root "#changes-container")
                                                               (fn [changes-view moved-files]
                                                                 (app-view/async-reload! app-view changes-view workspace moved-files)))
          git                  (g/node-value changes-view :git)
          curve-tab            (find-tab tool-tabs "curve-editor-tab")
          curve-view           (curve-view/make-view! app-view
                                                      (.lookup root "#curve-editor-container")
                                                      (.lookup root "#curve-editor-list")
                                                      (.lookup root "#curve-editor-view")
                                                      localization
                                                      {:tab curve-tab})
          debug-view           (debug-view/make-view! app-view
                                                      project
                                                      root
                                                      open-resource
                                                      (partial app-view/debugger-state-changed! scene tool-tabs)
                                                      localization)

          breakpoints-view (breakpoints-view/make-breakpoints-view workspace project open-resource prefs (.lookup root "#breakpoints-container"))
          token (web-server/make-token)
          server-handler (web-server/make-dynamic-handler
                           (into []
                                 cat
                                 [(web-server/built-in-routes project)
                                  (ext.server/routes project token)
                                  (engine-profiler/routes)
                                  (console/routes console-view)
                                  (hot-reload/routes workspace)
                                  (bob/routes project)
                                  (cond-> (merge
                                            (scene/routes project app-view)
                                            (command-requests/router
                                              root
                                              localization
                                              (app-view/make-render-task-progress :resource-sync)
                                              token
                                              (fn invoke-bob! [options commands]
                                                (app-view/invoke-bob! app-view project changes-view build-errors-view prefs options commands))))
                                    (system/defold-headless?)
                                    restrict-headless-routes)
                                  (doc/routes)
                                  (http-server.prefs/routes prefs)]))
          server-port (:port cli-options)
          web-server (if (system/defold-headless?)
                       (http-server/start! server-handler :host "127.0.0.1" :port server-port)
                       (try
                         (http-server/start! server-handler :port server-port)
                         (catch Exception e
                           (let [server (http-server/start! server-handler)]
                             (notifications/show!
                               (workspace/notifications workspace)
                               {:type :warning
                                :message (localization/message
                                           "notification.web-server.port-fallback.warning"
                                           {"requested" server-port
                                            "reason" (.getMessage e)
                                            "fallback" (http-server/port server)})})
                             server))))
          port-file-content (str (http-server/port web-server))
          port-file (doto (io/file project-path ".internal" "editor.port")
                      (io/make-parents)
                      (spit port-file-content))
          token-file (doto (io/file project-path ".internal" "editor.token")
                       (io/make-parents)
                       (spit token))]
      (localization/localize! (.lookup root "#assets-pane") localization (localization/message "pane.assets"))
      (localization/localize! (.lookup root "#changed-files-titled-pane") localization (localization/message "pane.changed-files"))
      (localization/localize! (.lookup root "#status-label") localization (localization/message "progress.ready"))
      (localization/localize! console-tab localization (localization/message "pane.console"))
      (localization/localize! curve-tab localization (localization/message "pane.curve-editor"))
      (localization/localize! (find-tab tool-tabs "breakpoints-tab") localization (localization/message "pane.breakpoints"))
      (localization/localize! (find-tab tool-tabs "build-errors-tab") localization (localization/message "pane.build-errors"))
      (localization/localize! (find-tab tool-tabs "search-results-tab") localization (localization/message "pane.search-results"))

      (.addShutdownHook
        (Runtime/getRuntime)
        (Thread.
          (fn []
            ;; Content might change if another editor is open in the same project
            ;; In that case, we let the other instance to clean up the files
            (when (and (.exists port-file) (= port-file-content (slurp port-file)))
              (.delete port-file))
            (when (and (.exists token-file) (= token (slurp token-file)))
              (.delete token-file)))))
      (.addEventFilter ^StackPane (.lookup root "#overlay") MouseEvent/ANY ui/ignore-event-filter)
      (ui/add-application-focused-callback! :main-stage app-view/handle-application-focused! app-view changes-view workspace prefs)
      (ui/add-application-unfocused-callback! :main-stage-unfocused app-view/handle-application-unfocused! app-view changes-view project prefs)
      (lsp/set-render-progress! (lsp/get-lsp) (app-view/make-render-task-progress :language-server))
      (project/update-language-servers! project prefs {:project-language-server (lsp.project/language-server project)})
      (app-view/reload-extensions! app-view project :all workspace changes-view build-errors-view prefs localization web-server)

      (when updater
        (let [update-link (.lookup root "#update-link")]
          (init-pending-update-indicator! stage update-link project changes-view updater localization)))

      (beta/suggest! beta/session (beta/release-source) stage (workspace/notifications workspace) project git prefs localization (app-view/make-render-task-progress :beta-check))

      ;; The menu-bar-space element should only be present if the menu-bar element is not.
      (let [collapse-menu-bar? (and (os/is-mac-os?)
                                    (.isUseSystemMenuBar menu-bar))]
        (.setVisible menu-bar-space collapse-menu-bar?)
        (.setManaged menu-bar-space collapse-menu-bar?))

      (workspace/add-resource-listener! workspace 0
                                        (reify resource/ResourceListener
                                          (handle-changes [_ changes _]
                                            (let [open-views (g/node-value app-view :open-views)
                                                  panes (.getItems ^SplitPane editor-tabs-split)]
                                              (handle-resource-changes! scene panes open-views changes-view)
                                              (clean-up-resource-prefs prefs changes)))))

      (.addEventFilter scene
        InputEvent/ANY
        (ui/event-handler e
          (when (contains? interaction-event-types (.getEventType ^InputEvent e))
            (ui/user-data! scene ::ui/refresh-requested? true))))

      (ui/observe (.focusedProperty stage)
                  (fn [_ _ focused]
                    (when focused
                      (ui/user-data! scene ::ui/refresh-requested? true))))

      (ui/user-data! scene ::ui/refresh-requested? true)

      (ui/on-closing!
        stage
        (fn on-close-request [_]
          (let [quit-action
                (cond
                  (ui/ui-disabled?)
                  :cancel

                  (coll/empty? (project/dirty-save-data project))
                  :quit

                  ;; Auto-save is enabled: save changes and then close without
                  ;; prompting.
                  (prefs/get prefs [:workflow :save-on-app-focus-lost])
                  :save-and-quit

                  :else
                  (dialogs/make-confirmation-dialog
                    localization
                    {:title (localization/message "dialog.quit-defold.title")
                     :icon :icon/circle-question
                     :size :large
                     :header (localization/message "dialog.quit-defold.header")
                     :buttons [{:text (localization/message "dialog.quit-defold.button.cancel")
                                :cancel-button true
                                :result :cancel}
                               {:text (localization/message "dialog.quit-defold.button.quit")
                                :variant :danger
                                :result :quit}
                               {:text (localization/message "dialog.quit-defold.button.save-and-quit")
                                :default-button true
                                :result :save-and-quit}]}))]
            (case quit-action
              :save-and-quit
              (do
                (ui/disable-ui!)
                (letfn [(save! [retry-allowed]
                          (app-view/async-save!
                            app-view
                            changes-view
                            project
                            prefs
                            project/dirty-save-data
                            (fn save-completed! [successful _render-reload-progress! _render-save-progress!]
                              (let [remaining-changes
                                    (when successful
                                      (coll/not-empty (project/dirty-save-data project)))]
                                ;; A save already in progress may have taken its
                                ;; snapshot before the latest edits.
                                (if (and retry-allowed remaining-changes)
                                  (save! false)
                                  (do
                                    (ui/enable-ui!)
                                    (when (and successful (not remaining-changes))
                                      (app-view/store-window-state! stage prefs)
                                      (ui/close! stage))))))))]
                  (save! true))
                false)

              :quit
              (do
                (app-view/store-window-state! stage prefs)
                true)

              false))))

      (ui/on-closed! stage (fn [_]
                             (http-server/stop! web-server)
                             (ui/remove-application-focused-callback! :main-stage)
                             (ui/remove-application-unfocused-callback! :main-stage-unfocused)

                             ;; TODO: This takes a long time in large projects.
                             ;; Disabled for now since we don't really need to
                             ;; delete the project node until we support project
                             ;; switching.
                             #_(g/transact (g/delete-node project))))

      (let [context-env {:app-view            app-view
                         :project             project
                         :prefs               prefs
                         :localization        localization
                         :workspace           (g/node-value project :workspace)
                         :outline-view        outline-view
                         :web-server          web-server
                         :updater             updater
                         :build-errors-view   build-errors-view
                         :console-view        console-view
                         :scene-visibility    scene-visibility
                         :search-results-view search-results-view
                         :changes-view        changes-view
                         :main-stage          stage
                         :asset-browser       asset-browser
                         :debug-view          debug-view
                         :tool-tab-pane       tool-tabs}
            dynamics {:active-resource [:app-view :active-resource]}]
        (ui/context! root :global context-env (ui/->selection-provider assets) dynamics)
        (ui/context! workbench :workbench context-env (app-view/->selection-provider app-view) dynamics))
      (g/transact
        {:undoable false}
        (concat
          (for [label [:outline-selection-by-resource-node :selected-node-ids-by-resource-node :selected-node-properties-by-resource-node :sub-selections-by-resource-node]]
            (g/connect project label app-view label))
          (g/connect project :_node-id app-view :project-id)
          (g/connect app-view :outline-selection outline-view :selection)
          (g/connect app-view :hidden-node-outline-key-paths outline-view :hidden-node-outline-key-paths)
          (g/connect app-view :active-resource asset-browser :active-resource)
          (g/connect app-view :active-resource-node+type scene-visibility :active-resource-node+type)
          (g/connect app-view :active-scene scene-visibility :active-scene)
          (g/connect outline-view :pane-desc app-view :outline-pane-desc)
          (g/connect outline-view :tree-selection scene-visibility :outline-selection)
          (g/connect properties-view :_node-id app-view :properties-view)
          (g/connect properties-view :pane-desc app-view :properties-pane-desc)
          (g/connect scene-visibility :_node-id app-view :scene-visibility)
          (g/connect scene-visibility :hidden-renderable-tags app-view :hidden-renderable-tags)
          (g/connect scene-visibility :outline-name-paths outline-view :outline-name-paths)
          (g/connect scene-visibility :hidden-node-outline-key-paths app-view :hidden-node-outline-key-paths)
          (for [label [:active-resource-node :active-outline :open-resource-nodes :outline-active]]
            (g/connect app-view label outline-view label))
          (let [auto-pulls [[app-view :refresh-tab-panes]
                            [asset-browser :tree-view]
                            [curve-view :update-list-view]
                            [debug-view :update-available-controls]
                            [debug-view :update-call-stack]
                            [breakpoints-view :breakpoints-anchor-pane]]]
            (g/update-property app-view :auto-pulls into auto-pulls))))

      (reset! the-root root)

      (ui/run-later
        ;; These functions need a layout pass before they can do their work. The
        ;; Layout pass ensures we can get the valid dimensions of the controls.
        (app-view/restore-hidden-panes! scene prefs)

        ;; The nested run-later fixes restore on Linux, by forcing an additional
        ;; layout pass.
        (ui/run-later
          (app-view/restore-split-positions! scene prefs)

          ;; If the project was just created, we automatically open the readme.
          (if newly-created?
            (when-some [readme-resource (workspace/find-resource (g/now) workspace "/README.md")]
              (open-resource readme-resource))
            (app-view/restore-tabs-from-prefs! app-view prefs localization workspace project))

          ;; The first time a given editor version is opened, surface its bundled
          ;; release notes (once per version; the set tracks every opened version).
          (let [version (system/defold-version)
                opened (prefs/get prefs [:versioning :opened-versions])]
            (when (and version (not (contains? opened version)))
              (ui/run-later
                (app-view/open-release-notes-tab! app-view localization project))
              (prefs/set! prefs [:versioning :opened-versions] (conj opened version))))

          (breakpoints-view/restore-breakpoints! project prefs)

          ;; Ensure .gitignore is configured to ignore build output and metadata
          ;; files.
          (let [gitignore-was-modified (git/ensure-gitignore-configured! git)]
            (when gitignore-was-modified
              (changes-view/refresh! changes-view)
              (dialogs/make-info-dialog
                localization
                {:title (localization/message "dialog.gitignore-updated.title")
                 :icon :icon/circle-info
                 :header (localization/message "dialog.gitignore-updated.header")
                 :content {:wrap-text true
                           :text (localization/message "dialog.gitignore-updated.content")}})))

          (when (git/internal-files-are-tracked? git)
            (show-tracked-internal-files-warning! localization))

          (prune-resource-prefs! prefs workspace)

          (ui/timer-start! ui-timer)
          (slog/smoke-log "stage-loaded"))))

    root))

(defn open-project!
  [^File game-project-file prefs localization cli-options render-progress! updater newly-created?]
  (du/log-time "Project loading"
    (let [project-path (.getPath (.getParentFile (.getAbsoluteFile game-project-file)))
          build-settings (workspace/make-build-settings prefs)
          workspace-config (shared-editor-settings/load-project-workspace-config project-path localization)
          workspace (setup-workspace! project-path build-settings workspace-config localization)
          game-project-res (workspace/file-resource workspace "/game.project")
          extensions (extensions/make)
          project (project/open-project! extensions workspace game-project-res render-progress!)]
      (ui/run-now
        (icons/initialize! workspace)
        (load-stage! workspace project prefs localization project-path cli-options updater newly-created?))
      (log/info :message "project loaded"))))
