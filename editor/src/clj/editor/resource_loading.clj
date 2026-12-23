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

(ns editor.resource-loading
  (:require [dynamo.graph :as g]
            [editor.async :as ea]
            [editor.defold-project :as project]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.future :as future]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [internal.node :as in]
            [util.coll :as coll]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn- throw-if-task-cancelled! [task-cancelled?]
  (when (task-cancelled?)
    (throw (ex-info "Resource load process cancelled." {:ex-type :task-cancelled}))))

(defn- read-resource-nodes!
  [project root-proj-paths required-endpoints render-load-progress! {:keys [basis-ref] :as evaluation-context}
   {:keys [selected-classifications resource-output-label]
    :or {selected-classifications dependency-classifications/all}}]
  (let [workspace (project/workspace project evaluation-context)
        nodes-by-resource-path (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse)

        {:keys [editable->type-ext->resource-type]}
        (workspace/evaluation-context-read-opts! workspace evaluation-context :tx-cache/reuse)

        node-id->dependency-node-ids
        (fn node-id->dependency-node-ids [node-id]
          (let [resource (resource-node/resource @basis-ref node-id)
                resource-type (resource/lookup-resource-type resource editable->type-ext->resource-type)
                proj-path (resource/proj-path resource)
                message (localization/message "progress.reading-resource" {"resource" proj-path})]
            (render-load-progress! (progress/make-cancellable-indeterminate message))
            ;; A defunloaded resource with :allow-unloaded-use
            ;; can serve its consumers as a placeholder. Following
            ;; its serialized references would pull in dependencies
            ;; that the placeholder never uses. Stop at that node
            ;; while it is unloaded. Other resources can still
            ;; reach those dependencies. For a loaded node, follow
            ;; the references in its current save-value as usual.
            (when (or (resource/loaded? resource)
                      (resource-node/loaded? @basis-ref node-id)
                      (not (:allow-unloaded-use resource-type)))
              (let [referenced-proj-paths
                    (resource-node/referenced-proj-paths
                      selected-classifications node-id resource evaluation-context)]
                (coll/into-> referenced-proj-paths []
                  (keep nodes-by-resource-path))))))

        root-node-ids (coll/into-> root-proj-paths [] (keep nodes-by-resource-path))
        required-node-ids (g/required-shell-node-ids @basis-ref required-endpoints)
        root-node-ids (into root-node-ids required-node-ids)
        node-ids (project/resource-node-load-order root-node-ids node-id->dependency-node-ids)
        required-node-id? (set required-node-ids)
        basis @basis-ref]

    (coll/into-> node-ids []
      (filter (fn [node-id]
                (let [node (g/node-by-id basis node-id)
                      node-type (g/node-type node)]
                  (and (in/shell-node? node)
                       (or (nil? resource-output-label)
                           (required-node-id? node-id)
                           (and (g/has-output? node-type resource-output-label)
                                (in/materializing-output? node-type resource-output-label))))))))))

(defn- materialize-resource-nodes!
  ^long [node-ids ^long completed-count report-progress!]
  (let [node-count (count node-ids)
        total-count (+ completed-count node-count)]
    (dotimes [index node-count]
      (let [node-id (node-ids index)
            basis (g/now)]
        (when-let [node (g/node-by-id basis node-id)]
          (let [proj-path
                (resource/proj-path (resource/node-resource basis node))

                message
                (localization/message "progress.loading-resource" {"resource" proj-path})]
            (report-progress! (progress/make message total-count (+ completed-count index) true))
            ;; Finish committing this resource even if cancellation arrived
            ;; during its load process. A later request can reuse the work.
            (ea/with-auto-evaluation-context! evaluation-context
              (g/materialize-node! node-id evaluation-context))))))
    total-count))

