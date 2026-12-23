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

(ns editor.defold-project
  "Define the concept of a project, and its Project node type. This namespace bridges between Eclipse's workbench and
  ordinary paths."
  (:require [clojure.java.io :as io]
            [clojure.set :as set]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.code.preprocessors :as code.preprocessors]
            [editor.code.resource :as code.resource]
            [editor.code.script-annotations :as script-annotations]
            [editor.code.script-intelligence :as si]
            [editor.code.transpilers :as code.transpilers]
            [editor.collision-groups :as collision-groups]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.dialogs :as dialogs]
            [editor.editor-localization-bundle :as editor-localization-bundle]
            [editor.game-project-core :as gpc]
            [editor.gl :as gl]
            [editor.graph-util :as gu]
            [editor.handler :as handler]
            [editor.library :as library]
            [editor.localization :as localization]
            [editor.lsp :as lsp]
            [editor.notifications :as notifications]
            [editor.outline :as outline]
            [editor.placeholder-resource :as placeholder-resource]
            [editor.potential-dependencies :as potential-dependencies]
            [editor.prefs :as prefs]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-io :as resource-io]
            [editor.resource-node :as resource-node]
            [editor.resource-update :as resource-update]
            [editor.settings-core :as settings-core]
            [editor.system :as system]
            [editor.texture.engine :as texture.engine]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [internal.graph.types :as gt]
            [internal.java :as java]
            [internal.node :as in]
            [internal.util :as iutil]
            [schema.core :as s]
            [service.log :as log]
            [util.coll :as coll :refer [pair]]
            [util.debug-util :as du]
            [util.defonce :as defonce]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.thread-util :as thread-util])
  (:import [clojure.lang ArityException ExceptionInfo]
           [com.dynamo.bob ClassLoaderScanner]
           [com.dynamo.bob.archive.packages PackageProviders]
           [java.io File]
           [java.util.concurrent.atomic AtomicLong]
           [org.apache.commons.io FilenameUtils]))

(set! *warn-on-reflection* true)

(defonce load-metrics-atom (du/when-metrics (atom nil)))
(defonce resource-change-metrics-atom (du/when-metrics (atom nil)))

(def ^:private TBreakpoint
  {:resource s/Any
   :row Long
   :enabled Boolean
   (s/optional-key :condition) String})

(g/deftype Breakpoints [TBreakpoint])

(defn code-transpilers [basis]
  (g/graph-value basis :code-transpilers))

(defn- resource-type->node-type [resource-type]
  (or (:node-type resource-type)
      placeholder-resource/PlaceholderResourceNode))

(def resource-node-type (comp resource-type->node-type resource/resource-type))

(defn make-load-opts
  ([project]
   (g/with-auto-evaluation-context evaluation-context
     (make-load-opts project evaluation-context :tx-cache/replace)))
  ([project {:keys [basis-ref] :as evaluation-context} tx-cache-policy]
   (let [workspace (g/raw-property-value @basis-ref project :workspace)
         code-preprocessor (workspace/code-preprocessors workspace evaluation-context)
         script-intelligence (g/node-value project :script-intelligence evaluation-context)
         project-directory (workspace/project-directory @basis-ref workspace)
         proj-path->resource (workspace/make-proj-path->resource-fn workspace evaluation-context)
         proj-path->resource-node-id (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context tx-cache-policy)

         resolve-resource-fn
         (fn resolve-resource-fn [owner-resource path]
           (when-not (coll/empty? path)
             (let [owner-proj-path (some-> owner-resource resource/proj-path)
                   proj-path (workspace/resolve-proj-path project-directory owner-proj-path path)]
               (proj-path->resource proj-path))))

         editable->type-ext->resource-type
         {true (resource/resource-types-by-type-ext @basis-ref workspace true)
          false (resource/resource-types-by-type-ext @basis-ref workspace false)}]

     {:code-preprocessor code-preprocessor
      :editable->type-ext->resource-type editable->type-ext->resource-type
      :proj-path->resource-node-id proj-path->resource-node-id
      :project project
      :resolve-resource-fn resolve-resource-fn
      :script-intelligence script-intelligence
      :workspace workspace})))

(defn evaluation-context-load-opts!
  "Returns the tx-cached :load-opts. With :tx-cache/replace, refreshes
  :nodes-by-resource-path before storing the new :load-opts."
  [project evaluation-context tx-cache-policy]
  (g/tx-cached-value! evaluation-context [:load-opts]
    (make-load-opts project evaluation-context tx-cache-policy)
    tx-cache-policy))

(defn- load-resource-node [{:keys [project] :as load-opts} {:keys [node-id resource resource-type] :as node-load-info}]
  (let [load-error-tx-data
        (fn load-error-tx-data [exception]
          (log/warn :msg (format "Unable to load resource '%s'" (resource/proj-path resource)) :exception exception)
          (let [node-type (resource-type->node-type resource-type)

                error-value
                (resource-io/resource-load-error node-id resource exception)]
            (g/mark-defective node-id node-type error-value)))

        tx-data
        (try
          (let [load-fn (:load-fn resource-type)]
            (cond-> []

              load-fn
              (into coll/flatten-xf
                    (load-fn load-opts node-load-info))

              (and (:auto-connect-save-data? resource-type)
                   (resource/save-tracked? resource))
              (into (g/connect node-id :save-data project :save-data))

              ;; Release source-value only after all load steps have succeeded.
              ;; Failed loads retain source-value for fallback search.
              (and (resource/stateful? resource)
                   (not (resource/editable? resource)))
              (into (g/update-property
                      node-id
                      :source-value+disk-sha256
                      (fn release-source-value [read-result]
                        (if (map-entry? read-result)
                          (pair nil (val read-result))
                          read-result))))))
          (catch Exception exception
            (load-error-tx-data exception))
          (catch Throwable throwable
            (let [node-type (resource-type->node-type resource-type)
                  proj-path (resource/proj-path resource)]
              (throw (ex-info (format "Error when loading resource '%s'" proj-path)
                              {:node-type node-type
                               :proj-path proj-path}
                              throwable)))))]
    (g/expand {:catch-fn load-error-tx-data} identity tx-data)))

(defn- embedded-node-load-info
  [owner-resource embedded-resource embedded-resource-node-id source-value]
  {:pre [(resource/resource? owner-resource)
         (resource/memory-resource? embedded-resource)
         (g/node-id? embedded-resource-node-id)]}
  {:node-id embedded-resource-node-id
   :owner-resource owner-resource
   :resource embedded-resource
   :resource-type (resource/resource-type embedded-resource)
   :source-value source-value})

(defn load-embedded-resource-node [{:keys [project] :as load-opts} owner-resource embedded-resource-node-id embedded-resource source-value]
  (let [embedded-resource-type (resource/resource-type embedded-resource)
        load-fn (:load-fn embedded-resource-type)
        node-load-info (embedded-node-load-info owner-resource embedded-resource embedded-resource-node-id source-value)]
    (e/concat
      (when-let [connect-fn (:connect-fn embedded-resource-type)]
        (connect-fn project embedded-resource-node-id embedded-resource))
      (load-fn load-opts node-load-info))))

(defn- make-file-not-found-error [node-id resource]
  (resource-io/file-not-found-error node-id nil :fatal resource))

(defn- make-file-not-found-node-load-info [node-id resource resource-type]
  {:node-id node-id
   :owner-resource resource
   :resource resource
   :resource-type resource-type
   :read-error (make-file-not-found-error node-id resource)})

(defn- make-node-load-info [read-opts node-id resource resource-type read-result shell-evaluation-context]
  (let [node-load-info
        {:node-id node-id
         :owner-resource resource
         :resource resource
         :resource-type resource-type}]
    (if (g/error-value? read-result)
      (assoc node-load-info :read-error read-result)
      (let [[source-value disk-sha256] read-result

            dependency-classifications
            (if shell-evaluation-context
              (g/node-value node-id :dependency-classifications shell-evaluation-context)
              (resource-io/dependency-classifications read-opts node-id resource resource-type source-value))

            dependency-key
            (if (g/error-value? dependency-classifications)
              :dependency-error
              :dependency-classifications)]
        (cond-> (assoc node-load-info dependency-key dependency-classifications)
          read-result (assoc :source-value source-value
                             :disk-sha256 disk-sha256))))))

(defn- node-load-error [{:keys [read-error dependency-error]}]
  (or read-error dependency-error))

(defn read-node-load-info
  "Reads from disk and returns a node-load-info map. The map contains the
  following entries:

  :node-id
    The supplied node-id.

  :resource
    The supplied resource.

  :owner-resource
    The Resource that owns the node-id. For node-load-infos returned by this
    function, this will always be the supplied resource, but we also synthesize
    node-load-infos when loading embedded resources. In that case, the
    :owner-resource will be the Resource that ultimately owns the embedded
    MemoryResource, and :resource will be the MemoryResource we're reading from.
    Use the :owner-resource to resolve paths and decide editability, and the
    :resource to read data and decide the resource-type.

  :resource-type
    The resource-type of the supplied resource.

  :read-error (optional)
    If the resource does not exist or reading fails, this will be an ErrorValue
    with details about what went wrong.

  :source-value (optional)
    Present after a successful read, even when the reader returns nil.
    Binary files with unknown extensions have no textual source value.

  :disk-sha256 (optional)
    Present alongside :source-value after a successful read. The hex SHA-256
    digest of the bytes consumed during the read operation, or nil if no digest
    was computed. Embedded resources get their source value from their owner
    and omit this key.

  :dependency-error (optional)
    An ErrorValue when dependency discovery or prerequisite validation failed.
    The successful disk read remains available for search and reload, but the
    :dependency-classifications entry will be omitted.

  :dependency-classifications (optional)
    A map from proj-path to the non-empty set of classifications reported by the
    resource type's :dependencies-fn. See workspace/register-resource-type.
    Resource types without a :read-fn pass nil as the source-value."
  [read-opts node-id resource]
  {:pre [(g/node-id? node-id)]}
  (let [resource-type
        (resource/lookup-resource-type resource (:editable->type-ext->resource-type read-opts))

        ;; Seeing as how we're operating on a list of resources that we got from
        ;; the file system itself, you might assume that every resource will
        ;; exist on disk. However, our resource might have been created from a
        ;; symbolic link, in which case we still need to check if the target it
        ;; is pointing to exists. Although unlikely, it is also possible the
        ;; resource was deleted in the time that passed since we got the list.
        read-result
        (try
          (resource-io/read-source-value+disk-sha256 read-opts node-id resource resource-type)
          (catch Throwable throwable
            (let [proj-path (resource/proj-path resource)]
              (throw (ex-info (format "Error when reading resource '%s'" proj-path)
                              {:node-type (resource-type->node-type resource-type)
                               :proj-path proj-path}
                              throwable)))))]
    (make-node-load-info read-opts node-id resource resource-type read-result nil)))

(defn- read-node-load-info-with-cached-read [basis read-opts node-id resource]
  (let [node (g/node-by-id basis node-id)

        read-result
        (when (in/shell-node? node)
          (:source-value+disk-sha256 node))]
    (if-not read-result
      (read-node-load-info read-opts node-id resource)
      (let [resource-type
            (resource/lookup-resource-type resource (:editable->type-ext->resource-type read-opts))]
        (make-node-load-info read-opts node-id resource resource-type read-result nil)))))

(defn resource-node-load-order
  "Visits each reachable node once, placing dependencies before their dependents
  where possible. Edges back to nodes already being visited are skipped."
  [node-ids node-id->dependency-node-ids]
  (loop [pending (vec node-ids)
         stack []
         seen #{}
         order []]
    (if-let [node-id (first pending)]
      (if (contains? seen node-id)
        (recur (next pending)
               stack
               seen
               order)
        (recur (vec (node-id->dependency-node-ids node-id))
               (conj stack (pair node-id (next pending)))
               (conj seen node-id)
               order))
      (if-let [[node-id siblings] (peek stack)]
        (recur siblings
               (pop stack)
               seen
               (conj order node-id))
        order))))

(defn ^{:dynamic (system/defold-dev?)} node-load-info-tx-data [{:keys [node-id resource-type] :as node-load-info} load-opts]
  ;; At this point, the node-id refers to a created node in the graph.
  (let [load-tx-data
        (if-let [error (node-load-error node-load-info)]
          (g/mark-defective node-id (resource-type->node-type resource-type) error)
          (load-resource-node load-opts node-load-info))]

    (e/concat
      (g/materialize-shell node-id)
      (g/set-property node-id :loaded true)
      (g/expand-ec
        (fn apply-resource-load-tx-data [evaluation-context]
          ;; Connection or reading may have failed.
          ;; Keep that error and avoid applying load or save connections.
          (when-not (g/defective? @(:basis-ref evaluation-context) node-id)
            load-tx-data))))))

