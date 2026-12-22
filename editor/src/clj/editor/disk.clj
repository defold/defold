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

(ns editor.disk
  (:require [clojure.java.io :as io]
            [dynamo.graph :as g]
            [editor.async :as ea]
            [editor.changes-view :as changes-view]
            [editor.defold-project :as project]
            [editor.disk-availability :as disk-availability]
            [editor.editor-extensions :as extensions]
            [editor.engine.build-errors :as engine-build-errors]
            [editor.error-reporting :as error-reporting]
            [editor.fs :as fs]
            [editor.localization :as localization]
            [editor.lsp :as lsp]
            [editor.notifications :as notifications]
            [editor.pipeline.bob :as bob]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.resource-watch :as resource-watch]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [internal.invalidate-counters :as ic]
            [service.log :as log]
            [util.coll :as coll :refer [pair]]
            [util.digest :as digest]
            [util.path :as path]
            [util.text-util :as text-util])
  (:import [com.defold.editor Editor]
           [java.time LocalDateTime]
           [java.time.format DateTimeFormatter]
           [java.util.concurrent CancellationException]))

(set! *warn-on-reflection* true)

;; -----------------------------------------------------------------------------
;; Helpers
;; -----------------------------------------------------------------------------

(defn- async-job! [callback! job-atom start-job! & args]
  (disk-availability/push-busy!)
  (let [job (swap! job-atom #(or % (apply start-job! args)))]
    (future
      (let [successful? (try
                          (deref job)
                          (catch Throwable error
                            (error-reporting/report-exception! error)
                            false))]
        (if (nil? callback!)
          (disk-availability/pop-busy!)
          (ui/run-later
            (try
              (callback! successful?)
              (finally
                (disk-availability/pop-busy!)))))))
    nil))

(defn- blocking-job! [job-atom start-job! & args]
  ;; Calling this from the ui thread will cause a deadlock, since
  ;; the jobs rely on run-later. Use the async variants instead.
  (assert (not (ui/on-ui-thread?)))
  (let [successful? (deref (swap! job-atom #(or % (apply start-job! args))))]
    successful?))

;; -----------------------------------------------------------------------------
;; Reload
;; -----------------------------------------------------------------------------

(defonce ^:private reload-job-atom (atom nil))

(defn- start-reload-job! [render-progress! workspace moved-files changes-view & {:as sync-opts}]
  (ea/let-ec [dependencies (workspace/dependencies workspace evaluation-context)
              snapshot-cache (g/node-value workspace :snapshot-cache evaluation-context)]
    (let [project-directory (workspace/project-directory workspace)
          success-promise (promise)
          complete! (fn [successful?]
                      (render-progress! progress/done)
                      (reset! reload-job-atom nil)
                      (deliver success-promise successful?))
          fail! (fn [error]
                  (error-reporting/report-exception! error)
                  (complete! false))]
      (future
        (try
          (render-progress! (progress/make-indeterminate (localization/message "progress.loading-external-changes")))
          (let [snapshot-info (workspace/make-snapshot-info workspace project-directory dependencies snapshot-cache)]
            (render-progress! progress/done)
            (ui/run-later
              (try
                (workspace/update-snapshot-cache! workspace (:snapshot-cache snapshot-info))
                (let [diff
                      (workspace/resource-sync! workspace moved-files render-progress!
                                                (:snapshot snapshot-info) (:map snapshot-info) sync-opts)]
                  (when (some? changes-view)
                    ;; resource-sync! refreshes the changes view when files
                    ;; change. Committing from the command line leaves files
                    ;; unchanged, so refresh explicitly in that case to show
                    ;; the current Git state.
                    (when (resource-watch/empty-diff? diff)
                      (changes-view/refresh! changes-view))))
                (complete! true)
                (catch Throwable error
                  (fail! error)))))
          (catch Throwable error
            (fail! error))))
      success-promise)))

(defn async-reload!
  ([render-progress! workspace moved-files changes-view]
   (async-reload! render-progress! workspace moved-files changes-view nil))
  ([render-progress! workspace moved-files changes-view callback! & {:as sync-opts}]
   (async-job! callback! reload-job-atom start-reload-job! render-progress! workspace moved-files changes-view sync-opts)))

(def ^:private blocking-reload! (partial blocking-job! reload-job-atom start-reload-job!))

(defn await-current-reload
  "If a reload is in progress, blocks until done; otherwise returns immediately"
  []
  (some-> @reload-job-atom deref))

;; -----------------------------------------------------------------------------
;; Save
;; -----------------------------------------------------------------------------

(defonce ^:private save-job-atom (atom nil))
(def ^:private save-data-status-map-entry (comp resource-watch/file-resource-status-map-entry :resource))

(defn make-post-save-actions [written-save-datas written-disk-sha256s snapshot-invalidate-counters]
  {:pre [(vector? written-save-datas)
         (vector? written-disk-sha256s)
         (= (count written-save-datas) (count written-disk-sha256s))
         (or (nil? snapshot-invalidate-counters) (ic/counters? snapshot-invalidate-counters))]}
  {:snapshot-invalidate-counters snapshot-invalidate-counters
   :written-save-datas written-save-datas
   :written-file-resource-status-map-entries (mapv save-data-status-map-entry written-save-datas)
   :written-disk-states-by-node-id
   (coll/into-> written-save-datas {}
     (map-indexed (fn [index {:keys [node-id save-value]}]
                    (pair node-id (pair save-value (written-disk-sha256s index))))))})

(defn- save-error-notification [save-errors]
  (let [details
        (coll/into-> (sort-by (comp resource/proj-path :resource) save-errors) :eduction
          (map (fn [{:keys [resource exception]}]
                 (let [reason
                       (or (ex-message exception) (.getName (class exception)))]
                   (str (resource/proj-path resource) " (" reason ")")))))]
    {:id ::save-errors
     :type :error
     :message (localization/message "notification.save-errors" {"errors" (coll/join-to-string "\n" details)})}))

(defn process-post-save-actions! [workspace {:keys [save-errors written-save-datas] :as post-save-actions}]
  ;; Capture edits made during the save before updating disk baselines, which
  ;; also invalidate save-data through their ordinary graph dependencies.
  (let [endpoint-invalidated-since-snapshot? (g/endpoint-invalidated-pred (:snapshot-invalidate-counters post-save-actions))
        cache-before-disk-state-update (g/cache)
        written-disk-states-by-node-id (:written-disk-states-by-node-id post-save-actions)

        {:keys [basis outputs-modified]}
        (g/transact
          {:undoable false}
          [(project/pending-migration-save-tx-data (g/now) post-save-actions endpoint-invalidated-since-snapshot?)
           (cond
             (coll/not-empty save-errors)
             (notifications/show (workspace/notifications workspace) (save-error-notification save-errors))

             (coll/not-empty written-save-datas)
             (notifications/close (workspace/notifications workspace) ::save-errors))
           (when-let [notification (:migration-notification post-save-actions)]
             (notifications/show (workspace/notifications workspace) notification))
           (g/update-property workspace :resource-snapshot resource-watch/update-snapshot-status (:written-file-resource-status-map-entries post-save-actions))
           (coll/into-> written-disk-states-by-node-id :eduction
             (mapcat (fn [[node-id read-result]]
                       (g/set-property node-id :source-value+disk-sha256 read-result))))])

        ;; Disk baselines also invalidate property metadata used by referencing
        ;; resources. Their save-values are unchanged, as are the save-data of
        ;; files we did not write. Restore retained entries from the current
        ;; cache, which already accounts for any edits made during the save.
        unchanged-cache-entries
        (coll/into-> outputs-modified []
          (keep (fn [endpoint]
                  (let [label (g/endpoint-label endpoint)
                        node-id (g/endpoint-node-id endpoint)]
                    (when (and (case label
                                 :save-value true
                                 :save-data (not (contains? written-disk-states-by-node-id node-id))
                                 false)
                               (project/cache-retain? basis endpoint))
                      (find cache-before-disk-state-update endpoint))))))]

    (g/cache-output-values!
      (into unchanged-cache-entries
            (keep (fn [{:keys [node-id] :as save-data}]
                    ;; It's possible the user might have edited a resource
                    ;; while we were saving on a background thread. We need to
                    ;; make sure we don't add a stale save-data entry to the
                    ;; cache.
                    (let [save-data-endpoint (g/endpoint node-id :save-data)]
                      (when-not (endpoint-invalidated-since-snapshot? save-data-endpoint)
                        (pair save-data-endpoint
                              (assoc save-data :dirty false))))))
            written-save-datas))
    (project/log-cache-info! (g/cache) "Cached written save data in system cache.")))

(defn- write-message-fn [save-data]
  (when-let [resource (:resource save-data)]
    (localization/message "progress.writing" {"resource" (resource/resource->proj-path resource)})))

(defn- write-save-data! [{:keys [resource] :as save-data}]
  (let [content (resource-node/save-data-content save-data)

        ;; If the file is non-binary, convert line endings to the type used by
        ;; the existing file.
        ;; TODO(save-value-cleanup): Could a FilterOutputStream avoid
        ;; allocating new strings here?
        ^String written-content
        (if (and (resource/exists? resource)
                 (resource/textual? resource)
                 (= :crlf (text-util/guess-line-endings (io/make-reader resource nil))))
          (text-util/lf->crlf content)
          content)]
    (path/atomic-write!
      resource
      (fn write-content! [output-stream]
        (let [digest-output-stream
              (digest/make-digest-output-stream output-stream "SHA-256")]
          (spit digest-output-stream written-content) ; Flushes and closes the stream.
          (digest/completed-stream->hex digest-output-stream))))))

(defn write-save-data-to-disk!
  "Attempts each writable file independently.

  Returns post-save-actions for process-post-save-actions! on the main thread.
  Only successful writes update disk state. Each entry in :save-errors has a
  :node-id, :resource and :exception."
  [save-datas snapshot-invalidate-counters localization {:keys [render-progress!]
                                                         :or {render-progress! progress/null-render-progress!}
                                                         :as _opts}]
  (render-progress! (progress/make (localization/message "progress.writing-files")))
  (if (g/error? save-datas)
    (throw (Exception. ^String (localization (g/error-message save-datas))))
    (let [save-datas-to-write
          (filterv project/should-write-save-data? save-datas)

          results
          (progress/progress-mapv
            (fn [{:keys [node-id resource] :as save-data} _progress]
              (try
                {:save-data save-data
                 :disk-sha256 (write-save-data! save-data)}
                (catch InterruptedException error
                  (throw error))
                (catch CancellationException error
                  (throw error))
                (catch Exception error
                  (log/warn :message "Could not save resource."
                            :proj-path (resource/proj-path resource)
                            :exception error)
                  {:node-id node-id
                   :resource resource
                   :exception error})))
            save-datas-to-write
            render-progress!
            write-message-fn)

          [save-errors written]
          (coll/separate-by :exception results)]
      (assoc (make-post-save-actions
               (mapv :save-data written)
               (mapv :disk-sha256 written)
               snapshot-invalidate-counters)
        :save-errors save-errors))))

(def ^:private migration-report-timestamp-formatter
  (DateTimeFormatter/ofPattern "yyyyMMdd-HHmmss-SSS"))

(defn- failed-migrations-report [localization failed-migrations]
  (with-out-str
    (println (localization (localization/message "migration.report.header")))
    (println)
    (println (localization (localization/message "migration.report.summary")))
    (doseq [[proj-path {:keys [description referencers]}] (sort-by key failed-migrations)]
      (println)
      (println proj-path)
      (when description
        (println (str "  " (localization description))))
      (doseq [[referencer-proj-path reason] (sort-by key referencers)]
        (let [reason-message
              (localization (localization/message (str "migration." (name reason))))]
          (println (str "  * " referencer-proj-path " (" reason-message ")")))))))

(defn- report-failed-migrations! [localization failed-migrations]
  (try
    (let [log-directory (.getAbsoluteFile (.toFile (Editor/getLogDirectory)))

          timestamp
          (.format (LocalDateTime/now) migration-report-timestamp-formatter)

          filename (str "failed-migrations-" timestamp ".txt")]
      (fs/create-file! (io/file log-directory filename)
                       (failed-migrations-report localization failed-migrations))
      {:id ::failed-migrations
       :type :warning
       :message (localization/message "notification.failed-migrations" {"report" filename})
       :actions [{:message (localization/message "command.help.open-logs")
                  :on-action (fn show-logs! [] (ui/open-file log-directory))}]})
    (catch Exception error
      ;; The project files are already written. Preserve the recovery data in
      ;; the log if we cannot create the separate report.
      (log/warn :message "Could not write migration report."
                :failed-migrations failed-migrations
                :exception error)
      {:id ::failed-migrations
       :type :warning
       :message (localization/message "notification.failed-migrations.no-report")})))

(defn save-project-to-disk!
  "Prepares and writes a project save.

  Commit the returned evaluation-context and process the post-save-actions
  on the system thread."
  [project save-data-fn render-progress! localization]
  (loop [migration-scan nil]
    (let [evaluation-context (g/make-evaluation-context)

          result
          (try
            (let [snapshot-invalidate-counters
                  (g/evaluation-context-invalidate-counters evaluation-context)

                  {:keys [force-loaded-node-load-infos save-datas] :as prepared-save-data}
                  (project/prepare-save-data! project evaluation-context save-data-fn render-progress! migration-scan)]
              (if force-loaded-node-load-infos
                (ui/run-now
                  ;; The bulk loader commits a live transaction. Start a fresh
                  ;; snapshot afterwards, including any newly dirty resources.
                  (project/update-system-cache-save-data! evaluation-context)
                  (project/load-migration-referencers! project force-loaded-node-load-infos)
                  (select-keys prepared-save-data [:migration-scan]))
                (let [post-save-actions
                      (write-save-data-to-disk! save-datas snapshot-invalidate-counters localization
                                                {:render-progress! render-progress!})

                      failed-migrations
                      (project/failed-migrations prepared-save-data post-save-actions)

                      failed-defunloaded-referencers
                      (filterv (fn [{:keys [node-id resource]}]
                                 (and (not (resource/loaded? resource))
                                      (contains? (:migration-referencers prepared-save-data) node-id)))
                               (:save-errors post-save-actions))]
                  {:evaluation-context evaluation-context
                   :post-save-actions
                   (cond-> post-save-actions
                     (coll/not-empty failed-defunloaded-referencers)
                     (assoc :failed-defunloaded-referencers failed-defunloaded-referencers)

                     (coll/not-empty failed-migrations)
                     (assoc :migration-notification (report-failed-migrations! localization failed-migrations)))})))
            (catch Throwable error
              (g/close-evaluation-context! evaluation-context)
              (throw error)))]
      (if-let [migration-scan (:migration-scan result)]
        (recur migration-scan)
        result))))

(defn- start-save-job! [render-reload-progress! render-save-progress! save-data-fn project changes-view]
  {:pre [(ifn? render-reload-progress!)
         (ifn? render-save-progress!)
         (ifn? save-data-fn)
         (g/node-id? project)
         (or (nil? changes-view) (g/node-id? changes-view))]}
  (ea/let-ec [workspace (project/workspace project evaluation-context)
              localization (workspace/localization workspace evaluation-context)]
    (let [project-directory (workspace/project-directory workspace)
          old-defignore-patterns (resource/project-defignore-patterns project-directory)
          success-promise (promise)
          complete! (fn [successful?]
                      (render-save-progress! progress/done)
                      (reset! save-job-atom nil)
                      (deliver success-promise successful?))

          fail!
          (fn fail! [error]
            (error-reporting/report-exception! error)
            (complete! false))]
      (future
        ;; It is safe to save any dirty save-datas without performing a
        ;; reload first, because files are only considered dirty if their
        ;; save-value differs from the value we last loaded or saved
        ;; ourselves. If instead, we considered a file dirty when its
        ;; save-value differs from the value on disk at the time of saving,
        ;; we'd have to first perform a reload to ensure we do not overwrite
        ;; any external changes with our un-edited save-values.
        (when-let [{:keys [evaluation-context post-save-actions]}
                   (try
                     (save-project-to-disk! project save-data-fn render-save-progress! localization)
                     (catch Throwable error
                       (fail! error)
                       nil))]
          (try
            (let [successful (coll/empty? (:save-errors post-save-actions))

                  written-resources
                  (coll/into-> (:written-save-datas post-save-actions) #{} (map :resource))

                  new-defignore-patterns (resource/project-defignore-patterns project-directory)
                  reload-required (not= old-defignore-patterns new-defignore-patterns)]
              (render-save-progress! (progress/make-indeterminate (localization/message "progress.caching-save-results")))
              (ui/run-later
                (try
                  (project/update-system-cache-save-data! evaluation-context)
                  (process-post-save-actions! workspace post-save-actions)
                  (future
                    (try
                      (render-save-progress! (progress/make-indeterminate (localization/message "progress.reading-timestamps")))
                      (ui/run-now
                        (project/reload-plugins! project written-resources))
                      (lsp/touch-resources! (lsp/get-lsp) written-resources)
                      (if reload-required
                        (complete! (and (blocking-reload! render-reload-progress! workspace [] changes-view)
                                        successful))
                        (do
                          (when (and changes-view (coll/not-empty written-resources))
                            (ui/run-now
                              (changes-view/refresh! changes-view)))
                          (complete! successful)))
                      (catch Throwable error
                        (fail! error))))
                  (catch Throwable error
                    (fail! error)))))
            (catch Throwable error
              (g/close-evaluation-context! evaluation-context)
              (fail! error)))))
      success-promise)))

(defn async-save!
  ([render-reload-progress! render-save-progress! save-data-fn project changes-view]
   (async-save! render-reload-progress! render-save-progress! save-data-fn project changes-view nil))
  ([render-reload-progress! render-save-progress! save-data-fn project changes-view callback!]
   {:pre [(ifn? render-reload-progress!)
          (ifn? render-save-progress!)
          (ifn? save-data-fn)
          (g/node-id? project)
          (or (nil? changes-view) (g/node-id? changes-view))
          (or (nil? callback!) (ifn? callback!))]}
   (async-job! callback! save-job-atom start-save-job! render-reload-progress! render-save-progress! save-data-fn project changes-view)))

;; -----------------------------------------------------------------------------
;; Bob build
;; -----------------------------------------------------------------------------

(defn bob-build! [render-reload-progress! render-save-progress! render-build-progress! log-output-stream task-cancelled? bob-commands bob-options project changes-view]
  (disk-availability/push-busy!)
  (try
    (let [invoke-bundle-hooks (coll/any? #(= "bundle" %) bob-commands)
          hook-opts {:output-directory (or (get bob-options "bundle-output")
                                           (get bob-options "output")
                                           "build/default")
                     :platform (get bob-options "platform")
                     :variant (get bob-options "variant" "release")}]
      (render-reload-progress! (progress/make-indeterminate (localization/message "progress.executing-bundle-hook")))
      (let [extension-error (when invoke-bundle-hooks
                              @(extensions/execute-hook! project
                                                         :on_bundle_started
                                                         hook-opts
                                                         :exception-policy :as-error))]
        (render-reload-progress! progress/done)
        (let [build-results
              (if extension-error
                {:error extension-error}
                ;; We need to save because bob reads from FS.
                (let [save-completed (promise)]
                  (async-save! render-reload-progress! render-save-progress! project/dirty-save-data project changes-view save-completed)
                  (if-not @save-completed
                    {:error (g/map->error {:severity :fatal
                                           :message (localization/message "error.bob.failed-to-save-project")})}
                    ;; evaluation-context below is used to map
                    ;; project paths to resource node id:s. To be
                    ;; strictly correct, we should probably re-use
                    ;; the ec created when saving - so the graph
                    ;; state in the ec corresponds with the state
                    ;; bob sees on disk.
                    (let [evaluation-context (g/make-evaluation-context)]
                      (try
                        (render-build-progress! (progress/make-cancellable-indeterminate (localization/message "progress.building")))
                        (let [{:keys [error exception]}
                              (bob/invoke!
                                project bob-options bob-commands
                                :task-cancelled? task-cancelled?
                                :render-progress! render-build-progress!
                                :evaluation-context evaluation-context
                                :log-output-stream log-output-stream)]
                          (cond
                            error {:error error}
                            exception {:error (engine-build-errors/exception->error-value exception project evaluation-context)}
                            :else {}))
                        (finally
                          (ui/run-now
                            (g/update-system-from-evaluation-context! evaluation-context))))))))]
          (when invoke-bundle-hooks
            @(extensions/execute-hook!
               project
               :on_bundle_finished
               (assoc hook-opts :success (not (:error build-results)))
               :exception-policy :ignore))
          build-results)))
    (catch Throwable error
      (error-reporting/report-exception! error)
      (throw error))
    (finally
      (render-reload-progress! progress/done)
      (render-build-progress! progress/done)
      (disk-availability/pop-busy!))))