(defn load-resources!
  "Reads and materializes dependencies of resource paths and graph endpoints.

  `root-proj-paths` identifies the resources to prepare, including their
  serialized dependencies and prerequisites, in dependency order.

  `required-endpoints` contains graph endpoints created with `g/endpoint`.
  These identify additional outputs the caller will evaluate after the load
  process, whose dependencies might not be reachable from `root-proj-paths`.
  We traverse their value dependencies in the current graph basis, without
  evaluating outputs or consulting cached values, to find resource shells whose
  outputs require materialization. Those shells become additional roots for the
  same dependency discovery and materialization process. Connections that only
  require non-materializing outputs do not force their resources to be loaded.

  For example, a build supplies the project's `:build-errors` endpoint so that
  project validation resources and their dependencies are ready even when the
  built resource does not reference them. Pass an empty collection when only
  the resource paths and their dependencies need to be prepared.

  :selected-classifications controls which serialized references to follow
  during discovery. By default, follow all classifications. Scene tabs
  follow editor dependencies and prerequisites, leaving game-only branches
  unread unless another reference or a required endpoint needs them.

  When :resource-output-label is supplied, preload serialized dependencies
  that need to materialize to produce that output. Required endpoints also
  follow connections installed during loading, including connections to other
  output labels. Materialization prerequisites always take precedence.

  Run on a background thread; commits are handed off to the UI thread.
  The caller owns progress completion, allowing further preparation phases."
  [project root-proj-paths required-endpoints render-load-progress! task-cancelled? & {:as options}]
  (let [loading-message (localization/message "progress.loading")

        report-progress!
        (fn report-progress! [progress]
          (throw-if-task-cancelled! task-cancelled?)
          (render-load-progress! progress))]

    (report-progress! (progress/make-cancellable-indeterminate loading-message))
    (loop [node-ids
           (ea/with-auto-evaluation-context! evaluation-context
             ;; Initialize shared settings and profiles before dependent
             ;; resources cache their save values.
             (doseq [label [:settings :display-profiles :texture-profiles :use-font-layout :use-rich-text]]
               (g/node-value project label evaluation-context))
             ;; Commit these source values for reuse during materialization.
             (read-resource-nodes! project root-proj-paths required-endpoints report-progress! evaluation-context options))

           completed-count 0]
      (let [completed-count
            (materialize-resource-nodes! node-ids completed-count report-progress!)]
        (throw-if-task-cancelled! task-cancelled?)
        (when (and (coll/not-empty node-ids) (coll/not-empty required-endpoints))
          (recur (g/required-shell-node-ids (g/now) required-endpoints) completed-count))))
    nil))

(defn load-and-evaluate-resource!
  "Materializes a resource's dependencies, then traces and evaluates its output.

  `evaluated-output-label` identifies both the resource output to evaluate and
  the outputs counted during tracing to report evaluation progress. Tracing
  reports indeterminate progress; evaluation reports the traced work count.

  Run on a background thread; commits are handed off to the UI thread. Returns
  the evaluation's invalidation counters so the caller can reject a stale
  result. Cancelling the load process discards unfinished evaluation, while
  resources already materialized remain available for subsequent requests."
  [project resource-node proj-path evaluated-output-label render-progress! task-cancelled?]
  (load-resources!
    project [proj-path] [(g/endpoint resource-node evaluated-output-label)]
    render-progress! task-cancelled?
    (if (= :scene evaluated-output-label)
      {:selected-classifications #{:editor-dependency :editor-prerequisite}}
      {:resource-output-label evaluated-output-label}))
  (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
    (let [message (localization/message "progress.working")
          steps (volatile! [])

          collect-tracer-fn
          (fn collect-tracer-fn [state node-id output-type label]
            (throw-if-task-cancelled! task-cancelled?)
            (when (and (= :begin state)
                       (= :output output-type)
                       (= evaluated-output-label label))
              (vswap! steps conj node-id)))

          dry-run-evaluation-context
          (g/dry-run-evaluation-context evaluation-context collect-tracer-fn)]

      (render-progress! (progress/make-indeterminate message))
      (g/node-value resource-node evaluated-output-label dry-run-evaluation-context)
      (let [steps (coll/into-> @steps [] (distinct))
            step-count (count steps)
            progress-message-fn (constantly message)
            progress-tracer (project/make-progress-tracer evaluated-output-label step-count progress-message-fn render-progress!)

            evaluation-context-with-progress-trace
            (assoc evaluation-context
              :tracer
              (fn trace-progress [state node-id output-type label]
                (throw-if-task-cancelled! task-cancelled?)
                (progress-tracer state node-id output-type label)))]

        (render-progress! (progress/make message (max 1 step-count) 0))
        (doseq [node-id (rseq steps)]
          (g/node-value node-id evaluated-output-label evaluation-context-with-progress-trace))
        (g/node-value resource-node evaluated-output-label evaluation-context-with-progress-trace)
        ;; future/unwrap uses CompletableFuture.join. Even an interrupted worker
        ;; stays in the evaluation-context scope until the UI callback finishes.
        (future/unwrap
          (ea/future-on-fx-thread
            (throw-if-task-cancelled! task-cancelled?)
            (g/update-system-from-evaluation-context! evaluation-context)))
        (:initial-invalidate-counters evaluation-context)))))