(defn- sort-node-load-infos-for-loading
  "Sorts the node-load-infos so that referenced nodes are loaded before the
  referencing nodes. If the node-load-infos depends on proj-paths that are not
  among the supplied node-load-infos, you must provide information about the old
  nodes. This is because a loaded node can refer to an old node that in turn
  refers to another loaded node that should be loaded first.

  Args:
    node-load-infos
      The node-load-infos that are about to be loaded into the graph. Typically
      obtained from the read-node-load-infos function.

    old-node-ids-by-proj-path
      A map of proj-paths to the resource node-id that corresponded to that
      proj-path before the resource-sync. May contain entries for nodes that
      have been deleted earlier in the resource-sync. For a move, the
      destination proj-path can instead map to the source node-id. A supplied
      node-load-info takes precedence for its proj-path.

    old-node-id->dependency-classifications
      A function from an old resource node-id in the old-node-ids-by-proj-path
      map to its dependency-classifications after the resource-sync. Returns
      nil for unknown or deleted nodes."
  [node-load-infos old-node-ids-by-proj-path old-node-id->dependency-classifications]
  {:pre [(map? old-node-ids-by-proj-path)
         (ifn? old-node-id->dependency-classifications)]}
  (let [[node-load-infos-by-node-id
         node-ids-by-proj-path]
        (iutil/into-multiple
          [{}
           old-node-ids-by-proj-path]
          [(map (coll/pair-fn :node-id))
           (map (fn [{:keys [node-id resource]}]
                  (let [proj-path (resource/proj-path resource)]
                    (pair proj-path node-id))))]
          node-load-infos)

        node-id->dependency-node-ids
        (fn/memoize
          (fn node-id->dependency-node-ids [node-id]
            ;; A replacement takes precedence, even if it has no dependencies.
            (let [dependency-classifications
                  (if-let [node-load-info (node-load-infos-by-node-id node-id)]
                    (:dependency-classifications node-load-info)
                    (old-node-id->dependency-classifications node-id))

                  dependency-proj-paths
                  (dependency-classifications/select dependency-classifications #{:dependency :editor-dependency})]
              (coll/into-> dependency-proj-paths []
                (keep node-ids-by-proj-path)))))

        node-id-load-order
        (resource-node-load-order (coll/keys node-load-infos-by-node-id) node-id->dependency-node-ids)]

    (into []
          (keep node-load-infos-by-node-id)
          node-id-load-order)))

(defn- get-transpiler-tx-data-fn! [evaluation-context]
  (g/tx-cached-value! evaluation-context [:transpiler-tx-data-fn]
    (let [{:keys [basis-ref]} evaluation-context
          code-transpilers (code-transpilers @basis-ref)]
      (code.transpilers/make-resource-load-tx-data-fn code-transpilers evaluation-context))
    :tx-cache/reuse))

(defn load-nodes-tx-data
  [load-opts node-load-infos render-generate-tx-data-progress! render-apply-tx-data-progress! resource-metrics]
  {:pre [(ifn? render-generate-tx-data-progress!)
         (ifn? render-apply-tx-data-progress!)]}
  (let [node-count (count node-load-infos)

        resource-metrics-load-timer
        (du/when-metrics
          (volatile! 0))

        start-resource-metrics-load-timer!
        (du/when-metrics
          (fn []
            (vreset! resource-metrics-load-timer (System/nanoTime))))

        stop-resource-metrics-load-timer!
        (du/when-metrics
          (fn [resource-path]
            (let [end-time (System/nanoTime)
                  ^long start-time @resource-metrics-load-timer]
              (du/update-metrics resource-metrics resource-path :process-load-tx-data (- end-time start-time)))))

        node-load-info-tx-data-fn
        (if (identical? progress/null-render-progress! render-generate-tx-data-progress!)
          (fn node-load-info-tx-data-fn [node-load-info _progress]
            (node-load-info-tx-data node-load-info load-opts))
          (fn node-load-info-tx-data-fn [node-load-info progress]
            (render-generate-tx-data-progress! (update progress :message localization/set-message-key "progress.processing-resource"))
            (node-load-info-tx-data node-load-info load-opts)))]

    (e/concat
      ;; Property setters can load embedded or previously unloaded resources.
      ;; Make the batch's options available to those loads as well.
      (g/callback-ec
        (fn store-load-opts [evaluation-context]
          (swap! (:tx-data-context-atom evaluation-context) assoc :load-opts load-opts)))
      (coll/into-> node-load-infos :eduction
        (coll/mapcat-indexed
          (fn [^long node-index node-load-info]
            (let [resource (:resource node-load-info)
                  proj-path (resource/proj-path resource)
                  progress-message (localization/message "progress.loading-resource" {"resource" proj-path})
                  progress (progress/make progress-message node-count (inc node-index))]
              (e/concat
                (g/callback render-apply-tx-data-progress! progress)
                (du/when-metrics
                  (g/callback start-resource-metrics-load-timer!))
                (du/measuring resource-metrics proj-path :generate-load-tx-data
                  (node-load-info-tx-data-fn node-load-info progress))
                (du/when-metrics
                  (g/callback stop-resource-metrics-load-timer! proj-path))))))))))

(defn- read-node-load-infos-impl [read-node-load-info-fn node-id+resource-pairs ^long progress-size render-progress!]
  (let [progress-fn
        (if (pos? progress-size)
          (fn progress-fn [progress-message ^long node-index]
            (progress/make progress-message progress-size (inc node-index)))
          (fn indeterminate-progress-fn [progress-message ^long _node-index]
            (progress/make-indeterminate progress-message)))
        progress-counter-atom (atom 0)]
    (coll/pmapv
      (fn [[node-id resource]]
        (let [proj-path (resource/proj-path resource)
              progress-message (localization/message "progress.reading-resource" {"resource" proj-path})
              progress-index (dec (swap! progress-counter-atom inc))
              progress (progress-fn progress-message progress-index)]
          (render-progress! progress)
          (read-node-load-info-fn node-id resource)))
      node-id+resource-pairs)))

(defn read-node-load-infos [read-opts node-id+resource-pairs ^long progress-size render-progress!]
  {:pre [(or (nil? node-id+resource-pairs) (counted? node-id+resource-pairs))]}
  (let [read-node-load-info-fn (partial read-node-load-info read-opts)]
    (read-node-load-infos-impl read-node-load-info-fn node-id+resource-pairs progress-size render-progress!)))

(defn node-load-info->disk-state-tx-data
  "Initializes a resource node's disk state before loading it."
  [{:keys [node-id resource-type read-error source-value disk-sha256] :as node-load-info}]
  (when (resource/stateful-resource-type? resource-type)
    (e/concat
      (g/materialize-shell node-id)
      ;; Editable resources retain source-value for dirty checking.
      ;; Non-editable resources release it after successful loading.
      ;; Failed loads retain it for search when save-value is an error.
      (when-let [read-result
                 (or read-error
                     (when (contains? node-load-info :source-value)
                       (pair source-value disk-sha256)))]
        (g/set-property node-id :source-value+disk-sha256 read-result))
      (when read-error
        (g/mark-defective node-id (resource-type->node-type resource-type) read-error)))))

(defn log-cache-info! [cache message]
  ;; Disabled during tests to minimize log spam.
  (when-not (Boolean/getBoolean "defold.tests")
    (let [{:keys [total retained unretained limit]} (g/cache-info cache)]
      (log/info :message message
                :total total
                :retained retained
                :unretained unretained
                :limit limit))))

(defn- loaded-save-data-cache-entries [basis node-load-infos project excluded-resource-node-id?]
  (coll/into-> node-load-infos []
    (filter
      (fn [{:keys [node-id]}]
        (and (not (excluded-resource-node-id? node-id))
             (g/connected? basis node-id :save-data project :save-data))))
    (mapcat
      (fn [{:keys [node-id resource source-value] :as node-load-info}]
        (let [error (node-load-error node-load-info)

              save-data-endpoint+cached-value
              (pair (g/endpoint node-id :save-data)
                    (or error
                        (resource-node/make-save-data node-id resource source-value false)))

              is-save-value-output-cached
              (-> (g/node-type* basis node-id)
                  (g/cached-outputs)
                  (contains? :save-value))]

          (cond-> [save-data-endpoint+cached-value]
            is-save-value-output-cached
            (conj (pair (g/endpoint node-id :save-value)
                        (or error source-value)))))))))

(defn cache-loaded-save-data! [node-load-infos project excluded-resource-node-id?]
  (g/cache-output-values!
    (loaded-save-data-cache-entries (g/now) node-load-infos project excluded-resource-node-id?))
  (log-cache-info! (g/cache) "Cached loaded save data in system cache."))

(defn- migrated-resource-node-ids [basis migrated-node-ids]
  (coll/into-> migrated-node-ids #{}
    (keep #(resource-node/owner-resource-node-id basis %))))

(defn ^:dynamic report-defunload-issues! [workspace unsafe-dependency-proj-paths-by-referencing-proj-path loaded-undesired-proj-paths]
  ;; A proj-path outside the .defunload patterns is safe to reference. An
  ;; excluded resource can also be safe to reference if its type opts in to
  ;; :allow-unloaded-use. The type promises that its node can supply what a
  ;; consumer needs, such as build targets or scene data, even if its :load-fn
  ;; has never run.
  ;;
  ;; A reference from a resource outside .defunload to an excluded resource is
  ;; unsafe if the referenced type does not declare :allow-unloaded-use. The
  ;; caller groups those dependencies and prerequisites by the proj-path of the
  ;; referencing resource. This lets the user see which resources refer to the
  ;; excluded proj-paths when revising their patterns. The reference warrants a
  ;; warning whether the referenced node is materialized or remains a ShellNode.
  ;;
  ;; The report also lists "undesired" loads. These are proj-paths selected for
  ;; loading in this operation even though they match a .defunload pattern.
  ;; For example, a tilemap can warn about its excluded tilesource while the
  ;; tilesource remains a shell. The tilesource belongs in the list of
  ;; undesired loads when it is itself selected for loading. Reporting the
  ;; reference must not add it to the set of resources we read or materialize.
  (let [[^File report-file we-created-report-file] (resource/defunload-issues-file)
        report-file-path (.getPath report-file)
        is-appending (not we-created-report-file)
        localization (g/with-auto-evaluation-context evaluation-context
                       (workspace/localization workspace evaluation-context))

        unsafe-references-report-lines
        (coll/into-> (sort-by key unsafe-dependency-proj-paths-by-referencing-proj-path) []
          (map (fn [[referencing-proj-path unsafe-dependency-proj-paths]]
                 (e/cons
                   (localization
                     (localization/message "dialog.defunload-issues.report-line"
                                           {"resource" referencing-proj-path}))
                   (e/map dialogs/indent-with-bullet
                          (sort unsafe-dependency-proj-paths)))))
          (interpose [""])
          cat)]

    ;; Append report to defunload issues file.
    (with-open [writer (io/writer report-file :append is-appending)]
      (binding [*out* writer
                *flush-on-newline* false]
        (when is-appending
          (newline))
        (println (localization (localization/message "dialog.defunload-issues.report.section-loading-resources")))
        (when-not (coll/empty? unsafe-dependency-proj-paths-by-referencing-proj-path)
          (newline)
          (doseq [line unsafe-references-report-lines]
            (println (string/replace line dialogs/indented-bullet "  * "))))
        (when-not (coll/empty? loaded-undesired-proj-paths)
          (newline)
          (println (localization (localization/message "dialog.defunload-issues.report.loaded-undesired")))
          (doseq [proj-path (sort loaded-undesired-proj-paths)]
            (println (str "  * " proj-path))))))

    ;; Also log and show a warning notification if any of the loaded resources
    ;; contain unsafe references to defunloaded resources.
    (when-not (coll/empty? unsafe-references-report-lines)
      (let [summary-line (localization (localization/message "dialog.defunload-issues.summary"))
            advice-line (localization (localization/message "dialog.defunload-issues.advice"))
            header-message (localization/message "dialog.defunload-issues.header")
            preamble-lines [summary-line
                            advice-line
                            ""
                            (localization (localization/message "dialog.defunload-issues.report-path"))
                            report-file-path]]

        (log/warn :message summary-line
                  :detail advice-line
                  :report-file-path report-file-path)
        (ui/run-later
          (let [show-details-dialog!
                (fn show-details-dialog! []
                  (let [dialog-lines
                        (e/concat
                          preamble-lines
                          [""]
                          unsafe-references-report-lines)

                        dialog-message
                        (string/join "\n" dialog-lines)

                        dialog-result
                        (dialogs/make-confirmation-dialog
                          localization
                          {:title (localization/message "dialog.defunload-issues.title")
                           :size :large
                           :icon :icon/triangle-warning
                           :header header-message
                           :content dialog-message
                           :buttons [{:text (localization/message "dialog.defunload-issues.button.ignore")
                                      :result false}
                                     {:text (localization/message "dialog.defunload-issues.button.open-report")
                                      :result true}]})]

                    (when dialog-result
                      (ui/open-file report-file))))]

            (notifications/show!
              (workspace/notifications workspace)
              {:id ::defunload-issues
               :type :warning
               :message header-message
               :actions [{:message (localization/message "notification.defunload-issues.action.show-details")
                          :on-action show-details-dialog!}]})))))))

(defn- report-found-defunload-issues! [workspace unsafe-dependency-proj-paths-by-referencing-proj-path loaded-undesired-proj-paths]
  (when (or (coll/not-empty unsafe-dependency-proj-paths-by-referencing-proj-path)
            (coll/not-empty loaded-undesired-proj-paths))
    (report-defunload-issues! workspace unsafe-dependency-proj-paths-by-referencing-proj-path loaded-undesired-proj-paths)))

(defn- node-id+resource-pair->proj-path
  ^String [node-id+resource-pair]
  (let [resource (val node-id+resource-pair)]
    (resource/proj-path resource)))

(defn- node-load-info-dependency-error [{:keys [node-id resource dependency-classifications] :as node-load-info} exception causes]
  (let [causes (into [] (distinct) causes)]
    (-> node-load-info
        ;; Preserve source-value and disk-sha256 from the successful read.
        (dissoc :dependency-classifications)
        (assoc :dependency-error
          (cond-> (resource-io/invalid-content-error node-id nil :fatal resource exception)
            (coll/not-empty causes) (assoc :causes causes)
            ;; Reload metadata must survive failed loading, even for cycles.
            ;; It is independent of executable materialization dependencies.
            (coll/not-empty dependency-classifications)
            (assoc-in [:user-data :dependency-classifications] dependency-classifications))))))

(defn- node-load-info->prerequisite-proj-paths [{:keys [dependency-classifications]}]
  (dependency-classifications/select dependency-classifications #{:editor-prerequisite}))

(defn- check-missing-load-prerequisites [basis {:keys [node-id resource] :as node-load-info} proj-path->resource]
  (let [[missing-proj-path missing-resource]
        (coll/some
          (fn [prerequisite-proj-path]
            ;; File strips trailing slashes. Resolving "/player.go/" could
            ;; otherwise satisfy a malformed reference with "/player.go".
            (let [prerequisite-resource
                  (or (proj-path->resource prerequisite-proj-path)
                      (when (resource/proj-path? prerequisite-proj-path)
                        (workspace/resolve-resource basis resource prerequisite-proj-path)))]
              (when-not (and prerequisite-resource
                             (resource/exists? prerequisite-resource))
                (pair prerequisite-proj-path prerequisite-resource))))
          (node-load-info->prerequisite-proj-paths node-load-info))]
    (if-not missing-proj-path
      node-load-info
      (let [exception
            (ex-info
              (str "Unable to load prerequisite '" missing-proj-path "'.")
              {:ex-type :prerequisite-failed
               :prerequisite-proj-path missing-proj-path})

            causes
            (when missing-resource
              [(make-file-not-found-error node-id missing-resource)])]
        (node-load-info-dependency-error node-load-info exception causes)))))

(defn- validate-and-sort-load-prerequisites [node-load-infos basis old-node-ids-by-proj-path old-node-id->new-resource]
  ;; Bulk reloads do not claim materialization promises. Validate their read
  ;; results before any loader runs, propagating errors to dependent resources.
  ;; Preserve the dependency order where possible, giving prerequisites priority.
  (let [proj-path->info (coll/pair-map-by (comp resource/proj-path :resource) node-load-infos)
        proj-path->resource (fn [proj-path]
                              ;; New nodes might not be in the basis yet. Their
                              ;; supplied resources take precedence over old nodes.
                              (or (:resource (proj-path->info proj-path))
                                  (some->> (old-node-ids-by-proj-path proj-path)
                                           (old-node-id->new-resource))))
        node-load-infos (mapv #(check-missing-load-prerequisites basis % proj-path->resource) node-load-infos)
        proj-path->info (coll/pair-map-by (comp resource/proj-path :resource) node-load-infos)

        failed-loaded-prerequisites
        (coll/into-> node-load-infos {}
          (mapcat node-load-info->prerequisite-proj-paths)
          (distinct)
          (remove #(contains? proj-path->info %))
          (keep (fn [proj-path]
                  (when-let [node-id (old-node-ids-by-proj-path proj-path)]
                    (when-let [node (g/node-by-id basis node-id)]
                      (when (resource-node/node-loaded? basis node)
                        (when-let [errors (coll/not-empty (gt/get-property node basis :_output-jammers))]
                          (let [causes
                                (coll/into-> (coll/vals errors) [] (distinct))]
                            (pair proj-path {:dependency-error (g/error-aggregate causes)})))))))))]
    (loop [pending (mapv (comp vector resource/proj-path :resource)
                         (rseq node-load-infos))
           checked failed-loaded-prerequisites
           load-order []]
      (if (coll/empty? pending)
        (mapv checked load-order)
        (let [proj-path-chain (peek pending)
              proj-path (peek proj-path-chain)
              info (proj-path->info proj-path)]
          (cond
            (contains? checked proj-path)
            (recur (pop pending) checked load-order)

            (node-load-error info)
            (recur (pop pending) (assoc checked proj-path info) (conj load-order proj-path))

            :else
            (let [prerequisite-proj-paths
                  (node-load-info->prerequisite-proj-paths info)

                  cycle-start
                  (coll/first-where (set proj-path-chain)
                                    prerequisite-proj-paths)

                  failed-prerequisite
                  (coll/first-where (comp node-load-error checked)
                                    prerequisite-proj-paths)

                  unread-proj-paths
                  (coll/into-> prerequisite-proj-paths []
                    (filter #(contains? proj-path->info %))
                    (remove #(contains? checked %)))]
              (cond
                cycle-start
                (let [cycle-proj-paths
                      (conj (coll/into-> proj-path-chain []
                              (drop-while #(not= cycle-start %)))
                            cycle-start)

                      exception
                      (ex-info (str "Circular resource prerequisites: " (coll/join-to-string " -> " cycle-proj-paths))
                               {:ex-type :prerequisite-cycle :cycle-proj-paths cycle-proj-paths})]
                  (recur (pop pending) (assoc checked proj-path (node-load-info-dependency-error info exception nil))
                         (conj load-order proj-path)))

                failed-prerequisite
                (let [exception (ex-info (str "Unable to load prerequisite '" failed-prerequisite "'.")
                                         {:ex-type :prerequisite-failed :prerequisite-proj-path failed-prerequisite})]
                  (recur (pop pending) (assoc checked proj-path (node-load-info-dependency-error info exception [(node-load-error (checked failed-prerequisite))]))
                         (conj load-order proj-path)))

                (coll/empty? unread-proj-paths)
                (recur (pop pending) (assoc checked proj-path info) (conj load-order proj-path))

                :else
                (recur (coll/into-> unread-proj-paths pending
                         (map #(conj proj-path-chain %)))
                       checked
                       load-order)))))))))

(defn- report-node-load-info-defunload-issues! [workspace unloaded-proj-path? proj-path->resource-type node-load-infos]
  (let [unsafe-unloaded-proj-path?
        (fn unsafe-unloaded-proj-path? [proj-path]
          (and (unloaded-proj-path? proj-path)
               (not (:allow-unloaded-use (proj-path->resource-type proj-path)))))

        [unsafe-dependency-proj-paths-by-referencing-proj-path
         loaded-undesired-proj-paths]
        (iutil/into-multiple
          [{} #{}]
          [(keep (fn [{:keys [resource dependency-classifications]}]
                   (let [proj-path (resource/proj-path resource)]
                     (when-not (unloaded-proj-path? proj-path)
                       (let [unsafe-proj-paths
                             (coll/into-> (coll/keys dependency-classifications) #{}
                               (filter unsafe-unloaded-proj-path?))]
                         (when-not (coll/empty? unsafe-proj-paths)
                           (pair proj-path unsafe-proj-paths)))))))
           (comp
             (map (comp resource/proj-path :resource))
             (filter unloaded-proj-path?))]
          node-load-infos)]
    (report-found-defunload-issues! workspace unsafe-dependency-proj-paths-by-referencing-proj-path loaded-undesired-proj-paths)))

(defn read-nodes
  "Reads and returns node-load-infos for a sequence of node-id+resource-pairs.

  If a .defunload file exists in the project, resources matching one of its
  patterns are normally omitted from the returned node-load-infos. Their
  nodes still exist in the graph so that other resources can connect to them.
  Types with :allow-unloaded-use can serve as unloaded placeholders. Other
  excluded types with a :load-fn have ShellNodes that can materialize when
  their data is needed. When the editor has to materialize a defunloaded
  resource, the .defunload rules still apply to it. For example, its node
  is excluded from the project's automatic :save-data connections.

  During resource-sync, an excluded proj-path can have a previously loaded node.
  Read its requested replacement so that users of that node see external
  changes to the file. Also read prerequisites that need to be loaded before
  a selected resource's :load-fn can run, including their own prerequisites.
  Ordinary dependencies determine load order among the selected resources.
  When both ends of a dependency are being reloaded, load the dependency
  first where possible. A dependency outside that set can remain a shell.

  Args:
    basis
      The basis used to read workspace settings, find prerequisite nodes, and
      reuse source-value and disk-sha256 cached on existing ShellNodes.

    new-node-id+resource-pairs
      A sequence of pairs of [node-id, resource] to return node-load-infos for.
      The node-ids can refer to existing unmaterialized resource nodes or newly
      allocated ids. Recursively includes their unloaded prerequisites.

  Kv-args:
    :node-ids-to-read
      Optional. A set limiting the initially requested node-ids. Other supplied
      pairs remain available for recursively required prerequisites.

    :read-opts
      Optional. Reuses a read-options snapshot across materializations.

    :force-read
      Optional. Reads requested resources and their prerequisites even if
      defunloaded, without reporting .defunload issues.

    :read-node-load-info-fn
      Optional. Takes read-opts, node-id and resource. Defaults to reusing
      a cached shell read when available.

    :render-progress!
      Optional. A function that will be called to report progress as resources
      are read from disk.

    :resource-metrics
      Optional. A metrics-collector (see debug-util/make-metrics-collector) that
      will be updated with timings as resources are read from disk.

    :old-node-ids-by-proj-path
      Required for subsequent calls after the project has been loaded already.
      A map of proj-paths to the resource node-id that corresponded to that
      proj-path before the resource-sync. Used to look up information about the
      previous state of nodes that we may be about to replace with new nodes as
      part of the resource-sync. Should also contain entries for nodes that have
      been deleted earlier in the resource-sync if their previous state is
      still needed.

      For a move, the destination proj-path can instead map to the source
      node-id. This lets a replacement inherit the source's loaded state.
      When resolving a prerequisite, a supplied replacement takes precedence
      over the old node-id for the same proj-path.

    :old-node-id->new-resource
      Optional. Given a resource node-id from before the resource-sync,
      returns the resource that node or its replacement will have after the
      resource-sync. This lets us read a moved prerequisite at its destination
      proj-path before the graph transaction applies the move. Defaults to the
      node's resource in the supplied basis.

    :old-node-id->old-node-state
      Required for subsequent calls after the project has been loaded already.
      A function from an old resource node-id in the old-node-ids-by-proj-path
      map to a keyword reflecting its state prior to the resource-sync. Will be
      used in the event that a .defunload file exists in the project and one of
      the patterns therein matches the proj-path of the read resource.

      Acceptable return values:
        :loaded
          The old node for the defunloaded resource was loaded before the
          resource-sync was triggered. Its outputs or a referencing resource's
          prerequisites may have required it to load. Keep its replacement
          loaded so it continues to respond to external changes.

        :not-loaded
          The old node for the defunloaded resource had not ever been loaded
          before the resource-sync was triggered.

    :old-node-id->dependency-classifications
      Required for subsequent calls after the project has been loaded already.
      A function from an old resource node-id in the old-node-ids-by-proj-path
      map to its dependency classifications after the resource-sync. Returns
      nil for unknown or deleted nodes."
  [basis new-node-id+resource-pairs
   & {:keys [read-opts
             force-read
             read-node-load-info-fn
             node-ids-to-read
             old-node-id->dependency-classifications
             old-node-id->new-resource
             old-node-id->old-node-state
             old-node-ids-by-proj-path
             render-progress!
             resource-metrics]
      :or {old-node-id->dependency-classifications fn/constantly-nil
           old-node-id->new-resource (partial resource-node/as-resource basis)
           old-node-ids-by-proj-path {}
           read-node-load-info-fn (partial read-node-load-info-with-cached-read basis)
           render-progress! progress/null-render-progress!}
      :as read-nodes-opts}]
  {:pre [(or (nil? new-node-id+resource-pairs) (counted? new-node-id+resource-pairs))
         (or (nil? node-ids-to-read) (set? node-ids-to-read))
         (coll/every? #{:force-read
                        :node-ids-to-read
                        :old-node-id->dependency-classifications
                        :old-node-id->new-resource
                        :old-node-id->old-node-state
                        :old-node-ids-by-proj-path
                        :read-node-load-info-fn
                        :read-opts
                        :render-progress!
                        :resource-metrics}
                      (coll/keys read-nodes-opts))]}
  (let [[new-node-id+resource-pairs-by-proj-path
         requested-node-id+resource-pairs]
        (iutil/into-multiple
          [{} []]
          [(coll/pair-map-by node-id+resource-pair->proj-path)
           (if-not node-ids-to-read
             identity
             (filter (fn [[new-node-id]]
                       (contains? node-ids-to-read new-node-id))))]
          new-node-id+resource-pairs)

        workspace
        (some-> new-node-id+resource-pairs
                first
                second
                resource/workspace)

        unloaded-proj-path?
        (if (and workspace (not force-read))
          (g/raw-property-value basis workspace :unloaded-proj-path?) ; Returns fn/constantly-false if there is no .defunload file in the project.
          fn/constantly-false)

        {:keys [proj-path->resource-type] :as read-opts}
        (or read-opts
            (when workspace
              (workspace/make-read-opts
                basis workspace
                :resource-metrics resource-metrics)))

        read-node-load-info-fn
        (partial read-node-load-info-fn read-opts)

        ;; Principal resources are the requested nodes selected for the first
        ;; batch of reads. Filtering preserves the order of the supplied pairs
        ;; (resource-sync supplies them sorted by extension and proj-path).
        principal-node-id+resource-pairs
        (if (identical? fn/constantly-false unloaded-proj-path?)
          ;; No .defunload patterns apply to this read. The caller has already
          ;; selected the requested nodes.
          requested-node-id+resource-pairs
          (coll/into-> requested-node-id+resource-pairs []
            (filter
              (fn [[_node-id resource]]
                (let [proj-path (resource/proj-path resource)]
                  (if-not (unloaded-proj-path? proj-path)
                    true
                    ;; The proj-path is flagged as unloaded, but its old node
                    ;; may have materialized to supply an output or satisfy a
                    ;; prerequisite. Keep its replacement loaded in that case.
                    ;; A newly added excluded resource, or the replacement for
                    ;; an unloaded node, can stay out of this first batch.
                    (let [old-node-id (old-node-ids-by-proj-path proj-path)]
                      (cond
                        (nil? old-node-id)
                        false

                        (nil? old-node-id->old-node-state)
                        (throw (IllegalArgumentException. "Required old-node-id->old-node-state function was not provided."))

                        :else
                        (case (old-node-id->old-node-state old-node-id)
                          :loaded true
                          :not-loaded false)))))))))

        node-load-infos
        (read-node-load-infos-impl read-node-load-info-fn principal-node-id+resource-pairs (count principal-node-id+resource-pairs) render-progress!)]

    ;; Supplemental reads come from the prerequisites of the principal
    ;; resources. Each batch can introduce prerequisites of its own, so
    ;; inspect each newly read batch before settling the load order.
    (loop [node-load-infos (vec node-load-infos)
           read-node-ids (into #{} (map :node-id) node-load-infos)
           pending-node-load-infos node-load-infos]
      (let [read-proj-paths
            (coll/into-> node-load-infos #{}
              (map (comp resource/proj-path :resource)))

            prerequisite-node-id+resource-pairs
            (coll/into-> pending-node-load-infos []
              (mapcat node-load-info->prerequisite-proj-paths)
              (remove read-proj-paths)
              (distinct)
              (keep (fn [proj-path]
                      ;; Prefer the replacement over the old node at this
                      ;; proj-path. Resource-sync allocates the replacement's
                      ;; node-id before this read, but installs the new node
                      ;; in the graph afterwards. Looking only in the basis
                      ;; could therefore find a loaded node that is about to
                      ;; be deleted. The referencing :load-fn will use the
                      ;; replacement. Look for it in all the supplied pairs,
                      ;; including ones skipped in the first batch, so it can
                      ;; be loaded before the referencing resource.
                      (when-let [[node-id resource :as node-id+resource-pair]
                                 (or (new-node-id+resource-pairs-by-proj-path proj-path)
                                     ;; No replacement for this proj-path,
                                     ;; so look up the existing node in the
                                     ;; basis. Return its pair if it is still
                                     ;; unloaded. For a loaded node, reuse the
                                     ;; result of its earlier load. Validation
                                     ;; below records a missing file or a
                                     ;; failed load on the referencing resource
                                     ;; so its :load-fn is skipped.
                                     (when-let [node-id (old-node-ids-by-proj-path proj-path)]
                                       (when-let [node (g/node-by-id basis node-id)]
                                         (when-not (resource-node/node-loaded? basis node)
                                           (pair node-id (old-node-id->new-resource node-id))))))]
                        ;; Normally :allow-unloaded-use lets a defunloaded
                        ;; prerequisite remain a placeholder. When migrating
                        ;; a .collection, we must load each referenced .go
                        ;; so the collection can match script property
                        ;; overrides to component IDs on the game object.
                        ;; A placeholder has no component IDs, so saving the
                        ;; collection would discard those overrides.
                        (when (and (not (contains? read-node-ids node-id))
                                   (or force-read
                                       (resource/loaded? resource)
                                       (not (:allow-unloaded-use (resource/resource-type resource)))))
                          node-id+resource-pair)))))]

        (if (coll/empty? prerequisite-node-id+resource-pairs)
          (let [node-load-infos
                (validate-and-sort-load-prerequisites
                  (sort-node-load-infos-for-loading node-load-infos old-node-ids-by-proj-path old-node-id->dependency-classifications)
                  basis old-node-ids-by-proj-path old-node-id->new-resource)]
            (report-node-load-info-defunload-issues! workspace unloaded-proj-path? proj-path->resource-type node-load-infos)
            node-load-infos)
          (let [prerequisite-node-load-infos (read-node-load-infos-impl read-node-load-info-fn prerequisite-node-id+resource-pairs 0 render-progress!)]
            (recur (into node-load-infos prerequisite-node-load-infos)
                   (into read-node-ids (map :node-id) prerequisite-node-load-infos)
                   prerequisite-node-load-infos)))))))

(declare workspace)

(defn load-nodes!
  "Loads the batch in a single non-undoable transaction."
  [project prelude-tx-data node-load-infos postlude-tx-data render-progress! resource-metrics transact-opts]
  (let [{:keys [basis] :as tx-result}
        (g/transact
          (assoc transact-opts :undoable false)
          (e/concat
            prelude-tx-data
            (e/mapcat node-load-info->disk-state-tx-data node-load-infos)
            (when (coll/not-empty node-load-infos)
              (g/expand-ec
                (fn [evaluation-context]
                  ;; A connect-fn can populate the tx-cached :load-opts or
                  ;; :nodes-by-resource-path before all shells are connected.
                  (let [load-opts (evaluation-context-load-opts! project evaluation-context :tx-cache/replace)]
                    (load-nodes-tx-data load-opts node-load-infos progress/null-render-progress! render-progress! resource-metrics)))))
            postlude-tx-data
            (g/callback render-progress! (progress/make-indeterminate (localization/message "progress.finalizing")))))

        migrated-resource-node-ids
        (migrated-resource-node-ids basis (g/migrated-node-ids tx-result))

        migrated-proj-paths
        (into (sorted-set)
              (map #(resource/proj-path (resource-node/resource basis %)))
              migrated-resource-node-ids)]

    ;; Log any migrated proj-paths.
    ;; Disabled during tests to minimize log spam.
    (when (and (pos? (count migrated-proj-paths))
               (not (Boolean/getBoolean "defold.tests")))
      (log/info :message "Some files were migrated and will be saved in an updated format." :migrated-proj-paths migrated-proj-paths))

    migrated-resource-node-ids))

(defn get-resource-node
  "Returns the node id for a resource, or nil. A string path must be present
  in the workspace. A Resource can also identify a node for a missing file."
  ([project path-or-resource]
   (g/with-auto-evaluation-context evaluation-context
     (get-resource-node project path-or-resource evaluation-context)))
  ([project path-or-resource {:keys [basis-ref tx-data-context-atom] :as evaluation-context}]
   (when-let [resource (cond
                         (string? path-or-resource) (workspace/find-resource @basis-ref (workspace project evaluation-context) path-or-resource)
                         (resource/resource? path-or-resource) path-or-resource
                         :else (assert false (str (type path-or-resource) " is neither a path nor a resource: " (pr-str path-or-resource))))]
     (let [{:keys [load-opts]} @tx-data-context-atom
           {:keys [proj-path->resource-node-id]} load-opts
           proj-path (resource/proj-path resource)]
       (or (get proj-path->resource-node-id proj-path)
           (get (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse) proj-path)
           ;; The tx-cached :nodes-by-resource-path may lack a node created
           ;; by an earlier setter in this transaction.
           (get (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/replace) proj-path))))))

(defn get-project
  ([]
   (get-project (g/now)))
  ([basis]
   (g/graph-value basis :project-id)))

(defn workspace
  ([project]
   (g/raw-property-value (g/unsafe-basis) project :workspace))
  ([project evaluation-context]
   (g/node-value project :workspace evaluation-context)))

(defn materialize-referencers-before-file-moves!
  "Materializes referencers while all move sources are still readable.

  A moved directory or container file can have referencing resources among
  its own descendants."
  [project file-pairs]
  (when-not (coll/empty? file-pairs)
    (g/with-auto-evaluation-context evaluation-context
      (let [basis @(:basis-ref evaluation-context)
            workspace (workspace project evaluation-context)
            project-directory (workspace/project-directory basis workspace)

            moved-resources
            (coll/into-> file-pairs []
              (keep (fn [[^File source ^File target]]
                      (when (not= (.getPath source) (.getPath target))
                        (resource/file->proj-path project-directory source))))
              (keep (partial workspace/find-resource basis workspace))
              resource/xform-recursive-resources
              (remove resource/folder?))]
        ;; Only direct referencers need to update the moved proj-paths.
        ;; Save preparation handles any resulting cross-file migrations.
        (resource-node/materialize-resource-referencers!
          dependency-classifications/all project moved-resources evaluation-context)))))

(defn code-preprocessors
  ([project]
   (g/with-auto-evaluation-context evaluation-context
     (code-preprocessors project evaluation-context)))
  ([project evaluation-context]
   (let [workspace (workspace project evaluation-context)]
     (workspace/code-preprocessors workspace evaluation-context))))

(defn script-intelligence
  ([project]
   (g/with-auto-evaluation-context evaluation-context
     (script-intelligence project evaluation-context)))
  ([project evaluation-context]
   (g/node-value project :script-intelligence evaluation-context)))

(defn script-annotations [project evaluation-context]
  (g/node-value project :script-annotations evaluation-context))

(defn editor-localization-bundle [project evaluation-context]
  (g/node-value project :editor-localization-bundle evaluation-context))

(defn make-node-id+resource-pairs [resources]
  ;; Note: We sort the resources by extension and proj-path to achieve a
  ;; deterministic order for the assigned node-ids.
  (let [resources (->> resources
                       (remove resource/folder?)
                       (sort-by (juxt resource/type-ext
                                      resource/proj-path)))
        node-ids (g/take-node-ids (count resources))]
    (mapv pair
          node-ids
          resources)))

(defn- read-materialization-node-load-info [evaluation-context node-id resource read-opts proj-path->resource-node-id]
  (let [basis @(:basis-ref evaluation-context)
        workspace (resource/workspace resource)

        resource-type
        (resource/lookup-resource-type resource (:editable->type-ext->resource-type read-opts))

        read-result
        (g/node-value node-id :source-value+disk-sha256 evaluation-context)

        node-load-info
        (check-missing-load-prerequisites
          basis
          (make-node-load-info read-opts node-id resource resource-type read-result evaluation-context)
          (fn [proj-path]
            (some->> (proj-path->resource-node-id proj-path)
                     (resource-node/resource basis))))]
    (report-node-load-info-defunload-issues!
      workspace
      (g/raw-property-value basis workspace :unloaded-proj-path?)
      (:proj-path->resource-type read-opts)
      [node-load-info])
    node-load-info))

(defn- invalidate-migrated-save-data []
  (g/expand-ec
    (fn invalidate-migrated-save-data [evaluation-context]
      ;; A referencing resource can migrate a loaded prerequisite.
      ;; Use its updated save-value.
      (let [{:keys [basis-ref tx-data-context-atom]} evaluation-context
            migrated-node-ids (:migrated-node-ids @tx-data-context-atom)]
        (coll/into-> (migrated-resource-node-ids @basis-ref migrated-node-ids) []
          (mapcat
            (fn [node-id]
              [(g/invalidate-output node-id :save-data)
               (g/invalidate-output node-id :save-value)])))))))

(defn- materialize-resource-node [node-id evaluation-context]
  (let [{:keys [basis-ref]} evaluation-context
        resource (resource-node/resource @basis-ref node-id)
        workspace (resource/workspace resource)
        project (get-project @basis-ref)

        read-opts
        (workspace/evaluation-context-read-opts! workspace evaluation-context :tx-cache/reuse)

        {:keys [proj-path->resource-node-id] :as load-opts}
        (evaluation-context-load-opts! project evaluation-context :tx-cache/reuse)

        node-load-info
        (g/tx-cached-value! evaluation-context [::node-load-infos node-id]
          (read-materialization-node-load-info evaluation-context node-id resource read-opts proj-path->resource-node-id)
          :tx-cache/reuse)

        node-load-info
        (if (node-load-error node-load-info)
          node-load-info
          (try
            (let [prerequisite-node-ids
                  (coll/into-> (node-load-info->prerequisite-proj-paths node-load-info) #{}
                    (keep proj-path->resource-node-id))]
              ;; Each prerequisite shell declares and materializes its own
              ;; prerequisites before applying its load steps. Once this call
              ;; returns, our :load-fn can use the data from those nodes.
              (g/materialize-prerequisites! node-id prerequisite-node-ids evaluation-context)
              node-load-info)
            (catch ExceptionInfo exception
              (let [{:keys [ex-type cycle-node-ids prerequisite-node-id errors]} (ex-data exception)]
                (if-not (contains? #{:prerequisite-cycle :prerequisite-failed} ex-type)
                  (throw exception)
                  (let [node-proj-path (fn node-proj-path [node-id]
                                         (resource/proj-path (resource-node/resource @basis-ref node-id)))
                        message (if cycle-node-ids
                                  (str "Circular resource prerequisites: "
                                       (coll/join-to-string " -> " (e/map node-proj-path cycle-node-ids)))
                                  (str "Unable to load prerequisite '" (node-proj-path prerequisite-node-id) "'."))
                        exception (ex-info message (ex-data exception) exception)]
                    (node-load-info-dependency-error node-load-info exception (coll/vals errors))))))))]
    {:tx-data
     (e/concat
       (node-load-info->disk-state-tx-data node-load-info)
       (load-nodes-tx-data load-opts [node-load-info] progress/null-render-progress! progress/null-render-progress! nil)
       (invalidate-migrated-save-data))

     :cache-entries-fn
     (fn materialized-save-data-cache-entries [{:keys [basis] :as tx-result}]
       ;; A load-fn can fail after the resource was read successfully.
       (when-not (g/defective? basis node-id)
         (let [migrated-resource-node-ids (migrated-resource-node-ids basis (g/migrated-node-ids tx-result))]
           (loaded-save-data-cache-entries basis [node-load-info] project migrated-resource-node-ids))))}))

(defn- make-resource-node-tx-data-impl [project transpiler-tx-data-fn! node-id resource resource-type materialize-fn]
  {:pre [(g/node-id? project)
         (g/node-id? node-id)
         (resource/resource? resource)]}
  (let [node-type (resource-type->node-type resource-type)]
    (e/concat
      (let [node-properties {:_node-id node-id
                             :resource resource}]
        (g/add-node
          (if materialize-fn
            (g/construct-shell node-type node-properties materialize-fn)
            (g/construct node-type node-properties))))
      (g/connect node-id :node-id+resource project :node-id+resources)
      (transpiler-tx-data-fn! node-id resource)
      (when-let [connect-fn (:connect-fn resource-type)]
        (try
          (g/eager-tx-data
            (connect-fn project node-id resource))
          (catch ArityException exception
            (log/warn :msg (format "Unable to connect resource '%s'" (resource/proj-path resource)) :exception exception)
            (let [error-value
                  (resource-io/resource-load-error node-id resource exception)]
              (e/concat
                ;; Marking a shell defective must not invoke its load callback.
                (g/materialize-shell node-id)
                (g/mark-defective node-id node-type error-value)))))))))

(defn make-resource-node-tx-data [project transpiler-tx-data-fn! node-id resource resource-type]
  (let [materialize-fn
        (when (and (:load-fn resource-type)
                   (or (resource/loaded? resource)
                       (not (:allow-unloaded-use resource-type))))
          materialize-resource-node)]
    (make-resource-node-tx-data-impl project transpiler-tx-data-fn! node-id resource resource-type materialize-fn)))

(defn make-resource-nodes-tx-data [project node-id+resource-pairs]
  {:pre [(g/node-id? project)]}
  ;; Note: The node-id+resource-pairs come pre-sorted by extension and proj-path
  ;; from the node-id+resource-pairs function. We now further sort by node-type
  ;; since there isn't a one-to-one relationship between the extension and the
  ;; node-type. The idea is to achieve a deterministic load order for the nodes.
  (g/let-ec [transpiler-tx-data-fn! (get-transpiler-tx-data-fn! evaluation-context)
             basis @(:basis-ref evaluation-context)
             workspace (g/raw-property-value basis project :workspace)

             editable->type-ext->resource-type
             {true (resource/resource-types-by-type-ext basis workspace true)
              false (resource/resource-types-by-type-ext basis workspace false)}]

    (->> node-id+resource-pairs
         (mapv (fn [[node-id resource]]
                 (let [resource-type (resource/lookup-resource-type resource editable->type-ext->resource-type)]
                   [node-id resource resource-type])))
         (coll/sort-by (fn [[_node-id _resource resource-type]]
                         (:k (resource-type->node-type resource-type))))
         (e/map (fn [[node-id resource resource-type]]
                  (make-resource-node-tx-data project transpiler-tx-data-fn! node-id resource resource-type))))))

(defn load-project!
  ([project]
   (load-project! project progress/null-render-progress!))
  ([project render-progress!]
   (load-project! project render-progress! (g/node-value project :resources)))
  ([project render-progress! resources]
   (assert (empty? (g/node-value project :node-id+resources)) "load-project should only be used when loading an empty project")
   (let [process-metrics (du/make-metrics-collector)
         transaction-metrics (du/make-metrics-collector)
         node-id+resource-pairs (make-node-id+resource-pairs resources)]
     (du/measuring process-metrics :make-new-nodes
       (g/transact {:full-invalidation true
                    :metrics transaction-metrics
                    :undoable false}
         (make-resource-nodes-tx-data project node-id+resource-pairs)))
     (render-progress! progress/done)
     (du/when-metrics
       (reset! load-metrics-atom
               {:new-nodes-by-path (g/node-value project :nodes-by-resource-path)
                :process-metrics @process-metrics
                :resource-metrics {}
                :transaction-metrics @transaction-metrics}))
     project)))

(defn all-save-data
  ([project]
   (g/node-value project :save-data))
  ([project evaluation-context]
   (g/node-value project :save-data evaluation-context)))

(defn dirty-save-data
  ([project]
   (g/node-value project :dirty-save-data))
  ([project evaluation-context]
   (g/node-value project :dirty-save-data evaluation-context)))

(defn upgraded-file-formats-save-data
  ([include-non-editable-directories project]
   (g/with-auto-evaluation-context evaluation-context
     (upgraded-file-formats-save-data include-non-editable-directories project evaluation-context)))
  ([include-non-editable-directories project evaluation-context]
   (let [upgraded-resource-type? (complement code.resource/code-resource-type?)

         upgraded-editable-save-data
         (filterv (comp upgraded-resource-type? resource/resource-type :resource)
                  (all-save-data project evaluation-context))]

     (if-not include-non-editable-directories
       upgraded-editable-save-data
       (let [live-run-evaluation-context (g/live-run-evaluation-context evaluation-context)
             workspace (g/valid-node-value project :workspace live-run-evaluation-context)
             resources-by-proj-path (g/valid-node-value workspace :resource-map live-run-evaluation-context)
             resource-nodes-by-proj-path (g/tx-cached-node-value! project :nodes-by-resource-path live-run-evaluation-context :tx-cache/reuse)]
         (into upgraded-editable-save-data
               (keep (fn [[proj-path node-id]]
                       (when-let [resource (resources-by-proj-path proj-path)]
                         (when (and (not (resource/editable? resource))
                                    (resource/file-resource? resource)
                                    (resource/loaded? resource))
                           (let [resource-type (resource/resource-type resource)]
                             (when (and (:write-fn resource-type)
                                        (not (code.resource/code-resource-type? resource-type)))
                               ;; Upgrades must apply load-time migrations.
                               (let [save-value (g/node-value node-id :save-value evaluation-context)]
                                 (when-not (g/error-value? save-value)
                                   (resource-node/make-save-data node-id resource save-value true)))))))))
               resource-nodes-by-proj-path))))))

(declare make-count-progress-steps-tracer make-progress-tracer)

(defn save-data-with-progress [project evaluation-context save-data-fn render-progress!]
  {:pre [(ifn? save-data-fn)
         (ifn? render-progress!)]}
  (ui/with-progress [render-progress! render-progress!]
    (let [step-count (AtomicLong.)

          step-count-tracer
          (make-count-progress-steps-tracer :save-data step-count)

          progress-message-fn
          (constantly (localization/message "progress.saving"))]
      (render-progress! (progress/make (localization/message "progress.saving")))
      (save-data-fn project (g/dry-run-evaluation-context evaluation-context step-count-tracer))
      (let [progress-tracer
            (make-progress-tracer :save-data (.get step-count) progress-message-fn render-progress!)]
        (save-data-fn project (assoc evaluation-context :tracer progress-tracer))))))

(defn- migration-failure-reason [basis node-id resource]
  (cond
    (not (and (resource/file-resource? resource) (resource/editable? resource))) :non-editable
    (resource/read-only? resource) :read-only
    (g/defective? basis node-id) :load-error))

(defn- current-migration-scan
  [previous-scan workspace migration-proj-paths {:keys [basis-ref] :as evaluation-context}]
  (let [resource-snapshot
        (g/raw-property-value @basis-ref workspace :resource-snapshot)

        {:keys [editable->type-ext->resource-type]}
        (workspace/evaluation-context-read-opts! workspace evaluation-context :tx-cache/reuse)]
    ;; Loading a batch can add migrations. If a migration disappeared or a
    ;; resource sync changed the nodes or how proj-paths resolve, start over.
    (if (and (identical? resource-snapshot (:resource-snapshot previous-scan))
             (= editable->type-ext->resource-type (:editable->type-ext->resource-type previous-scan))
             (set/subset? (:migration-proj-paths previous-scan) migration-proj-paths))
      previous-scan
      {:resource-snapshot resource-snapshot
       :editable->type-ext->resource-type editable->type-ext->resource-type
       :migration-proj-paths #{}
       :scanned-referencer-exts #{}
       :referencer-node-ids-by-prerequisite-proj-path {}
       :referencers {}})))

(defn- matching-migration-proj-paths
  [read-opts migration-info-by-proj-path referenced-proj-paths node-id resource node-load-info evaluation-context]
  ;; Several migrations may share one referencer. Only get its original
  ;; source-value if a migration needs to inspect it.
  (let [referencer-source-value
        (delay
          (or (:source-value node-load-info)
              (g/node-value node-id :source-value evaluation-context)
              ;; Non-editable nodes may have released the source-value.
              (g/node-value node-id :non-materializing-save-value evaluation-context)))]
    (coll/into-> referenced-proj-paths #{}
      (filter (fn [proj-path]
                (when-let [migration-info (migration-info-by-proj-path proj-path)]
                  (if-let [referencer-needs-migration? (:referencer-needs-migration? migration-info)]
                    (referencer-needs-migration? read-opts resource @referencer-source-value proj-path)
                    true)))))))

(defn- migration-referencers
  [project migration-info-by-proj-path previous-scan {:keys [basis-ref] :as evaluation-context}]
  ;; A referencer that reads data from another resource during load-time
  ;; migration must declare that resource as an editor prerequisite.
  (let [selected-classifications #{:editor-prerequisite}
        migration-proj-paths (coll/key-set migration-info-by-proj-path)

        resources
        (coll/into-> (coll/vals migration-info-by-proj-path) []
          (map :resource))

        workspace (resource/workspace (first resources))

        {:keys [scanned-referencer-exts referencer-node-ids-by-prerequisite-proj-path] :as migration-scan}
        (current-migration-scan previous-scan workspace migration-proj-paths evaluation-context)

        ;; Suppose /a.go uses both /first.label and /second.label, while
        ;; /b.go uses only /second.label. When migrating /first.label, we
        ;; read both game objects but only need to load /a.go. Loading it
        ;; can reveal that /second.label also has a legacy scale to migrate.
        ;; The index tells us to read /b.go again on the next pass without
        ;; rereading every other unopened game object.
        newly-relevant-node-ids
        (coll/into-> migration-proj-paths #{}
          (remove (:migration-proj-paths migration-scan))
          (mapcat referencer-node-ids-by-prerequisite-proj-path))

        initial-result
        (assoc migration-scan
          :migration-proj-paths migration-proj-paths
          :node-load-infos-by-node-id {})]
    (resource-node/reduce-referencer-candidates
      potential-dependencies/referencer-exts
      selected-classifications project resources evaluation-context
      initial-result
      (fn [result node-id resource read-opts]
        ;; Loading a batch can materialize referencers, and the user may
        ;; have edited a loaded resource since the previous pass. Query
        ;; loaded nodes on every pass so we see their current references.
        ;; If a defective node cannot supply its dependency classifications,
        ;; referenced-proj-paths returns nil. We can still read the file to
        ;; identify which migrations to report as failed for that referencer.
        (let [ext (resource/type-ext resource)
              loaded (resource-node/loaded? @basis-ref node-id)

              referenced-proj-paths
              (when loaded
                (resource-node/referenced-proj-paths selected-classifications node-id resource evaluation-context))]
          (if (and (nil? referenced-proj-paths)
                   (contains? scanned-referencer-exts ext)
                   (not (contains? newly-relevant-node-ids node-id)))
            result
            (let [;; Project search can cache the source-value of an unopened
                  ;; file on its shell node. An external edit before the next
                  ;; resource sync can add or remove references, and migrating
                  ;; the cached value could overwrite that edit. Read the file
                  ;; directly both when building the index and when a later
                  ;; pass selects it for a newly discovered migration.
                  node-load-info
                  (when-not referenced-proj-paths
                    (read-node-load-info read-opts node-id resource))

                  referenced-proj-paths
                  (or referenced-proj-paths
                      (dependency-classifications/select (:dependency-classifications node-load-info) selected-classifications))

                  ;; Index other prerequisites without retaining potentially
                  ;; large source-values for the duration of the save.
                  result
                  (cond-> (update result :scanned-referencer-exts conj ext)
                    node-load-info
                    (update :referencer-node-ids-by-prerequisite-proj-path
                            (fn [index]
                              (coll/reduce-> referenced-proj-paths index
                                (remove migration-proj-paths)
                                (fn [index proj-path]
                                  (update index proj-path coll/conj-set node-id))))))

                  proj-paths
                  (matching-migration-proj-paths read-opts migration-info-by-proj-path referenced-proj-paths
                                                 node-id resource node-load-info evaluation-context)]
              (if (coll/empty? proj-paths)
                (update result :referencers dissoc node-id)
                (cond-> (assoc-in result [:referencers node-id] proj-paths)
                  (not (or loaded (migration-failure-reason @basis-ref node-id resource)))
                  (assoc-in [:node-load-infos-by-node-id node-id] node-load-info))))))))))

(defn- migration-source-value [node-id resource resource-type evaluation-context]
  (if (resource/editable? resource)
    (g/valid-node-value node-id :source-value evaluation-context)
    ;; Upgrade All Files can write non-editable files. Their nodes release
    ;; the source-value after loading, so recover it only for this operation.
    (let [read-opts
          (workspace/evaluation-context-read-opts! (resource/workspace resource) evaluation-context :tx-cache/reuse)]
      (some-> (resource-io/read-source-value+disk-sha256 read-opts node-id resource resource-type)
              resource-io/with-translated-error-thrown!
              key))))

(defn- pending-migration-info [{:keys [node-id resource save-value]} {:keys [basis-ref] :as evaluation-context}]
  (let [resource-type (resource/resource-type resource @basis-ref)]
    (when-let [migration-info-fn (:migration-info-fn resource-type)]
      (when-not (resource/read-only? resource)
        (let [source-value
              (migration-source-value node-id resource resource-type evaluation-context)

              migration-info (migration-info-fn source-value save-value)]
          (when-not (or (nil? migration-info) (map? migration-info))
            (throw (IllegalArgumentException.
                     "Expected :migration-info-fn to return nil or a migration-info map.")))
          (when migration-info
            (pair (resource/proj-path resource) (assoc migration-info :resource resource))))))))

(defn- forced-migration-node-load-infos [project node-load-infos-by-node-id {:keys [basis-ref] :as evaluation-context}]
  ;; Use the same reads for discovery and loading. Prerequisites that were
  ;; outside the scan also need current disk contents. A defunloaded resource
  ;; with :allow-unloaded-use has no materialize-fn, so g/materialize-node!
  ;; cannot load it or its prerequisites.
  (let [node-id+resource-pairs
        (coll/into-> (coll/vals node-load-infos-by-node-id) []
          (map (fn [{:keys [node-id resource]}]
                 (pair node-id resource))))]
    (read-nodes @basis-ref node-id+resource-pairs
      :force-read true
      :read-node-load-info-fn
      (fn read-migration-node-load-info [read-opts node-id resource]
        (or (node-load-infos-by-node-id node-id)
            (read-node-load-info read-opts node-id resource)))
      :old-node-ids-by-proj-path
      (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse))))

(defn load-migration-referencers!
  "Applies a forced migration load on the system thread before a fresh save."
  [project force-loaded-node-load-infos]
  ;; Another operation might have materialized a prerequisite during the read.
  ;; Never load it twice or overwrite an edit made in the meantime.
  (let [basis (g/now)

        pending-node-load-infos
        (coll/into-> force-loaded-node-load-infos []
          (filter (fn [{:keys [node-id resource]}]
                    (and (= resource (resource-node/as-resource basis node-id))
                         (not (resource-node/loaded? basis node-id))))))]
    (when (coll/not-empty pending-node-load-infos)
      (let [migrated-node-ids
            (load-nodes! project
                         nil
                         pending-node-load-infos
                         (invalidate-migrated-save-data)
                         progress/null-render-progress!
                         nil
                         nil)]
        (cache-loaded-save-data! pending-node-load-infos project migrated-node-ids)))))

(defn- record-migration-failure [result migration-info-by-proj-path proj-paths resource migration-failure-reason]
  (let [referencer-proj-path (resource/proj-path resource)]
    (coll/reduce-> proj-paths result
      (fn [result proj-path]
        (-> result
            (assoc-in [:failed-migrations proj-path :description] (:description (migration-info-by-proj-path proj-path)))
            (assoc-in [:failed-migrations proj-path :referencers referencer-proj-path] migration-failure-reason))))))

(defn- finalize-migration-save-data [save-datas migration-info-by-proj-path referencers {:keys [basis-ref] :as evaluation-context}]
  (let [basis @basis-ref
        included-node-ids (coll/into-> save-datas #{} (map :node-id))

        ;; Write the receiving files before removing their source data.
        [sources others]
        (coll/separate-by (comp migration-info-by-proj-path resource/proj-path :resource) save-datas)

        result
        (coll/reduce-kv-> referencers {:save-datas others}
          (fn [result node-id proj-paths]
            (let [resource (resource-node/resource basis node-id)
                  migration-failure-reason (migration-failure-reason basis node-id resource)]
              (cond
                migration-failure-reason
                (record-migration-failure result migration-info-by-proj-path proj-paths resource migration-failure-reason)

                (contains? included-node-ids node-id)
                result

                :else
                ;; Defunloaded nodes have no automatic save connection.
                ;; Include their migration changes here. Only a failed write
                ;; needs a temporary connection for subsequent saves.
                (let [save-data
                      (g/node-value node-id :save-data evaluation-context)]
                  (cond
                    (or (g/error? save-data) (nil? (:save-value save-data)))
                    (record-migration-failure result migration-info-by-proj-path proj-paths resource :save-error)

                    (:dirty save-data)
                    (update result :save-datas conj save-data)

                    :else result))))))]
    (-> result
        (update :save-datas into sources)
        (assoc :migration-info-by-proj-path migration-info-by-proj-path
               :migration-referencers referencers))))

(defn failed-migrations
  "Returns migration failures grouped by the migrated resource's proj-path.

  Combines failures found by prepare-save-data! with errors encountered
  while writing referencers. Report a failure only if the save removed the
  original data from the resource that the referencer depends on.

  Each entry has a localized :description of the original data (possibly nil)
  and a :referencers map from referencer proj-path to failure reason.
  For example, if saving a .label removed its legacy scale but writing a
  .go that uses it failed, the .label entry describes the original scale
  and lists the .go with reason :save-error. If writing the .label failed,
  it has no entry in the report.

  Returns nil if no migrations were pending, or an empty map if none of
  the pending migrations had reportable failures."
  [{:keys [migration-info-by-proj-path migration-referencers] :as prepared-save-data}
   {:keys [written-save-datas save-errors]}]
  (when (coll/not-empty migration-info-by-proj-path)
    (let [result
          (coll/reduce-> save-errors prepared-save-data
            (fn [result {:keys [node-id resource]}]
              (if-let [proj-paths (migration-referencers node-id)]
                (record-migration-failure result migration-info-by-proj-path proj-paths resource :save-error)
                result)))

          written-proj-paths
          (coll/into-> written-save-datas :eduction
            (map (comp resource/proj-path :resource)))]
      (select-keys (:failed-migrations result) written-proj-paths))))

(defn pending-migration-save-tx-data
  "Tracks failed writes of defunloaded referencers until they are saved.

  Run on the system thread in the transaction that updates disk state.
  Connect the node's current save-data so that retries include later edits
  and the editor still prompts to save when closing the project."
  [basis {:keys [failed-defunloaded-referencers written-disk-states-by-node-id]} endpoint-invalidated-since-snapshot?]
  (let [project (get-project basis)]
    [(coll/into-> failed-defunloaded-referencers :eduction
       (keep (fn [{:keys [node-id resource]}]
               (when (and (= resource (resource-node/as-resource basis node-id))
                          (not (g/defective? basis node-id))
                          (not (g/connected? basis node-id :save-data project :pending-migration-save-data)))
                 (g/connect node-id :save-data project :pending-migration-save-data)))))
     (coll/into-> (g/inputs basis project :pending-migration-save-data) :eduction
       (keep (fn [arc]
               (let [node-id (gt/source-id arc)]
                 (when (and (contains? written-disk-states-by-node-id node-id)
                            (not (endpoint-invalidated-since-snapshot? (g/endpoint node-id :save-data))))
                   (g/disconnect node-id :save-data project :pending-migration-save-data))))))]))

(defn prepare-save-data!
  "Plans cross-file migrations before writing any files.

  On the first call for each save operation, pass nil as the migration-scan
  argument. This starts a fresh index of editor prerequisites if the save
  requires any migrations. Reuse the index only between passes of the same
  save operation, since files may change on disk between saves.

  Returns a map with one of two results.

  :force-loaded-node-load-infos contains the node-load-infos read for
  unopened referencers and their prerequisites. Pass them to
  load-migration-referencers! on the system thread, then call prepare-save-data!
  again with a fresh evaluation-context and the returned :migration-scan
  as the last argument. Repeat until the result contains :save-datas.

  :save-datas contains the save-data entries in write order or an error from
  save-data-fn. When there are pending migrations, pass the returned map
  and the post-save-actions to failed-migrations to combine failures found
  during preparation with individual write errors."
  [project evaluation-context save-data-fn render-progress! migration-scan]
  (let [save-datas
        (save-data-with-progress project evaluation-context save-data-fn render-progress!)

        migration-info-by-proj-path
        (when-not (g/error? save-datas)
          (coll/into-> save-datas {}
            (keep #(pending-migration-info % evaluation-context))))]
    (if (coll/empty? migration-info-by-proj-path)
      {:save-datas save-datas}
      (let [{:keys [referencers node-load-infos-by-node-id] :as migration-scan}
            (migration-referencers project migration-info-by-proj-path migration-scan evaluation-context)]
        (if (coll/empty? node-load-infos-by-node-id)
          (finalize-migration-save-data save-datas migration-info-by-proj-path referencers evaluation-context)
          ;; Loading a referencer can migrate another prerequisite. The next
          ;; save snapshot will include those migrations as well.
          {:migration-scan (dissoc migration-scan :node-load-infos-by-node-id)
           :force-loaded-node-load-infos
           (forced-migration-node-load-infos project node-load-infos-by-node-id evaluation-context)})))))

(defn make-count-progress-steps-tracer [watched-label ^AtomicLong step-count]
  (fn [state node output-type label]
    (when (and (= label watched-label) (= state :begin) (= output-type :output))
      (.getAndIncrement step-count))))

(defn make-progress-tracer [watched-label step-count progress-message-fn render-progress!]
  (let [steps-done (atom #{})
        initial-progress-message (progress-message-fn nil)
        progress (atom (progress/make initial-progress-message step-count))]
    (fn [state node output-type label]
      (when (and (= label watched-label) (= output-type :output))
        (case state
          :begin
          (let [progress-message (progress-message-fn node)]
            (render-progress! (swap! progress
                                     #(progress/with-message % (or progress-message
                                                                   (progress/message %)
                                                                   localization/empty-message)))))

          :end
          (let [already-done (loop []
                               (let [old @steps-done
                                     new (conj old node)]
                                 (if (compare-and-set! steps-done old new)
                                   (get old node)
                                   (recur))))]
            (when-not already-done
              (render-progress! (swap! progress progress/advance 1))))

          :fail
          nil)))))

(handler/defhandler :edit.undo :global
  (enabled? [] (g/has-undo? :undo/global))
  (run []
    (g/undo! :undo/global)
    (lsp/check-if-polled-resources-are-modified! (lsp/get-lsp))))

(handler/defhandler :edit.redo :global
  (enabled? [] (g/has-redo? :undo/global))
  (run []
    (g/redo! :undo/global)
    (lsp/check-if-polled-resources-are-modified! (lsp/get-lsp))))

(handler/register-menu! ::menubar :editor.app-view/view
  [{:label (localization/message "menu.project")
    :id ::project
    :children [{:label (localization/message "command.project.build")
                :command :project.build}
               {:label (localization/message "command.project.clean-build")
                :command :project.clean-build}
               {:label (localization/message "command.project.build-html5")
                :command :project.build-html5}
               {:label (localization/message "command.project.clean-build-html5")
                :command :project.clean-build-html5}
               {:label (localization/message "command.project.bundle")
                :id ::bundle
                :command :project.bundle}
               {:label (localization/message "command.project.rebundle")
                :command :project.rebundle}
               {:label (localization/message "command.project.fetch-libraries")
                :command :project.fetch-libraries}
               {:label (localization/message "command.project.reload-editor-scripts")
                :command :project.reload-editor-scripts}
               {:label :separator}
               {:label (localization/message "command.file.open-shared-editor-settings")
                :command :file.open-shared-editor-settings}
               {:label (localization/message "command.file.open-liveupdate-settings")
                :command :file.open-liveupdate-settings}
               {:label :separator
                :id ::targets}
               {:label :separator
                :id ::project-end}]}])

(defn- update-selection [s open-resource-nodes active-resource-node selection-value]
  (->> (assoc s active-resource-node selection-value)
       (filter (comp (set open-resource-nodes) first))
       (into {})))

(defn- perform-selection [basis project all-selections]
  (let [all-node-ids (coll/into-> all-selections []
                       (mapcat val)
                       (map outline/selection-node-id)
                       (distinct))]
    (concat
      (g/set-property project :all-selections all-selections)
      (for [arc (g/inputs basis project :all-selected-node-ids)]
        (g/disconnect (gt/source-id arc) (gt/source-label arc) project :all-selected-node-ids))
      (for [arc (g/inputs basis project :all-selected-node-properties)]
        (g/disconnect (gt/source-id arc) (gt/source-label arc) project :all-selected-node-properties))
      (for [arc (g/inputs basis project :all-selected-node-outlines)
            :when (not (contains? all-selections (gt/source-id arc)))]
        (g/disconnect (gt/source-id arc) (gt/source-label arc) project :all-selected-node-outlines))
      (for [[resource-node _selection] all-selections
            :when (coll/not-any? #(= resource-node (gt/source-id %))
                                 (g/inputs basis project :all-selected-node-outlines))]
        (g/connect resource-node :node-outline project :all-selected-node-outlines))
      (for [node-id all-node-ids]
        (concat
          (g/connect node-id :_node-id project :all-selected-node-ids)
          (g/connect node-id :_properties project :all-selected-node-properties))))))

(defn select
  [project resource-node node-ids open-resource-nodes evaluation-context]
  (assert (every? some? node-ids) "Attempting to select nil values")
  (let [{:keys [basis-ref]} evaluation-context
        node-ids (if (seq node-ids)
                   (-> node-ids distinct vec)
                   [resource-node])
        old-all-selections (g/node-value project :all-selections evaluation-context)
        all-selections (update-selection old-all-selections open-resource-nodes resource-node node-ids)]
    (when (not= old-all-selections all-selections)
      (perform-selection @basis-ref project all-selections))))

(defn- perform-sub-selection
  ([project all-sub-selections]
   (g/set-property project :all-sub-selections all-sub-selections)))

(defn sub-select
  ([project resource-node sub-selection open-resource-nodes]
   (g/update-property project :all-sub-selections update-selection open-resource-nodes resource-node sub-selection)))

(defn- remap-selection [m key-m val-fn]
  (reduce (fn [m [old new]]
            (if-let [v (get m old)]
              (-> m
                  (dissoc old)
                  (assoc new (val-fn [new v])))
              m))
          m key-m))

(def ^:private make-resource-nodes-by-proj-path-map
  (partial into {} (map (juxt (comp resource/proj-path second) first))))

(defn perform-resource-change-plan! [plan project render-progress!]
  (let [process-metrics (du/make-metrics-collector)
        resource-metrics (du/make-metrics-collector)
        transaction-metrics (du/make-metrics-collector)
        transact-opts {:metrics transaction-metrics
                       :undoable false}

        collected-properties-by-resource
        (du/measuring process-metrics :collect-overridden-properties
          (g/with-auto-evaluation-context evaluation-context
            (coll/reduce-> (:transfer-overrides plan) {}
              (fn [collected [resource old-node-id]]
                ;; Suppose one game object still references /original.script
                ;; with speed overridden to 7, and another uses /renamed.script
                ;; with speed overridden to 42. Reverting the edited rename can
                ;; replace both the missing-file node and the renamed script
                ;; node with one /original.script node. Merge the entries by
                ;; [override-id node-key] so each game object keeps its value.
                (let [properties
                      (du/measuring resource-metrics (resource/proj-path resource) :collect-overridden-properties
                        (g/collect-overridden-properties old-node-id evaluation-context))]
                  (update collected resource coll/merge properties))))))]
    ;; Significant resource changes can replace or delete nodes referenced
    ;; by existing undo entries, so clear undo before the first mutation.
    ;; Doing this up front also prevents a failed reload from leaving stale
    ;; undo entries. All transactions from this point on will be
    ;; non-undoable. Find out if we have any significant changes, but take
    ;; care to exclude non-change information such as the list of :kept
    ;; resources from this check.
    (when (coll/any? coll/not-empty (coll/vals (dissoc plan :invalidate-outputs :kept)))
      (g/reset-undo! :undo/global))

    ;; A loader in this batch can evaluate a changed resource's outputs.
    (when-let [node-ids (coll/not-empty (:invalidate-outputs plan))]
      ;; Invalidate all outputs of changed stateless nodes
      (du/measuring process-metrics :invalidate-outputs
        (du/if-metrics
          (let [basis (g/now)]
            (doseq [node-id node-ids]
              (du/measuring resource-metrics (resource/proj-path (resource-node/resource basis node-id)) :invalidate-outputs
                (g/transact transact-opts (g/invalidate node-id)))))
          (g/transact transact-opts (e/map g/invalidate node-ids)))))

    (g/with-evaluation-context [old-evaluation-context (g/make-evaluation-context)]
      (let [old-basis @(:basis-ref old-evaluation-context)
            old-node-ids-by-proj-path (g/tx-cached-node-value! project :nodes-by-resource-path old-evaluation-context :tx-cache/reuse)
            new-node-id+resource-pairs (make-node-id+resource-pairs (:new plan))
            workspace (workspace project old-evaluation-context)

            new-node-ids-by-proj-path
            (make-resource-nodes-by-proj-path-map new-node-id+resource-pairs)

            target-resource-by-old-node-id
            (coll/into->
              (:transfer-overrides plan)
              (into {} (:redirect plan))
              (map (fn [[target-resource old-node-id]]
                     (pair old-node-id target-resource))))

            ;; read-nodes resolves prerequisites before the graph transaction
            ;; applies the plan. Remove the old proj-paths of deleted and
            ;; redirected nodes, then index redirects by destination proj-path.
            ;; For example, when /level.collection moves to /world.collection,
            ;; a reloaded collection proxy referencing /world.collection should
            ;; find the surviving collection node-id even if a missing-file node
            ;; previously occupied that proj-path.
            surviving-node-ids-by-proj-path
            (let [vacated-proj-paths
                  (e/map (fn [node-id]
                           (let [resource (resource-node/resource old-basis node-id)]
                             (resource/proj-path resource)))
                         (e/concat (:delete plan)
                                   (e/map first
                                          (:redirect plan))))]
              (into (reduce dissoc old-node-ids-by-proj-path vacated-proj-paths)
                    (make-resource-nodes-by-proj-path-map (:redirect plan))))

            resource->node-id
            (comp (some-fn new-node-ids-by-proj-path surviving-node-ids-by-proj-path)
                  resource/proj-path)

            old->new
            (coll/into-> (:transfer-overrides plan) {}
              (map (fn [[resource old-node-id]]
                     (pair old-node-id (resource->node-id resource)))))

            ;; The plan includes every replacement, even for unopened files.
            ;; Only nodes that inherit actual overrides must be materialized.
            new-original-node-ids
            (coll/into-> old->new #{}
              (keep (fn [[old-node-id new-node-id]]
                      (when (g/overrides old-basis old-node-id)
                        new-node-id))))

            ;; Moving an unmaterialized .go over a missing prototype keeps the
            ;; moved node's id. Load it at its destination along with the other
            ;; replacements so its instances inherit its components.
            redirected-original-node-id+resource-pairs
            (coll/into-> (:redirect plan) []
              (keep (fn [[node-id resource]]
                      (when (and (contains? new-original-node-ids node-id)
                                 (g/shell-node? (g/node-by-id old-basis node-id)))
                        (pair node-id resource)))))

            reload-node-ids-by-proj-path
            (into new-node-ids-by-proj-path
                  (make-resource-nodes-by-proj-path-map redirected-original-node-id+resource-pairs))

            resource->reload-node-id
            (comp reload-node-ids-by-proj-path resource/proj-path)

            ;; A moved source may have been loaded before the resource-sync.
            ;; Record it under the destination proj-path so its replacement is
            ;; read even when .defunload matches that proj-path.
            loaded-predecessors-by-proj-path
            (coll/into-> (:transfer-overrides plan) {}
              (keep (fn [[resource old-node-id]]
                      (when (and (resource->reload-node-id resource)
                                 (resource-node/loaded? old-basis old-node-id))
                        (pair (resource/proj-path resource)
                              old-node-id)))))

            node-ids-to-read
            (coll/into-> (coll/keys loaded-predecessors-by-proj-path) new-original-node-ids
              (map reload-node-ids-by-proj-path))]

        (let [prelude-tx-data
              (e/concat
                ;; Create the new nodes in the graph.
                (make-resource-nodes-tx-data project new-node-id+resource-pairs)

                ;; Convert shell nodes into real nodes before repointing the
                ;; overrides. Their actual load transaction steps will be
                ;; applied in prerequisite order after deleting the old nodes,
                ;; all in this same transaction.
                (e/map g/materialize-shell new-original-node-ids)

                ;; Transfer overrides before we delete the old originals below.
                (du/if-metrics
                  ;; Doing metrics - Submit separate transaction steps for each
                  ;; resource.
                  (e/map (fn make-transfer-overrides-tx-data [[resource old-node-id]]
                           (g/transfer-overrides {old-node-id (resource->node-id resource)}))
                         (:transfer-overrides plan))

                  ;; Not doing metrics - submit as a single transaction step.
                  (g/transfer-overrides old->new))

                ;; Must delete old versions of resource nodes before loading to
                ;; avoid load functions finding these when doing lookups of
                ;; dependencies.
                (e/map g/delete-node (:delete plan))

                ;; Load functions look up both new and redirected dependencies.
                (e/map (fn [[node-id resource]] (g/set-property node-id :resource resource))
                       (:redirect plan)))

              postlude-tx-data
              (g/expand-ec
                (fn transfer-outgoing-arcs-tx-data [evaluation-context]
                  (let [basis @(:basis-ref evaluation-context)]
                    (e/mapcat
                      (fn [[source-resource output-arcs]]
                        (let [source-node (resource->node-id source-resource)
                              existing-arcs (set (gu/explicit-outputs basis source-node))]
                          (coll/into-> output-arcs :eduction
                            (remove existing-arcs)
                            ;; If the target still exists, it was not replaced.
                            ;; Reloaded targets have already reestablished their
                            ;; incoming arcs.
                            (keep (fn [[source-label [target-node target-label]]]
                                    ;; Only the original node holds the unsaved
                                    ;; migration. Never retry a replacement.
                                    (when (and (not (and (= project target-node)
                                                         (= :pending-migration-save-data target-label)))
                                               (g/node-by-id basis target-node))
                                      (g/connect source-node source-label target-node target-label)))))))
                      (:transfer-outgoing-arcs plan)))))

              read-progress-span 1
              load-progress-span 3
              total-progress-span (+ read-progress-span load-progress-span)
              total-progress (progress/make localization/empty-message total-progress-span 0)
              deleted-node-id? (set (:delete plan))

              remap-dependency-classifications
              (fn remap-dependency-classifications [dependency-classifications]
                (if (coll/empty? target-resource-by-old-node-id)
                  dependency-classifications
                  (coll/reduce-kv-> dependency-classifications {}
                    (fn [result proj-path classifications-set]
                      (let [old-node-id (old-node-ids-by-proj-path proj-path)

                            target-proj-path
                            (if-let [target-resource
                                     (target-resource-by-old-node-id old-node-id)]
                              (resource/proj-path target-resource)
                              proj-path)]
                        ;; A move can merge two proj-paths.
                        (update result target-proj-path coll/merge classifications-set))))))

              old-node-id->dependency-classifications
              (fn/memoize
                (fn old-node-id->dependency-classifications [old-node-id]
                  (when (and (not (deleted-node-id? old-node-id))
                             (resource-node/loaded? old-basis old-node-id))
                    (let [resource (g/valid-node-value old-node-id :resource old-evaluation-context)]
                      (du/measuring resource-metrics (resource/proj-path resource) :find-old-reload-dependencies
                        (let [dependency-classifications
                              (g/node-value old-node-id :dependency-classifications old-evaluation-context)]
                          (when-not (g/error? dependency-classifications)
                            (remap-dependency-classifications dependency-classifications))))))))

              node-load-infos
              (let [render-progress!
                    (progress/nest-render-progress render-progress! total-progress read-progress-span)

                    old-node-id->old-node-state
                    (fn old-node-state [node-id]
                      (if (resource-node/loaded? old-basis node-id)
                        :loaded
                        :not-loaded))

                    old-node-id->new-resource
                    (some-fn target-resource-by-old-node-id
                             (partial resource-node/as-resource old-basis))

                    old-node-ids-by-proj-path
                    (coll/merge surviving-node-ids-by-proj-path
                                loaded-predecessors-by-proj-path)]
                (du/measuring process-metrics :read-new-nodes
                  (read-nodes
                    old-basis
                    (into new-node-id+resource-pairs
                          redirected-original-node-id+resource-pairs)
                    :node-ids-to-read node-ids-to-read
                    :old-node-id->dependency-classifications old-node-id->dependency-classifications
                    :old-node-id->old-node-state old-node-id->old-node-state
                    :old-node-id->new-resource old-node-id->new-resource
                    :old-node-ids-by-proj-path old-node-ids-by-proj-path
                    :render-progress! render-progress!
                    :resource-metrics resource-metrics)))

              total-progress (progress/advance total-progress read-progress-span)

              migrated-node-ids
              (let [render-progress! (progress/nest-render-progress render-progress! total-progress load-progress-span)]
                (du/measuring process-metrics :load-new-nodes
                  (load-nodes! project prelude-tx-data node-load-infos postlude-tx-data render-progress! resource-metrics transact-opts)))]

          (du/measuring process-metrics :update-cache-with-dependencies
            ;; Write any cached values created for old non-replaced resource
            ;; node outputs during the process of querying their dependencies.
            (g/update-system-from-evaluation-context! old-evaluation-context))
          (du/measuring process-metrics :update-cache-with-save-data
            (cache-loaded-save-data! node-load-infos project migrated-node-ids))
          (render-progress! progress/done))

        (du/measuring process-metrics :mark-deleted
          (let [basis (g/now)]
            (g/transact transact-opts
              (for [node-id (:mark-deleted plan)]
                (let [resource (resource-node/resource basis node-id)
                      flaw (make-file-not-found-error node-id resource)]
                  [(when (g/connected? basis node-id :save-data project :pending-migration-save-data)
                     (g/disconnect node-id :save-data project :pending-migration-save-data))
                   (g/mark-defective node-id flaw)])))))

        ;; restore overridden properties.
        (du/measuring process-metrics :restore-overridden-properties
          (du/if-metrics
            (g/with-auto-evaluation-context evaluation-context
              (doseq [[resource collected-properties] collected-properties-by-resource]
                (when-some [new-node-id (resource->reload-node-id resource)]
                  (du/measuring resource-metrics (resource/proj-path resource) :restore-overridden-properties
                    (let [restore-properties-tx-data (g/restore-overridden-properties new-node-id collected-properties evaluation-context)]
                      (when (seq restore-properties-tx-data)
                        (g/transact transact-opts restore-properties-tx-data)))))))
            (let [restore-properties-tx-data
                  (g/with-auto-evaluation-context evaluation-context
                    (into []
                          (mapcat (fn [[resource collected-properties]]
                                    (when-some [new-node-id (resource->reload-node-id resource)]
                                      (g/restore-overridden-properties new-node-id collected-properties evaluation-context))))
                          collected-properties-by-resource))]
              (when (seq restore-properties-tx-data)
                (g/transact transact-opts
                  restore-properties-tx-data)))))

        (du/measuring process-metrics :update-selection
          (g/let-ec [{:keys [basis-ref]} evaluation-context
                     dissoc-deleted (fn [x] (apply dissoc x (:mark-deleted plan)))
                     old-all-selections (g/node-value project :all-selections evaluation-context)
                     old-all-sub-selections (g/node-value project :all-sub-selections evaluation-context)
                     tx-data (g/eager-tx-data
                               (concat
                                 (let [all-selections (-> old-all-selections
                                                          (dissoc-deleted)
                                                          (remap-selection old->new (comp vector first)))]
                                   (when (not= old-all-selections all-selections)
                                     (perform-selection @basis-ref project all-selections)))
                                 (let [all-sub-selections (-> old-all-sub-selections
                                                              (dissoc-deleted)
                                                              (remap-selection old->new (constantly [])))]
                                   (when (not= old-all-sub-selections all-sub-selections)
                                     (perform-sub-selection project all-sub-selections)))))]
            (g/transact transact-opts tx-data)))

        (du/when-metrics
          (reset! resource-change-metrics-atom
                  {:old-nodes-by-path old-node-ids-by-proj-path
                   :new-nodes-by-path new-node-ids-by-proj-path
                   :process-metrics @process-metrics
                   :resource-metrics @resource-metrics
                   :transaction-metrics @transaction-metrics}))))))

(defn- describe-package-providers []
  (try
    (into {} (PackageProviders/describe (ClassLoaderScanner. java/class-loader)))
    (catch Exception error
      (g/error-fatal (ex-message error)))
    (catch LinkageError error
      (g/error-fatal (or (ex-message error)
                         (some-> error ex-cause ex-message)
                         (str error))))))

(defn- reload-package-provider-schemas! [project]
  (let [request (Object.)
        publish! (fn publish! [schemas]
                   (when (identical? request (g/user-data project ::package-provider-request))
                     (g/transact {:undoable false}
                       (g/set-property project :live-update-provider-schemas schemas))))]
    (g/user-data! project ::package-provider-request request)
    (if-not (ui/on-ui-thread?)
      (publish! (describe-package-providers))
      (future
        (let [schemas (describe-package-providers)]
          (ui/run-later (publish! schemas)))))))

(defn reload-plugins! [project touched-resources]
  (g/let-ec [{:keys [basis-ref]} evaluation-context
             workspace (workspace project evaluation-context)
             localization (workspace/localization workspace evaluation-context)
             code-preprocessors (workspace/code-preprocessors workspace evaluation-context)
             code-transpilers (code-transpilers @basis-ref)
             provider-schemas (g/node-value project :live-update-provider-schemas evaluation-context)
             resources (g/node-value project :resources evaluation-context)
             plugins-touched (workspace/unpack-editor-plugins! @basis-ref workspace touched-resources)]
    (when plugins-touched
      (g/invalidate-outputs! [(g/endpoint code-transpilers :build-output)]))
    (when (or plugins-touched (nil? provider-schemas))
      (if (coll/any? #(and (= :file (resource/source-type %))
                           (= "archivemanifest" (resource/type-ext %)))
                     (if plugins-touched resources touched-resources))
        (reload-package-provider-schemas! project)
        (when plugins-touched
          (g/user-data! project ::package-provider-request nil)
          (when provider-schemas
            (g/transact {:undoable false}
              (g/set-property project :live-update-provider-schemas nil))))))
    (code.preprocessors/reload-lua-preprocessors! code-preprocessors java/class-loader localization)
    (code.transpilers/reload-lua-transpilers! code-transpilers workspace java/class-loader localization)
    (texture.engine/reload-texture-compressors! java/class-loader localization)
    (workspace/load-clojure-editor-plugins! workspace touched-resources)))

(defn settings
  ([project]
   (g/with-auto-evaluation-context evaluation-context
     (settings project evaluation-context)))
  ([project evaluation-context]
   (g/node-value project :settings evaluation-context)))

(defn project-dependencies
  ([project]
   (g/with-auto-evaluation-context evaluation-context
     (project-dependencies project evaluation-context)))
  ([project evaluation-context]
   (when-let [settings (settings project evaluation-context)]
     (settings ["project" "dependencies"]))))

(defn update-fetch-libraries-notification
  "Create transaction steps for showing or hiding a 'Fetch Libraries' suggestion
  when the project dependency list differs from the currently installed
  dependencies in the workspace."
  [project evaluation-context]
  (when-let [workspace (workspace project evaluation-context)]
    (let [ignored-dep (:default (:element (settings-core/get-meta-setting gpc/meta-settings ["project" "dependencies"])))
          desired-deps (disj (set (project-dependencies project evaluation-context)) ignored-dep)
          installed-deps (set (workspace/dependencies workspace evaluation-context))
          notifications (workspace/notifications workspace evaluation-context)
          notification-id ::dependencies-changed]
      (if (not= desired-deps installed-deps)
        (notifications/show
          notifications
          {:id notification-id
           :type :info
           :message (localization/message "notification.fetch-libraries.changed")
           :actions [{:message (localization/message "notification.fetch-libraries.action.fetch")
                      :on-action #(ui/execute-command
                                    (ui/contexts (ui/main-scene) true)
                                    :project.fetch-libraries
                                    nil)}]})
        (notifications/close notifications notification-id)))))

(defn update-fetch-libraries-notification!
  "Show or hide a 'Fetch Libraries' suggestion when the project dependency list
  differs from the currently installed dependencies in the workspace."
  [project]
  (g/transact
    {:undoable false}
    (g/with-auto-evaluation-context evaluation-context
      (update-fetch-libraries-notification project evaluation-context)))
  nil)

(defn- handle-resource-changes [project changes render-progress!]
  (reload-plugins! project (set/union (set (:added changes)) (set (:changed changes))))
  (g/let-ec [{:keys [basis-ref]} evaluation-context
             old-nodes-by-path (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse)
             old-node->old-disk-sha256 #(resource-node/cached-disk-sha256 @basis-ref %)

             resource-change-plan
             (du/metrics-time "Generate resource change plan"
               (resource-update/resource-change-plan old-nodes-by-path old-node->old-disk-sha256 changes))]

    ;; For debugging resource loading / reloading issues:
    ;; (resource-update/print-plan resource-change-plan)
    (du/metrics-time "Perform resource change plan" (perform-resource-change-plan! resource-change-plan project render-progress!)))
  (lsp/apply-resource-changes! (lsp/get-lsp) changes)
  ;; Suggest fetching libraries if dependencies changed externally.
  (update-fetch-libraries-notification! project))

(defn parse-filter-param
  [_node-id ^String s]
  (cond
    (.equalsIgnoreCase "nearest" s) gl/nearest
    (.equalsIgnoreCase "linear" s) gl/linear
    (.equalsIgnoreCase "nearest_mipmap_nearest" s) gl/nearest-mipmap-nearest
    (.equalsIgnoreCase "nearest_mipmap_linear" s) gl/nearest-mipmap-linear
    (.equalsIgnoreCase "linear_mipmap_nearest" s) gl/linear-mipmap-nearest
    (.equalsIgnoreCase "linear_mipmap_linear" s) gl/linear-mipmap-linear
    :else (g/error-fatal (format "Invalid value for filter param: '%s'" s))))

(g/defnk produce-default-tex-params
  [_node-id settings]
  (let [min (parse-filter-param _node-id (get settings ["graphics" "default_texture_min_filter"]))
        mag (parse-filter-param _node-id (get settings ["graphics" "default_texture_mag_filter"]))
        errors (filter g/error? [min mag])]
    (if (seq errors)
      (g/error-aggregate errors)
      {:min-filter min
       :mag-filter mag})))

(g/defnk produce-default-sampler-filter-modes
  [default-tex-params]
  ;; Values are keyword equivalents to Material$MaterialDesc$FilterModeMin and Material$MaterialDesc$FilterModeMag.
  {:filter-mode-min-default
   (condp = (:min-filter default-tex-params)
     gl/nearest :filter-mode-min-nearest
     gl/linear :filter-mode-min-linear
     gl/nearest-mipmap-nearest :filter-mode-min-nearest-mipmap-nearest
     gl/nearest-mipmap-linear :filter-mode-min-nearest-mipmap-linear
     gl/linear-mipmap-nearest :filter-mode-min-linear-mipmap-nearest
     gl/linear-mipmap-linear :filter-mode-min-linear-mipmap-linear)

   :filter-mode-mag-default ; We convert the various mipmap filtering variants to non-mipmap ones.
   (condp = (:mag-filter default-tex-params)
     gl/nearest :filter-mode-mag-nearest
     gl/linear :filter-mode-mag-linear
     gl/nearest-mipmap-nearest :filter-mode-mag-nearest
     gl/nearest-mipmap-linear :filter-mode-mag-nearest
     gl/linear-mipmap-nearest :filter-mode-mag-linear
     gl/linear-mipmap-linear :filter-mode-mag-linear)})

(g/defnode Project
  (property workspace g/Any)
  (property live-update-provider-schemas g/Any)

  (property all-selections g/Any)
  (property all-sub-selections g/Any)

  (input script-intelligence g/NodeID :cascade-delete)
  (input code-transpilers g/NodeID :cascade-delete)
  (input editor-extensions g/NodeID :cascade-delete)
  (input script-annotations g/NodeID :cascade-delete)
  (input editor-localization-bundle g/NodeID :cascade-delete)
  (input all-selected-node-ids g/Any :array)
  (input all-selected-node-properties g/Any :array)
  (input all-selected-node-outlines g/Any :array :substitute gu/array-subst-remove-errors)
  (input resources g/Any)
  (input save-data g/Any :array :substitute gu/array-subst-remove-errors)
  (input pending-migration-save-data g/Any :array :substitute gu/array-subst-remove-errors)
  (input node-id+resources g/Any :array :cascade-delete)
  (input settings g/Any :substitute nil)
  (input display-profiles g/Any)
  (input texture-profiles g/Any)
  (input use-font-layout g/Bool)
  (input use-rich-text g/Bool)
  (input collision-groups g/Any :array :substitute gu/array-subst-remove-errors)
  (input build-errors g/Any :array :substitute gu/array-subst-remove-errors)
  (input build-settings g/Any)
  (input dependencies g/Any)
  (input breakpoints Breakpoints :array :substitute gu/array-subst-remove-errors)
  (input proj-path+meta-info-pairs g/Any :array :substitute gu/array-subst-remove-errors)
  (input game-properties-node-id+type+resources g/Any :array :substitute gu/array-subst-remove-errors)

  (output game-properties-resources g/Any
          (g/fnk [game-properties-node-id+type+resources]
            (mapv (fn [[_node-id _node-type resource]]
                    resource)
                  game-properties-node-id+type+resources)))

  (output selected-outline-entries g/Any :cached
          (g/fnk [all-selected-node-outlines]
            (coll/into-> all-selected-node-outlines {}
              (mapcat outline/selection-id->outline))))
  (output outline-selection-by-resource-node g/Any :cached
          (g/fnk [all-selected-node-ids selected-outline-entries all-selections]
            (let [node-ids (set all-selected-node-ids)]
              (coll/map-vals
                (fn [selections]
                  (coll/into-> selections []
                    (filter (fn [selection]
                              (if (outline/entry-selection? selection)
                                (contains? selected-outline-entries selection)
                                (contains? node-ids selection))))))
                all-selections))))
  (output selected-node-ids-by-resource-node g/Any :cached
          (g/fnk [outline-selection-by-resource-node]
            (coll/map-vals (fn [outline-selection]
                             (coll/into-> outline-selection []
                               (map outline/selection-node-id)
                               (distinct)))
                           outline-selection-by-resource-node)))
  (output selected-node-properties-by-resource-node g/Any :cached
          (g/fnk [all-selected-node-properties selected-outline-entries outline-selection-by-resource-node]
            (let [props (coll/pair-map-by :node-id identity all-selected-node-properties)]
              (coll/map-vals
                (fn [selections]
                  (coll/into-> selections []
                    (keep (fn [selection]
                            (let [node-id (outline/selection-node-id selection)
                                  entry (selected-outline-entries selection)]
                              (when-let [property-set (:properties entry (props node-id))]
                                (assoc property-set
                                  :node-id node-id
                                  :selection-id selection)))))))
                outline-selection-by-resource-node))))
  (output sub-selections-by-resource-node g/Any :cached
          (g/fnk [all-selected-node-ids all-sub-selections]
            (let [selected-node-id-set (set all-selected-node-ids)]
              (coll/map-vals
                #(filterv (comp selected-node-id-set first) %)
                all-sub-selections))))
  (output nodes-by-resource-path g/Any :cached (g/fnk [node-id+resources] (make-resource-nodes-by-proj-path-map node-id+resources)))
  (output save-data g/Any :cached
          (g/fnk [save-data pending-migration-save-data]
            (coll/into-> pending-migration-save-data (filterv :save-value save-data)
              (filter :dirty))))
  (output dirty-save-data g/Any :cached (g/fnk [save-data]
                                          (filterv (fn [save-data]
                                                     (and (:dirty save-data)
                                                          (let [resource (:resource save-data)]
                                                            (and (resource/editable? resource)
                                                                 (not (resource/read-only? resource))))))
                                                   save-data)))
  (output settings g/Any (g/fnk [settings] (or settings gpc/default-settings)))
  (output use-font-layout g/Bool (g/fnk [use-font-layout] (true? use-font-layout)))
  (output use-rich-text g/Bool (g/fnk [use-rich-text] (not (false? use-rich-text))))
  (output display-width g/Num (g/fnk [settings]
                                (double (or (get settings ["display" "width"]) 0))))
  (output display-height g/Num (g/fnk [settings]
                                 (double (or (get settings ["display" "height"]) 0))))
  (output render-clear-color g/Any (g/fnk [settings]
                                     (vector-of :double
                                       (get settings ["render" "clear_color_red"] 0.0)
                                       (get settings ["render" "clear_color_green"] 0.0)
                                       (get settings ["render" "clear_color_blue"] 0.0)
                                       (get settings ["render" "clear_color_alpha"] 1.0))))
  (output exclude-gles-sm100 g/Any (g/fnk [settings] (get settings ["shader" "exclude_gles_sm100"])))
  (output glsl-es-default-precision-float g/Any (g/fnk [settings] (get settings ["shader" "glsl_es_default_precision_float"])))
  (output glsl-es-default-precision-int g/Any (g/fnk [settings] (get settings ["shader" "glsl_es_default_precision_int"])))
  (output display-profiles g/Any :cached (gu/passthrough display-profiles))
  (output texture-profiles g/Any :cached (gu/passthrough texture-profiles))
  (output dependencies g/Any (gu/passthrough dependencies))
  (output nil-resource resource/Resource (g/constantly nil))
  (output default-tex-params g/Any :cached produce-default-tex-params)
  (output default-sampler-filter-modes g/Any :cached produce-default-sampler-filter-modes)
  (output collision-groups g/Any :cached (g/fnk [collision-groups] (into #{} coll/flatten-xf collision-groups)))
  (output build-errors g/Any :cached
          (g/fnk [_node-id build-errors collision-groups]
            (g/package-errors
              _node-id
              build-errors
              (collision-groups/validate collision-groups))))
  (output build-settings g/Any (gu/passthrough build-settings))
  (output breakpoints Breakpoints :cached (g/fnk [breakpoints] (into [] cat breakpoints)))
  (output meta-infos g/Any :cached
          (g/fnk [proj-path+meta-info-pairs]
            {:ext-meta-info
             (when-not (coll/empty? proj-path+meta-info-pairs)
               (transduce
                 (keep (fn [e]
                         (when (= "ext" (FilenameUtils/getBaseName (key e)))
                           (val e))))
                 settings-core/merge-meta-infos
                 proj-path+meta-info-pairs))

             :game-project-proj-path->additional-meta-info
             (coll/pair-map-by
               #(str (FilenameUtils/removeExtension (key %)) ".project")
               val
               proj-path+meta-info-pairs)})))

(defn find-resources [project query]
  (let [resource-path-to-node (g/node-value project :nodes-by-resource-path)
        resources        (resource/filter-resources (g/node-value project :resources) query)]
    (map (fn [r] [r (get resource-path-to-node (resource/proj-path r))]) resources)))

(defn project-title [project]
  (some-> project
          (settings)
          (get ["project" "title"])))

(defn- disconnect-from-inputs [basis src tgt connections]
  (let [outputs (set (g/output-labels (g/node-type* basis src)))
        inputs (set (g/input-labels (g/node-type* basis tgt)))]
    (for [[src-label tgt-label] connections
          :when (and (outputs src-label) (inputs tgt-label))]
      (g/disconnect src src-label tgt tgt-label))))

(defn resolve-path-or-resource [project path-or-resource evaluation-context]
  (if (string? path-or-resource)
    (workspace/resolve-workspace-resource @(:basis-ref evaluation-context) (workspace project evaluation-context) path-or-resource)
    path-or-resource))

(defn disconnect-resource-node [evaluation-context project path-or-resource consumer-node connections]
  (let [{:keys [basis-ref]} evaluation-context
        resource (resolve-path-or-resource project path-or-resource evaluation-context)
        node (get-resource-node project resource evaluation-context)]
    (disconnect-from-inputs @basis-ref node consumer-node connections)))

(defn- ensure-resource-node-created [tx-data-context project transpiler-tx-data-fn! resource resource-type]
  {:pre [(resource/resource? resource)]}
  (let [created-resource-nodes (:created-resource-nodes tx-data-context)
        pending-resource-node-id (get created-resource-nodes resource ::not-found)]
    (if (not= ::not-found pending-resource-node-id)
      [tx-data-context pending-resource-node-id nil]
      (let [created-resource-node-id (first (g/take-node-ids 1))

            ;; A missing file has nothing to load. Create a regular node so
            ;; redo restores it in that form before replaying its overrides.
            creation-tx-data
            (make-resource-node-tx-data-impl project transpiler-tx-data-fn! created-resource-node-id resource resource-type nil)

            created-resource-nodes' (assoc (or created-resource-nodes {}) resource created-resource-node-id)
            tx-data-context' (assoc tx-data-context :created-resource-nodes created-resource-nodes')]
        [tx-data-context' created-resource-node-id creation-tx-data]))))

(defn connect-resource-node
  "Creates transaction steps for creating `connections` between the
  corresponding node for `path-or-resource` and `consumer-node`. If
  there is no corresponding node for `path-or-resource`, transactions
  for creating and loading the node will be included. Returns a map with
  following keys:
    :tx-data          transactions steps
    :node-id          node id corresponding to `path-or-resource`
    :created-in-tx    boolean indicating if this node will be created after
                      applying this transaction and does not exist yet in the
                      system, such nodes can't be used for `g/node-value` calls"
  [evaluation-context project path-or-resource consumer-node connections]
  (when-let [resource (resolve-path-or-resource project path-or-resource evaluation-context)]
    (let [{:keys [basis-ref tx-data-context-atom]} evaluation-context
          resource-type (resource/resource-type resource @basis-ref)
          node-type (resource-type->node-type resource-type)
          existing-resource-node-id (get-resource-node project resource evaluation-context)

          [node-id creation-tx-data]
          (if existing-resource-node-id
            [existing-resource-node-id nil]
            (let [transpiler-tx-data-fn! (get-transpiler-tx-data-fn! evaluation-context)]
              (thread-util/swap-rest! tx-data-context-atom ensure-resource-node-created project transpiler-tx-data-fn! resource resource-type)))

          load-tx-data
          ;; Resource-sync creates nodes for existing project files, including
          ;; defunloaded ones. If we just created the node here, the referenced
          ;; file is missing. Mark the new node as loaded and defective so the
          ;; consumer sees the file-not-found error through its connections.
          ;;
          ;; An existing ShellNode already has a node-id we can connect to.
          ;; A :load-fn that needs the referenced node's data during loading
          ;; must declare that resource as a prerequisite.
          (when creation-tx-data
            (let [node-load-info (make-file-not-found-node-load-info node-id resource resource-type)
                  load-opts (evaluation-context-load-opts! project evaluation-context :tx-cache/reuse)]
              (node-load-info-tx-data node-load-info load-opts)))]

      {:node-id node-id
       :created-in-tx (nil? existing-resource-node-id)
       :tx-data (g/eager-tx-data
                  (concat
                    creation-tx-data
                    load-tx-data
                    (gu/connect-existing-outputs node-type node-id consumer-node connections)))})))

(defn prepare-resource-node-for-override
  "Returns the resource node and creation steps from connect-resource-node.

  An override needs the original's substructure, so materialize an existing
  node in the setter's evaluation context before returning."
  [evaluation-context project path-or-resource consumer-node]
  (when-let [{:keys [node-id created-in-tx] :as result}
             (connect-resource-node evaluation-context project path-or-resource consumer-node [])]
    (when-not created-in-tx
      (g/materialize-node! node-id evaluation-context))
    result))

(defonce/type ProjectResourceListener [project-id]
  resource/ResourceListener
  (handle-changes [this changes render-progress!]
    (handle-resource-changes project-id changes render-progress!)))

(defn update-language-servers! [project prefs server-definitions]
  {:pre [(ui/on-ui-thread?)]}
  (let [{:keys [extension-language-servers lua-language-servers project-language-server]}
        (g/user-data-swap! project ::language-servers coll/merge server-definitions)]
    (lsp/set-servers!
      (lsp/get-lsp)
      (cond-> (set extension-language-servers)
        project-language-server (conj project-language-server)
        (prefs/get prefs [:code :enable-lua-language-server]) (into lua-language-servers)))))

(defn make-project [workspace-id extensions]
  (let [code-preprocessors (workspace/code-preprocessors workspace-id)

        project-id
        (first
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [project [Project :workspace workspace-id]
                             code-transpilers code.transpilers/CodeTranspilersNode
                             script-intelligence si/ScriptIntelligenceNode
                             script-annotations script-annotations/ScriptAnnotations
                             editor-localization-bundle editor-localization-bundle/EditorLocalizationBundle]
                (g/connect workspace-id :root script-annotations :root)
                (g/connect script-annotations :_node-id project :script-annotations)
                (g/connect editor-localization-bundle :_node-id project :editor-localization-bundle)
                (g/connect extensions :_node-id project :editor-extensions)
                (g/connect script-intelligence :_node-id project :script-intelligence)
                (g/connect code-transpilers :_node-id project :code-transpilers)
                (g/connect code-preprocessors :lua-preprocessors code-transpilers :lua-preprocessors)
                (g/connect workspace-id :build-settings project :build-settings)
                (g/connect workspace-id :dependencies project :dependencies)
                (g/connect workspace-id :resource-list project :resources)
                (g/set-graph-value :project-id project)
                (g/set-graph-value :lsp (lsp/make project get-resource-node))
                (g/set-graph-value :code-transpilers code-transpilers)))))]

    (reload-plugins! project-id (g/node-value project-id :resources))
    (workspace/add-resource-listener! workspace-id 1 (ProjectResourceListener. project-id))
    project-id))

(defn read-dependencies [game-project-resource]
  (with-open [game-project-reader (io/reader game-project-resource)]
    (-> (settings-core/parse-settings game-project-reader)
        (settings-core/get-setting ["project" "dependencies"])
        (library/parse-uris))))

(defn- project-resource-node? [basis node-id]
  (if-some [resource (resource-node/as-resource-original basis node-id)]
    (some? (resource/proj-path resource))
    false))

(defn- project-file-resource-node? [basis node-id]
  (if-some [resource (resource-node/as-resource-original basis node-id)]
    (some? (resource/abs-path resource))
    false))

(defn- drawable-scene-view? [basis node-id]
  (and (g/node-kw-instance? basis :editor.scene/SceneView node-id)
       (some? (g/raw-property-value basis node-id :drawable))))

(defn- retain-node-outline? [basis node-id]
  ;; For complex scenes, the :scene and :node-outline evaluations can saturate
  ;; the LRU cache, which ends up causing thrashing. This output can actually be
  ;; rather expensive to produce for nodes that highlight when their properties
  ;; are overridden. In an attempt to mitigate the situation, we retain cached
  ;; :node-outline outputs for resources that may override properties on
  ;; referenced resources.
  ;; TODO: Revisit our LRU caching strategy.
  (case (g/node-type-kw basis node-id)
    (:editor.collection/CollectionNode :editor.game-object/GameObjectNode :editor.gui/GuiSceneNode) true
    false))

(defn cache-retain?
  ([endpoint]
   (case (g/endpoint-label endpoint)
     (:repaint-info :scene-view-ids :tick-info)
     true

     (:build-targets :dependency-classifications)
     (project-resource-node? (g/now) (g/endpoint-node-id endpoint))

     :node-outline
     (retain-node-outline? (g/now) (g/endpoint-node-id endpoint))

     (:save-data :save-value)
     (project-file-resource-node? (g/now) (g/endpoint-node-id endpoint))

     :world-space-scene
     (drawable-scene-view? (g/now) (g/endpoint-node-id endpoint))

     ;; else
     false))
  ([basis endpoint]
   (case (g/endpoint-label endpoint)
     (:repaint-info :scene-view-ids :tick-info)
     true

     (:build-targets :dependency-classifications)
     (project-resource-node? basis (g/endpoint-node-id endpoint))

     :node-outline
     (retain-node-outline? basis (g/endpoint-node-id endpoint))

     (:save-data :save-value)
     (project-file-resource-node? basis (g/endpoint-node-id endpoint))

     :world-space-scene
     (drawable-scene-view? basis (g/endpoint-node-id endpoint))

     ;; else
     false)))

(defn- cached-build-target-output? [node-id label evaluation-context]
  (case label
    (:build-targets) (project-resource-node? @(:basis-ref evaluation-context) node-id)
    :build-output (= node-id (code-transpilers @(:basis-ref evaluation-context)))
    false))

(defn- cached-save-data-output? [node-id label evaluation-context]
  (case label
    (:save-data :save-value) (project-file-resource-node? @(:basis-ref evaluation-context) node-id)
    false))

(defn- cacheable-save-data-endpoints
  ([project]
   (cacheable-save-data-endpoints (g/now) project))
  ([basis project]
   (into []
         (mapcat
           (fn [arc]
             (let [node-id (gt/source-id arc)]
               (when-not (g/defective? basis node-id)
                 (let [node-type (g/node-type* basis node-id)
                       output-cached? (g/cached-outputs node-type)]
                   (eduction
                     (filter output-cached?)
                     (map #(g/endpoint node-id %))
                     [:save-data :save-value]))))))
         (e/concat (g/inputs basis project :save-data)
                   (g/inputs basis project :pending-migration-save-data)))))

(defn clear-cached-save-data! [project]
  (g/invalidate-outputs!
    (cacheable-save-data-endpoints project)))

(defn- update-system-cache-from-pruned-evaluation-context! [cache-entry-pred evaluation-context]
  ;; To avoid cache churn, we only transfer the most important entries to the system cache.
  (g/with-evaluation-context [evaluation-context evaluation-context]
    (let [pruned-evaluation-context (g/pruned-evaluation-context evaluation-context cache-entry-pred)]
      (g/update-system-from-evaluation-context! pruned-evaluation-context))))

(defn update-system-cache-build-targets! [evaluation-context]
  (update-system-cache-from-pruned-evaluation-context! cached-build-target-output? evaluation-context))

(defn update-system-cache-save-data! [evaluation-context]
  (update-system-cache-from-pruned-evaluation-context! cached-save-data-output? evaluation-context))

(defn open-project! [extensions workspace-id game-project-resource render-progress!]
  (let [dependencies (read-dependencies game-project-resource)
        progress (atom (progress/make (localization/message "progress.updating-dependencies") 13 0))]
    (render-progress! @progress)

    (->> (library/fetch!
           (workspace/project-directory workspace-id)
           dependencies
           (progress/nest-render-progress render-progress! @progress 4))
         (workspace/set-project-dependencies! workspace-id))

    (render-progress! (swap! progress progress/advance 4 (localization/message "progress.syncing-resources")))
    (du/log-time "Initial resource sync"
      (workspace/resource-sync! workspace-id [] (progress/nest-render-progress render-progress! @progress)))
    (render-progress! (swap! progress progress/advance 1 (localization/message "progress.loading-project")))
    (let [project (make-project workspace-id extensions)
          populated-project (load-project! project (progress/nest-render-progress render-progress! @progress 8))]
      ;; Prime the script API completion cache
      (g/node-value (script-intelligence project) :lua-completions)
      (du/log-statistics! "Project loaded")
      populated-project)))

(defn resource-setter [evaluation-context self old-value new-value & connections]
  (let [project (get-project @(:basis-ref evaluation-context))]
    (concat
      (when old-value (disconnect-resource-node evaluation-context project old-value self connections))
      (when new-value (:tx-data (connect-resource-node evaluation-context project new-value self connections))))))

(defn node-refers-to-resource?
  [project node-id resource acc-fn]
  (let [path (resource/proj-path (g/node-value node-id :resource))]
    (loop [resources [resource]
           checked-paths #{}]
      (when-let [resource (first resources)]
        (let [current-path (resource/proj-path resource)]
          (or (= path current-path)
              (let [resources (rest resources)]
                (recur (if (contains? checked-paths current-path)
                         resources
                         (let [target-node (get-resource-node project resource)]
                           (cond-> resources
                             target-node
                             (concat (acc-fn target-node)))))
                       (conj checked-paths current-path)))))))))
