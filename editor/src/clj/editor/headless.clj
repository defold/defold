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

(ns editor.headless
  (:require [clojure.java.io :as io]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.command-requests :as command-requests]
            [editor.console :as console]
            [editor.defold-project :as project]
            [editor.disk :as disk]
            [editor.editor-extensions :as extensions]
            [editor.editor-extensions.server :as ext.server]
            [editor.engine.native-extensions :as native-extensions]
            [editor.future :as future]
            [editor.library :as library]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.ui :as ui]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [service.log :as log]
            [util.coll :as coll]
            [util.fn :as fn]
            [util.http-server :as http-server])
  (:import [com.defold.editor Shutdown]
           [java.io PipedInputStream PipedOutputStream]
           [java.util.concurrent Semaphore]
           [org.luaj.vm2 LuaError]))

(set! *warn-on-reflection* true)

(defn start! [workspace project prefs localization cli-options]
  (let [token (web-server/make-token)
        operation-permit (Semaphore. 1)
        bob-task-in-progress-atom (atom false)

        console-node
        (first (g/tx-nodes-added (g/transact (g/make-node console/ConsoleNode))))

        unavailable
        (http-server/response 501 "This operation is unavailable in headless mode.\n")

        unsupported-command!
        (fn unsupported-command! [_command _user-data]
          (throw (http-server/error unavailable)))

        console-routes (console/resource-routes console-node)
        console-handler (get-in console-routes ["/console" "GET"])

        console-routes
        (assoc-in console-routes ["/console" "GET"]
                  (with-meta
                    (fn read-console! [request]
                      (ui/run-now
                        (console/refresh-console! console-node workspace)
                        (console-handler request)))
                    (meta console-handler)))

        server-atom (atom nil)

        port-file
        (io/file (workspace/project-directory workspace) ".internal" "editor.port")

        token-file
        (io/file (workspace/project-directory workspace) ".internal" "editor.token")]
    (letfn [(reload-resources! []
              (let [result (future/make)]
                (ui/run-now
                  (disk/async-reload!
                    progress/null-render-progress! workspace [] nil
                    (fn reloaded! [success]
                      (if success
                        (future/complete! result nil)
                        (future/fail! result (Exception. "Resource reload failed."))))))
                result))

            (save! []
              (let [result (future/make)]
                (ui/run-now
                  (disk/async-save!
                    progress/null-render-progress! progress/null-render-progress!
                    project/dirty-save-data project nil
                    (fn saved! [success]
                      (if success
                        (future/complete! result nil)
                        (future/fail! result (Exception. "Project save failed."))))))
                result))

            (invoke-bob! [options commands]
              (if-not (compare-and-set! bob-task-in-progress-atom false true)
                {:error (g/error-fatal (localization/message "error.bob.project-operation-in-progress"))}
                (try
                  @(reload-resources!)
                  (let [options
                        (g/with-auto-evaluation-context evaluation-context
                          (cond-> options
                            (not (contains? options "build-server"))
                            (assoc "build-server" (native-extensions/get-build-server-url prefs project evaluation-context))

                            (not (contains? options "build-server-header"))
                            (assoc "build-server-header" (native-extensions/get-build-server-headers prefs))))

                        input (PipedInputStream.)]
                    (console/pipe-log-stream-to-console! input)
                    (with-open [output (PipedOutputStream. input)]
                      (disk/bob-build!
                        progress/null-render-progress! progress/null-render-progress! progress/null-render-progress!
                        output fn/constantly-false commands options project nil)))
                  (finally
                    (reset! bob-task-in-progress-atom false)))))

            (reload-extensions! [kind]
              (ui/run-now
                (extensions/reload!
                  project kind
                  :web-server @server-atom
                  :prefs prefs
                  :localization localization
                  :reload-resources! reload-resources!
                  :save! save!
                  :display-output! (fn display-output! [type message]
                                     (console/append-console-entry!
                                       (case type :out :extension-output :err :extension-error)
                                       message))
                  :open-resource! (fn open-resource! [_resource _options]
                                    (future/failed (LuaError. "Opening resources is unavailable in headless mode.")))
                  :fetch-libraries! fetch-libraries!
                  :invoke-bob! (fn invoke-bob-from-script! [options commands]
                                 (future/io
                                   (when (:error (invoke-bob! options commands))
                                     (throw (LuaError. "Bob invocation failed."))))))))

            (fetch-libraries! []
              (future/io
                (let [dependencies
                      (ui/run-now (project/project-dependencies project))

                      results
                      (library/fetch! (workspace/project-directory workspace) dependencies progress/null-render-progress!)]
                  (ui/run-now (workspace/set-project-dependencies! workspace results))
                  @(reload-resources!)
                  (reload-extensions! :library)
                  [results true])))

            (compile! [clean]
              (when clean
                (ui/run-now (workspace/clear-build-cache! workspace)))
              (let [result
                    @(ui/run-now
                       (app-view/async-build!
                         project :prefs prefs
                         :old-artifact-map (or (workspace/artifact-map workspace) {})))]
                (when (:project-build-successful result)
                  (ui/run-now
                    (workspace/artifact-map! workspace (:artifact-map result))
                    (workspace/etags! workspace (:etags result))
                    (workspace/save-build-cache! workspace)))
                result))

            (execute-resource-command! [command _user-data]
              @(reload-resources!)
              (case command
                :project.compile (compile! false)
                :project.clean-build (compile! true)
                :project.fetch-libraries @(fetch-libraries!)
                :project.reload-editor-scripts (reload-extensions! :all)
                (unsupported-command! command nil)))]
      (let [command-routes
            (reduce-kv
              (fn restrict-command [routes path methods]
                (assoc routes path
                       (if (contains? #{"/bob" "/command/compile" "/command/clean-build"
                                        "/command/fetch-libraries" "/command/reload-extensions"} path)
                         methods
                         (update-vals methods (constantly (constantly unavailable))))))
              {}
              (command-requests/command-router
                localization token invoke-bob! unsupported-command! execute-resource-command!))

            routes
            (coll/into->
              [(web-server/built-in-routes project)
               (ext.server/routes project token)
               console-routes
               command-routes
               {"/preview/{*path}" {"GET" (constantly unavailable)}}]
              []
              cat)

            handler (web-server/make-dynamic-handler routes)

            guarded-handler
            (with-meta
              (fn handle-headless-request! [request]
                (if (not= "POST" (:method request))
                  (handler request)
                  (if-not (.tryAcquire operation-permit)
                    (http-server/response 409 "Another project operation is in progress.\n")
                    (future/io
                      (try
                        (future/unwrap (handler request))
                        (finally (.release operation-permit)))))))
              (meta handler))

            server
            (http-server/start! guarded-handler :host "127.0.0.1" :port (:port cli-options))]
        (reset! server-atom server)
        (Shutdown/addShutdownAction
          (fn stop-headless-server! []
            (http-server/stop! server)
            (when (and (.isFile token-file) (= token (slurp token-file)))
              (.delete port-file)
              (.delete token-file))))
        (reload-extensions! :all)
        (io/make-parents token-file)
        (spit token-file token)
        (spit port-file (str (http-server/port server)))
        (log/info :message "Headless editor ready." :url (http-server/local-url server))
        server))))
