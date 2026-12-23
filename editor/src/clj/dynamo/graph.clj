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

(ns dynamo.graph
  "Main api for graph and node"
  (:refer-clojure :exclude [constantly deftype])
  (:require [clojure.tools.macro :as ctm]
            [cognitect.transit :as transit]
            [internal.cache :as c]
            [internal.graph :as ig]
            [internal.graph.types :as gt]
            [internal.invalidate-counters :as ic]
            [internal.low-memory :as low-memory]
            [internal.node :as in]
            [internal.system :as is]
            [internal.transaction :as it]
            [internal.util :as util]
            [potemkin.namespaces :as namespaces]
            [schema.core :as s]
            [service.log :as log]
            [util.coll :as coll :refer [pair]]
            [util.fn :as fn])
  (:import [com.defold.util InvalidationCounters]
           [internal.graph.error_values ErrorValue]
           [internal.graph.types Arc]
           [java.io ByteArrayInputStream ByteArrayOutputStream]
           [java.util LinkedHashSet]))

(set! *warn-on-reflection* true)

;; Deprecated compatibility function. Remove after 2027-09-08.
(namespaces/import-vars [internal.graph.types node-id->graph-id])

(namespaces/import-vars [internal.graph.types Node node-id node-id? produce-value endpoint endpoint-node-id endpoint-label])

(namespaces/import-vars [internal.graph.error-values ->error error-aggregate error-fatal error-fatal? error-info error-info? error-message error-package? error-warning error-warning? error-value? error? flatten-errors map->error package-errors precluding-errors unpack-errors worse-than package-if-error])

(namespaces/import-vars [internal.node value-type-schema value-type? node-type? shell-node? value-type-dispatch-value inherits? has-input? has-output? has-property? type-compatible? merge-display-order NodeType supertypes declared-properties declared-property-labels declared-inputs declared-outputs cached-outputs input-dependencies input-cardinality cascade-deletes substitute-for input-type output-type input-labels output-labels abstract-output-labels property-display-order property-statics own-property-values])

(namespaces/import-vars [internal.graph connected? node-ids pre-traverse])

(namespaces/import-vars [internal.invalidate-counters endpoint-invalidated-since? full-invalidation-since?])

(namespaces/import-vars [internal.system evaluation-context-invalidate-counters])

;; ---------------------------------------------------------------------------
;; State handling
;; ---------------------------------------------------------------------------

;; Only marked dynamic so tests can rebind. Should never be rebound "for real".
(defonce ^:dynamic *the-system* (atom nil))

(def ^:dynamic *tps-debug* nil)

;; If a new Basis or evaluation-context is created from inside an auto
;; evaluation-context scope, it typically suggests you're bypassing the active
;; evaluation-context. This could lead to values produced in the
;; evaluation-context not being committed to the system cache, or multiple
;; identical values being produced and then ending up referenced from different
;; cache entries.
;;
;; When the strict-evaluation-context-scopes setting is :log or :log-once, we
;; will log whenever g/now or g/make-evaluation-context is called from within an
;; auto evaluation-context scope. You can also set it to :throw to throw an
;; exception instead.
;;
;; We're still in the process of fixing all the various places where this rule
;; is violated. When complete, we should enable strict evaluation-context scope
;; checks by default.
;;
;; Until that day, you can turn on these checks using the :strict-ec-scopes lein
;; profile when running tasks: `lein with-profile +strict-ec-scopes <task>`.
(def ^:private strict-evaluation-context-scopes
  (let [strict-evaluation-context-scopes-setting (and *assert* (some-> (System/getProperty "defold.graph.strict-evaluation-context-scopes") keyword))]
    (assert (contains? #{nil :log :log-once :throw} strict-evaluation-context-scopes-setting))
    strict-evaluation-context-scopes-setting))

(defn- make-evaluation-context-impl [options]
  ;; Register atomically with cleanup of the last open evaluation-context.
  ;; Construct it first so invalid options cannot leave a registration behind.
  (loop []
    (let [system @*the-system*
          evaluation-context (if options
                               (is/custom-evaluation-context system options)
                               (is/default-evaluation-context system))]
      (if (compare-and-set! *the-system* system (update system :evaluation-context-count inc))
        evaluation-context
        (recur)))))

(defn evaluation-context-count
  "Returns the number of open evaluations, including scopes opened by
  with-evaluation-contexts-open."
  ^long []
  (:evaluation-context-count @*the-system*))

(defmacro with-evaluation-contexts-open
  "Keeps shared materializations available throughout body without creating an
  evaluation-context. Adds one to the open evaluation-context count and releases
  it on exit, including when body throws. Use for transaction-local evaluations
  that share the materialization registry without being counted individually."
  [& body]
  `(let [shared-materialization-registry-atom#
         (-> *the-system*
             (swap! update :evaluation-context-count inc)
             (:shared-materialization-registry-atom))]
     (try
       ~@body
       (finally
         (swap! *the-system*
                is/decrement-evaluation-context-count
                shared-materialization-registry-atom#)))))

(defn ^{:dynamic strict-evaluation-context-scopes} make-evaluation-context
  "Returns a new evaluation-context from the current state of *the-system*. Will
  assert if called inside an auto evaluation-context scope when strict
  evaluation-context scope checks are enabled.

  An evaluation-context must only be used by one thread at a time. It may be
  handed off to another thread, but the previous owner must stop using it until
  ownership is returned. This also applies to derived evaluation-contexts
  sharing its mutable state. Tests that rebind *the-system* must preserve that
  binding until the evaluation-context is committed or closed.

  Destructure :basis-ref to retain a reference to the evaluation-context's
  current basis. Dereference it when passing a basis to graph functions, so
  materializations performed since the reference was obtained are included. Each
  dereferenced basis is an immutable snapshot. Committing with
  update-system-from-evaluation-context! resets the reference to nil and closes
  the evaluation-context. Discard the evaluation-context after committing it.
  Use close-evaluation-context! to discard an evaluation without committing it.
  Every evaluation-context must be committed or closed, including after an
  exception. Shared materializations are retained while evaluations remain open.
  A later evaluation-context created from an older basis can materialize its
  shells again.
  Use dry-run-evaluation-context to enable dependency tracing."
  ([] (make-evaluation-context-impl nil))
  ([options] (make-evaluation-context-impl options)))

(defn close-evaluation-context!
  "Discards an evaluation-context without committing its changes or cache.
  Closes derived evaluation-contexts sharing its state too. Safe to call again
  after commit or close. Uses the current binding of *the-system*. The caller
  must have exclusive ownership."
  [{:keys [basis-ref] :as evaluation-context}]
  (when (first (reset-vals! basis-ref nil))
    (swap! *the-system* is/release-results-from-evaluation-context evaluation-context))
  nil)

(defmacro with-evaluation-context
  "Evaluates body with the supplied evaluation-context and closes it on exit.

  The body may explicitly commit or discard the evaluation-context."
  [[evaluation-context init-expr] & body]
  `(let [~evaluation-context ~init-expr]
     (try
       ~@body
       (finally
         (close-evaluation-context! ~evaluation-context)))))

(defn dry-run-evaluation-context
  "Returns an evaluation-context for dependency tracing.

  Isolates graph caches and transaction data. Existing values remain available
  while tracing placeholders and transaction-data writes stay isolated from the
  live evaluation-context.
  The optional tracer replaces any existing tracer. Omitting it or passing nil
  selects no tracer. Converting an already isolated tracing evaluation-context
  reuses its state and only updates the tracer.

  Use this before entering tracing code, including helpers that surround
  node-value calls, instead of associating :dry-run directly. Graph state is
  shared, so materializations remain visible to the original evaluation-context.
  Restore live evaluation with live-run-evaluation-context instead of clearing
  :dry-run."
  ([evaluation-context]
   (in/dry-run-evaluation-context evaluation-context nil))
  ([evaluation-context tracer]
   (in/dry-run-evaluation-context evaluation-context tracer)))

(defn live-run-evaluation-context
  "Restores live evaluation after dependency tracing.

  Restores the original graph caches and transaction-data atom. Retains real
  materializations and discards tracing-only writes. Removes the tracer from
  a tracing evaluation-context and preserves other evaluation options. The
  returned evaluation-context shares graph state with its caller. An already
  live evaluation-context is returned unchanged."
  [evaluation-context]
  (in/live-run-evaluation-context evaluation-context))

(defn ^{:dynamic strict-evaluation-context-scopes} now
  "Returns the basis at the current point in time. Will assert if called inside
  an auto evaluation-context scope when strict evaluation-context scope checks
  are enabled."
  []
  (is/basis @*the-system*))

(defn unsafe-basis
  "Returns the basis at the current point in time. Bypasses strict
  evaluation-context scope checks. Use with caution!"
  []
  (is/basis @*the-system*))

(defn- comparable-exception-data [^Throwable exception]
  (let [cause (.getCause exception)]
    (cond-> {:class (.getName (.getClass exception))
             :stacktrace (mapv (fn [^StackTraceElement ste]
                                 (pair (.getFileName ste)
                                       (.getLineNumber ste)))
                               (.getStackTrace exception))}
      cause (assoc :cause (comparable-exception-data cause)))))

(defmacro make-evaluation-context-scope-violation-exception [fn-sym]
  `(Error. (str '~fn-sym " called from inside auto evaluation-context scope.\nStack trace shows scope creation at the top, followed by the violation.")))

(defonce ^:private logged-evaluation-context-scope-violations-atom
  (when (= :log-once strict-evaluation-context-scopes)
    (atom #{})))

(defn forget-logged-evaluation-context-scope-violations! []
  (when logged-evaluation-context-scope-violations-atom
    (reset! logged-evaluation-context-scope-violations-atom #{})
    nil))

(defn log-evaluation-context-scope-violation-exception! [exception]
  (when (or (nil? logged-evaluation-context-scope-violations-atom)
            (let [[old new] (swap-vals! logged-evaluation-context-scope-violations-atom conj (comparable-exception-data exception))]
              (not= (count old)
                    (count new))))
    (log/warn :message "evaluation-context scope violation" :exception exception)))

(defmacro strict-evaluation-context-scope-reporting-variant [fn-sym]
  (let [rebound-fn-sym (symbol (str "rebound-" (name fn-sym)))]
    (case strict-evaluation-context-scopes
      (:log :log-once)
      `(let [~'original-fn ~fn-sym]
         (fn ~rebound-fn-sym [& ~'args]
           (log-evaluation-context-scope-violation-exception!
             (make-evaluation-context-scope-violation-exception ~fn-sym))
           (apply ~'original-fn ~'args)))

      (:throw)
      `(fn ~rebound-fn-sym [& ~'_]
         (throw
           (make-evaluation-context-scope-violation-exception ~fn-sym))))))

(defmacro do-strict-evaluation-context-scope-body [& body]
  (if strict-evaluation-context-scopes
    `(binding [now (strict-evaluation-context-scope-reporting-variant now)
               make-evaluation-context (strict-evaluation-context-scope-reporting-variant make-evaluation-context)]
       ~@body)
    `(do ~@body)))

(defn clone-system
  ([] (clone-system @*the-system*))
  ([sys] (is/clone-system sys)))

(defn node-by-id
  "Returns a node given its id. If the basis is provided, it returns the value of the node using that basis.
   Otherwise, it uses the current basis."
  ([node-id]
   (ig/node-by-id-at (is/basis @*the-system*) node-id))
  ([basis node-id]
   (ig/node-by-id-at basis node-id)))

(defn node-exists?
  ([node-id]
   (node-exists? (now) node-id))
  ([basis node-id]
   (some? (ig/node-by-id-at basis node-id))))

(defn node-type*
  "Return the node-type given a node-id.  Uses the current basis if not provided."
  ([node-id]
   (node-type* (now) node-id))
  ([basis node-id]
   (when-let [n (ig/node-by-id-at basis node-id)]
     (gt/node-type n))))

(defn node-type
  "Return the node-type given a node."
  [node]
  (when node
    (gt/node-type node)))

(defn node-type-kw
  "Return the fully-qualified keyword that corresponds to the node type of the
  specified node id, or nil if the node does not exist."
  ([node-id]
   (:k (node-type* (now) node-id)))
  ([basis node-id]
   (:k (node-type* basis node-id))))

(defn node-override? [node]
  (some? (gt/original node)))

(defn invalidate-counters
  "The current state of the invalidate counters in the system."
  ^InvalidationCounters []
  (is/invalidate-counters @*the-system*))

(defn flag-nodes-as-migrated!
  "Records migrated nodes in the evaluation-context's transaction data."
  [evaluation-context migrated-node-ids]
  (swap! (:tx-data-context-atom evaluation-context) update :migrated-node-ids coll/into-set migrated-node-ids)
  nil)

(defn endpoint-invalidated-pred
  "Return a predicate function that takes an Endpoint and returns a boolean
  signalling if it has been invalidated since the supplied
  snapshot-invalidate-counters based on the system-invalidate-counters. If
  snapshot-invalidate-counters is nil, returns fn/constantly-false. If
  system-invalidate-counters is not supplied, use the invalidate-counters
  from the current system."
  ([snapshot-invalidate-counters]
   (endpoint-invalidated-pred snapshot-invalidate-counters (invalidate-counters)))
  ([snapshot-invalidate-counters system-invalidate-counters]
   {:pre [(or (nil? snapshot-invalidate-counters) (ic/counters? snapshot-invalidate-counters))
          (ic/counters? system-invalidate-counters)]}
   (cond
     (or (nil? snapshot-invalidate-counters)
         (identical? snapshot-invalidate-counters system-invalidate-counters))
     fn/constantly-false

     (ic/full-invalidation-since? snapshot-invalidate-counters system-invalidate-counters)
     fn/constantly-true

     :else
     (fn endpoint-invalidated? [endpoint]
       (endpoint-invalidated-since? endpoint snapshot-invalidate-counters system-invalidate-counters)))))

(defn cache "The system cache of node values"
  []
  (is/system-cache @*the-system*))

(defn clear-system-cache!
  "Clears a cache (default *the-system* cache), useful when debugging"
  ([] (clear-system-cache! *the-system*))
  ([sys-atom]
   (let [cleared-cache (c/cache-clear (:cache @sys-atom))]
     (swap! sys-atom assoc :cache cleared-cache)
     nil))
  ([sys-atom node-id]
   (let [outputs (cached-outputs (node-type* node-id))
         entries (mapv (partial endpoint node-id) outputs)]
     (swap! sys-atom update :cache c/cache-invalidate entries)
     nil)))

(defn cache-info
  "Return a map detailing cache utilization."
  ([] (c/cache-info (cache)))
  ([cache] (c/cache-info cache)))

(when *tps-debug*
  (def tps-counter (agent (long-array 3 0)))

  (defn tick [^longs tps-counts now]
    (let [last-report-time (aget tps-counts 1)
          transaction-count (inc (aget tps-counts 0))]
      (aset-long tps-counts 0 transaction-count)
      (when (> now (+ last-report-time 1000000000))
        (let [elapsed-time (/ (- now last-report-time) 1000000000.00)]
          (println "TPS" (/ transaction-count elapsed-time)))
        (aset-long tps-counts 1 now)
        (aset-long tps-counts 0 0)))
    tps-counts))

(defn eager-tx-data
  "Return a vector of flattened transaction steps from a sequence of possibly
  nested sequences of transaction steps."
  [txs]
  (letfn [(eager-tx-data-into [result txs]
            (reduce
              (fn [result tx]
                (cond
                  (nil? tx)
                  result

                  (it/non-undoable? tx)
                  (conj result (it/non-undoable (eager-tx-data (it/non-undoable-tx-data tx))))

                  (sequential? tx)
                  (eager-tx-data-into result tx)

                  :else
                  (conj result tx)))
              result
              txs))]
    (if (it/non-undoable? txs)
      (it/non-undoable (eager-tx-data (it/non-undoable-tx-data txs)))
      (eager-tx-data-into [] txs))))

(defn make-transaction-context [opts]
  (let [system (deref *the-system*)
        basis (is/basis system)
        node-id-generator (is/node-id-generator system)
        override-id-generator (is/override-id-generator system)
        tx-data-context (or (:tx-data-context opts) {})
        metrics-collector (:metrics opts)
        full-invalidation (:full-invalidation opts false)]
    (assoc (it/new-transaction-context basis node-id-generator override-id-generator tx-data-context metrics-collector full-invalidation
                                       (:shared-materialization-registry-atom system)
                                       (:materialization-results system))
      :initial-invalidate-counters (:invalidate-counters system))))

(defn commit-tx-result!
  [tx-result transact-opts pre-tx-basis]
  (when (and (not (:dry-run transact-opts))
             (= :ok (:status tx-result)))
    (let [undo-key (or (:undo-key transact-opts) :undo/global)
          {:keys [basis label nodes-added nodes-deleted outputs-modified sequence-label undoable-changes]} tx-result

          [old-system new-system]
          (swap-vals!
            *the-system*
            (fn [system]
              (-> system
                  (is/merge-basis pre-tx-basis basis outputs-modified nodes-added nodes-deleted undo-key label sequence-label undoable-changes (:full-invalidation transact-opts))
                  (is/merge-materialization-results (:materialization-results tx-result)))))]

      (it/log-committed-materialization-results! (:materialization-results tx-result) old-system new-system))))

(defn transact
  "Runs a transaction against the graph system.

  Regarding undo:
  It is the users responsibility to ensure undoable changes that touch the same
  subjects are put on the same undo stack. For example, if node creation is
  undoable, actions that establish connections to the created nodes should go on
  the same undo stack. Otherwise, the connections could linger after undoing the
  creation of the nodes. The connections are owned by the target node, so making
  connections *from* a node can be non-undoable or use a different undo stack
  from the node creation. However, the source node must exist whenever the
  connection stack is replayed. Property changes must share the stack used for
  node creation if the creation can be undone, since redoing the creation
  restores the property state captured when the node was created.

  Args:
    opts    optional map with transaction settings:
              :dry-run
                Returns the tx report without committing to *the-system*.

              :metrics
                The metrics collector; results are returned in :metrics.

              :full-invalidation
                Defaults to false. When true, disables precise change
                tracking and uses full invalidation instead of incremental
                updates. The system cache is cleared automatically after
                commit, but older evaluation contexts may still be stale and
                must not be written back into the cache.

              :undoable
                Defaults to true. When false, commits graph changes without
                appending the realized TransactionChanges to the undo stack.

              :undo-key
                Defaults to :undo/global. The undo stack where realized
                TransactionChanges are appended.

              :tx-data-context
                Initial transaction data context map. The final value is
                returned as :tx-data-context.
    txs     sequence of transaction steps

  Example:

      (g/transact
        [(g/connect n1 output-name n :xs)
         (g/connect n2 output-name n :xs)])

  Returns a transaction result, a map with the following keys:
    :status                :empty if no transaction steps completed, otherwise
                           :ok
    :basis                 transaction basis after applying the transaction
    :nodes-added           added node ids
    :nodes-deleted         deleted nodes by node id
    :outputs-modified      modified endpoints when full invalidation is
                           disabled
    :undoable-changes      realized TransactionChanges that can be replayed for
                           undo and redo
    :label                 transaction label, if any
    :sequence-label        transaction sequence label, if any
    :tx-data-context       final transaction data context map
    :metrics               transaction metrics, when metrics collection is
                           enabled"
  ([txs]
   (transact nil txs))
  ([opts txs]
   (when *tps-debug*
     (send-off tps-counter tick (System/nanoTime)))
   ;; When strict evaluation-context scope checks are enabled, we also want to
   ;; verify that, for example, g/node-value isn't being used to evaluate an
   ;; out-of-transaction value from something like a property setter or override
   ;; :traverse-fn. However, it is perfectly valid to evaluate on the
   ;; out-of-transaction basis to generate the transaction steps themselves.
   ;; Producing transaction steps can materialize nodes in the system. Realize
   ;; them before taking the transaction's basis snapshot, also when strict
   ;; evaluation-context scope checks are disabled.
   ;; Transaction-local evaluations share the registry too. Keep it alive until
   ;; all steps finish, including failed and dry-run transactions.
   (with-evaluation-contexts-open
     (let [txs (eager-tx-data txs)
           transaction-context (make-transaction-context opts)
           pre-tx-basis (:basis transaction-context)
           undoable-changes (when (:undoable opts true)
                              (transient []))
           tx-result (do-strict-evaluation-context-scope-body
                       (it/transact* transaction-context undoable-changes txs))]
       (commit-tx-result! tx-result opts pre-tx-basis)
       tx-result))))

;; ---------------------------------------------------------------------------
;; Using transaction data
;; ---------------------------------------------------------------------------

(defn construct-shell
  "Constructs a shell node that materializes its outputs on demand.

  Outputs marked :non-materializing can be read without materializing the node.
  See defnode for how their fnk arguments are supplied on a shell.

  materialize-fn receives the node-id and evaluation-context and returns a map
  with :tx-data containing the transaction steps that populate it. It must
  materialize its prerequisites via materialize-prerequisites! before returning
  the map. These steps can initialize this node, create substructure and connect
  to existing nodes. Array inputs retain independent contributions; single
  inputs use the last connection. Other existing external state cannot be
  altered. Materialization replaces the shell with a regular node and runs its
  default setters before applying the returned steps.

  The optional :cache-entries-fn receives the finalized transaction
  result and returns endpoint/value pairs equivalent to evaluating those
  outputs on the materialized node. These values enter the evaluation-context
  cache after invalidation and are subject to the normal commit checks."
  [node-type properties materialize-fn]
  (in/construct-shell node-type properties materialize-fn))

(defn materialize-shell
  "Non-undoable transaction step that replaces a shell with a regular node and
  runs its default setters. Preserves its id, properties and connections. Used
  before applying materialization steps that have already been generated."
  [node-id]
  (it/materialize-shell node-id))

(defn initialize-shell-properties!
  "Initializes unassigned :non-materializing properties on a shell node.

  Properties must not have setters. Changes are local to the supplied
  evaluation-context until committed, and are not undoable. Does nothing if the
  node is no longer a shell. Cannot be called during materialization."
  [node-id properties evaluation-context]
  (it/initialize-shell-properties! node-id properties evaluation-context))

(defn materialize-prerequisites!
  "Registers and materializes a shell's direct prerequisites. Call from its
  materialize-fn before producing its own transaction steps. Their properties,
  incoming connections, and owned substructure must still match when replaying
  the materialization into another evaluation-context or the system."
  [node-id prerequisite-node-ids evaluation-context]
  (it/materialize-prerequisites! node-id prerequisite-node-ids evaluation-context))

(defn non-undoable
  "Marks a sequence of transaction steps so its effects are applied, but its
  realized TransactionChanges are omitted from undo."
  ([tx-data]
   [(it/non-undoable tx-data)])
  ([tx-data & more]
   [(it/non-undoable (concat tx-data more))]))

(defn- flattened-tx-data-into
  [result txs]
  (reduce
    (fn [result tx]
      (cond
        (nil? tx)
        result

        (it/non-undoable? tx)
        (flattened-tx-data-into result (it/non-undoable-tx-data tx))

        (sequential? tx)
        (flattened-tx-data-into result tx)

        :else
        (conj result tx)))
    result
    txs))

(defn- flattened-tx-data
  [txs]
  (if (it/non-undoable? txs)
    (flattened-tx-data (it/non-undoable-tx-data txs))
    (flattened-tx-data-into [] txs)))

(defn tx-data?
  "Returns true if the value is a (possibly nested) sequence of transaction
  steps."
  [value]
  (if (it/non-undoable? value)
    (tx-data? (it/non-undoable-tx-data value))
    (and (seqable? value)
         (reduce
           (fn [_ item]
             (if (it/tx-step? item)
               true
               (reduced false)))
           false
           (flattened-tx-data value)))))

(defn tx-data-step-types
  "Given a sequence of possibly nested transaction steps, returns a sequence of
  keywords identifying the type of each encountered transaction step. Used in
  tests."
  [txs]
  (sequence
    (map it/tx-step-type)
    (flattened-tx-data txs)))

(defn tx-data-added-arcs
  "Given a sequence of possibly nested transaction steps, returns a sequence of
  Arcs that will be added by any encountered :tx-step/connect steps."
  [txs]
  (sequence
    (keep it/tx-step-added-arc)
    (flattened-tx-data txs)))

(defn tx-data-added-nodes
  "Given a sequence of possibly nested transaction steps, returns a sequence of
  Nodes that will be added by any encountered :tx-step/add-nodes steps."
  [txs]
  (sequence
    (mapcat it/tx-step-added-nodes)
    (flattened-tx-data txs)))

(defn tx-data-added-node-ids
  "Given a sequence of possibly nested transaction steps, returns a sequence of
  node-ids that will be added by any encountered :tx-step/add-nodes steps."
  [txs]
  (map gt/node-id
       (tx-data-added-nodes txs)))

;; ---------------------------------------------------------------------------
;; Using transaction values
;; ---------------------------------------------------------------------------
(defn tx-result? [x]
  (and (map? x)
       (contains? x :status)
       (contains? x :basis)
       (contains? x :undoable-changes)
       (contains? x :nodes-added)))

(defn tx-nodes-added
  "Returns a list of the node-ids added given a result from a transaction, (tx-result)."
  [tx-result]
  (:nodes-added tx-result))

(defn transaction-basis
  "Returns the final basis from the result of a transaction given a tx-result"
  [tx-result]
  (:basis tx-result))

(defn migrated-node-ids
  "Returns the set of node-ids that were flagged as migrated from the result of a transaction given a tx-result."
  [tx-result]
  (-> tx-result :tx-data-context (:migrated-node-ids #{})))

;; ---------------------------------------------------------------------------
;; Intrinsics
;; ---------------------------------------------------------------------------
(defn strip-alias
  "If the list ends with :as _something_, return _something_ and the
  list without the last two elements"
  [argv]
  (if (and
        (<= 2 (count argv))
        (= :as (nth argv (- (count argv) 2))))
    [(last argv) (take (- (count argv) 2) argv)]
    [nil argv]))

(defmacro fnk
  [argv & tail]
  (let [param        (gensym "m")
        [alias argv] (strip-alias (vec argv))
        kargv        (mapv keyword argv)
        annotations  (into {} (map (juxt keyword meta)) argv)
        arglist      (interleave argv (map #(list `get param %) kargv))]
    (if alias
      `(with-meta
         (fn [~param]
           (let [~alias (select-keys ~param ~kargv)
                 ~@(vec arglist)]
             ~@tail))
         {:arguments (quote ~kargv)
          :annotations (quote ~annotations)})
      `(with-meta
         (fn [~param]
           (let ~(vec arglist) ~@tail))
         {:arguments (quote ~kargv)
          :annotations (quote ~annotations)}))))

(defmacro defnk
  [symb & body]
  (let [[name args]  (ctm/name-with-attributes symb body)]
    (assert (symbol? name) (str "Name for defnk is not a symbol:" name))
    `(def ~name (fnk ~@args))))

(defmacro constantly [v] `(let [ret# ~v] (dynamo.graph/fnk [] ret#)))

(defmacro deftype
  [symb & body]
  (let [fully-qualified-node-type-symbol (symbol (str *ns*) (str symb))
        key (keyword fully-qualified-node-type-symbol)]
    `(do
       (in/register-value-type '~fully-qualified-node-type-symbol ~key)
       (def ~symb (in/register-value-type ~key (in/make-value-type '~symb ~key ~@body))))))

(deftype Any        s/Any)
(deftype Bool       s/Bool)
(deftype Str        String)
(deftype Int        s/Int)
(deftype Num        s/Num)
(deftype NodeID     s/Int)
(deftype Keyword    s/Keyword)
(deftype KeywordMap {s/Keyword s/Any})
(deftype IdPair     [(s/one s/Str "id") (s/one s/Int "node-id")])
(deftype Dict       {s/Str s/Int})
(deftype Properties
  {:properties {s/Keyword {:node-id                              s/Int
                           (s/optional-key :validation-problems) s/Any
                           :value                                s/Any ; Can be property value or ErrorValue
                           :type                                 s/Any
                           s/Keyword                             s/Any}}
   (s/optional-key :node-id) s/Int
   (s/optional-key :display-order) [(s/conditional vector? [(s/one s/Any "category") s/Keyword] keyword? s/Keyword)]})
(deftype Err ErrorValue)

;; ---------------------------------------------------------------------------
;; Definition
;; ---------------------------------------------------------------------------
(defn construct
  "Creates an instance of a node. The node type must have been
  previously defined via `defnode`.

  The node's properties will all have their default values. The caller
  may pass key/value pairs to override properties.

  A node that has been constructed is not connected to anything and it
  doesn't exist in any graph yet.

  Example:
  (defnode GravityModifier
    (property acceleration Int (default 32))

  (construct GravityModifier :acceleration 16)"
  [node-type-ref & {:as args}]
  (in/construct node-type-ref args))

(defmacro defnode
  "Given a name and a specification of behaviors, creates a node,
   and attendant functions.

  Allowed clauses are:

  (inherits _symbol_)

  Compose the behavior from the named node type

  (input _symbol_ _schema_ [:array]?)

  Define an input with the name, whose values must match the schema.

  If the :array flag is present, then this input can have multiple
  outputs connected to it. Without the :array flag, this input can
  only have one incoming connection from an output.

  (property _symbol_ _property-type_ & _options_)

  Define a property with schema and, possibly, default value and
  constraints. Property options include the following:
    (default _value_)
    Set a default value for the property. If no default is set, then the property will be nil.

    (value _getter_)
    Define a custom getter. It must be an fnk. The fnk's arguments are magically wired the same as an output producer.

    (dynamic _label_ _evaluator_)
    Define a dynamic attribute of the property. The label is a symbol. The evaluator is an fnk like the getter.

    (static _label_ _value_)
    Define a static attribute of the property. The label is a symbol. Static attributes are stored in the node type definition and are available without constructing a node.

    (set (fn [evaluation-context self old-value new-value]))
    Define a custom setter. This is _not_ an fnk, but a strict function of 4 arguments.

  (output _symbol_ _type_ (:cached)? (:non-materializing)? _producer_)

  Define an output to produce values of type. The ':cached' flag is
  optional. _producer_ may be a var that names an fn, or fnk.  It may
  also be a function tail as [arglist] + forms.

  In the arglist, you can specify ^:raw or ^:try metadata tags on arguments to
  control how dependencies are evaluated. Tagging a property argument with ^:raw
  will bypass any (value _getter_) declared for the property, and instead
  produce the raw value assigned to the property map in the node or its override
  chain. Tagging an argument with ^:try allows the computation of the output
  even when some of its arguments are errors. Note that adding ^:try metadata on
  an :array input will not supply an ErrorValue to the fnk; instead, it will
  provide an array where some items might be ErrorValues.

  A ^:lazy output producer argument supplies a delay. Dereference it inside
  the producer when its value is needed and handle any ErrorValue it returns.
  The dependency still invalidates the output and is traversed during a dry run.

  Values produced on an output with the :cached flag will be cached in
  memory until the node is affected by some change in inputs or
  properties. At that time, the cached value will be sent for
  disposal.

  On a shell, a :non-materializing output or property getter receives its
  intrinsic arguments, inputs, and other :non-materializing outputs and
  properties. A connected input receives nil if its source is a shell and
  the source output is materializing. An array input preserves a slot for each
  connection, including these nil values. Unconnected single and array inputs
  yield nil and an empty vector, respectively. Materializing outputs and
  properties on the shell itself are passed as nil. Use (shell-node? _this)
  to select the shell implementation. It must produce the same value or error
  as the materialized implementation for the same logical state, even when a
  connected input is unavailable on the shell. Materialization alone does not
  invalidate the cached result. All declared dependencies still participate
  in normal invalidation.

  Example (from [[editors.atlas]]):

    (defnode TextureCompiler
      (input    textureset TextureSet)
      (property texture-filename Str (default \"\"))
      (output   texturec Any compile-texturec)))

    (defnode TextureSetCompiler
      (input    textureset TextureSet)
      (property textureset-filename Str (default \"\"))
      (output   texturesetc Any compile-texturesetc)))

    (defnode AtlasCompiler
      (inherit TextureCompiler)
      (inherit TextureSetCompiler))

  This will produce a record `AtlasCompiler`. `defnode` merges the
  behaviors appropriately.

    A node may also implement protocols or interfaces, using a syntax
  identical to `deftype` or `defrecord`. A node may implement any
  number of such protocols.

  Every node always implements dynamo.graph/Node."
  [symb & body]
  (let [[symb forms] (ctm/name-with-attributes symb body)
        fully-qualified-node-type-symbol (symbol (str *ns*) (str symb))
        node-type-def (in/process-node-type-forms fully-qualified-node-type-symbol forms)
        fn-paths (in/extract-def-fns node-type-def)
        fn-defs (for [[path func] fn-paths]
                  (list `def (in/dollar-name symb path) func))
        node-type-def (util/update-paths node-type-def fn-paths
                                         (fn [path func curr]
                                           (assoc curr :fn (list `var (in/dollar-name symb path)))))
        node-key (:key node-type-def)
        derivations (for [tref (:supertypes node-type-def)]
                      `(when-not (contains? (descendants ~(:key (deref tref))) ~node-key)
                         (derive ~node-key ~(:key (deref tref)))))
        node-type-def (update node-type-def :supertypes #(list `quote %))
        runtime-definer (symbol (str symb "*"))
        ;; TODO - investigate if we even need to register these types
        ;; in release builds, since we don't do schema checking?
        type-regs (for [[key-form value-type-form] (:register-type-info node-type-def)]
                    `(in/register-value-type ~key-form ~value-type-form))
        node-type-def (dissoc node-type-def :register-type-info)]
    `(do
       ~@type-regs
       ~@fn-defs
       (let [~'node-type-def ~node-type-def]
         (defn ~runtime-definer [] ~'node-type-def)
         (def ~symb (in/register-node-type ~node-key (in/map->NodeTypeImpl (~runtime-definer))))
         ~@derivations
         (in/verify-property-defaults ~'node-type-def)
         ~symb))))

;; ---------------------------------------------------------------------------
;; Transactions
;; ---------------------------------------------------------------------------

(defmacro make-nodes
  "Create a number of nodes in a graph, binding them to local names
   to wire up connections. The resulting code will return a collection
   of transaction steps, including the steps to construct nodes from the
   bindings.

   If the right side of the binding is a node type, it is used directly. If it
   is a vector, it is treated as a node type followed by initial property values.

  Example:

  (make-nodes [render     AtlasRender
               scene      scene/SceneRenderer
               background background/Gradient
               camera     [c/CameraController :camera (c/make-orthographic)]]
     (g/connect background   :renderable scene :renderables)
     (g/connect atlas-render :renderable scene :renderables))"
  [binding-expr & body-exprs]
  (if-not (vector? binding-expr)
    ;; Deprecated graph-ID argument. Remove after 2027-09-08.
    (do
      (assert (vector? (first body-exprs)) "make-nodes requires a vector for its binding")
      `(let [~(gensym "_graph-id") ~binding-expr]
         (make-nodes ~@body-exprs)))
    (do
      (assert (even? (count binding-expr)) "make-nodes requires an even number of forms in binding vector")
      (let [locals (take-nth 2 binding-expr)
            ctors  (take-nth 2 (next binding-expr))
            ids    (repeat (count locals) `(internal.system/next-node-id @*the-system*))]
        `(let [~@(interleave locals ids)]
           (concat
             (it/add-nodes
               [~@(map (fn [ctor id]
                         (if (sequential? ctor)
                           (if (= 2 (count ctor))
                             `(apply construct ~(first ctor) :_node-id ~id (mapcat identity ~(second ctor)))
                             `(construct ~@ctor :_node-id ~id))
                           `(construct  ~ctor :_node-id ~id)))
                       ctors
                       locals)])
             ~@body-exprs))))))

(defn operation-label
  "Set a human-readable label (MessagePattern or string) to describe the current transaction."
  [label]
  (it/label label))

(defn operation-sequence
  "Set a machine-readable label. Successive transactions with the same
  label will be coalesced into a single undo point."
  [label]
  (it/sequence-label label))

(defn take-node-ids
  "Claims a batch of unique node IDs."
  [^long node-id-count]
  (when (pos? node-id-count)
    (is/take-node-ids @*the-system* node-id-count)))

(defn add-node
  "Returns the transaction step for adding a node to the graph. The node will
  typically have been constructed beforehand using the construct function.

  Example:

  `(transact (add-node (construct SimpleTestNode)))`"
  [node]
  (it/add-nodes [node]))

(def add-nodes
  "Returns the transaction step for adding nodes to the graph. The nodes will
  typically have been constructed beforehand using the construct function."
  it/add-nodes)

(defn- construct-node-with-id
  [node-type args]
  (apply construct node-type :_node-id (is/next-node-id @*the-system*) (mapcat identity args)))

(defn make-node
  "Returns the transaction step for creating a new node.
  Needs to be executed within a transact to actually create the node
  on a graph.

  Example:

  `(transact (make-node SimpleTestNode))`"
  [node-type & args]
  (let [args (if (coll/empty? args)
               {}
               (if (= 1 (count args))
                 (first args)
                 (apply assoc {} args)))]
    (it/add-nodes [(construct-node-with-id node-type args)])))

(defn make-node!
  "Creates a node and returns its ID. Accepts the same arguments as make-node."
  [node-type & args]
  (first (tx-nodes-added (transact (apply make-node node-type args)))))

(defn delete-node
  "Returns the transaction step for deleting a node.
  Needs to be executed within a transact to actually create the node on a graph.

  Example:

  `(transact (delete-node node-id))`"
  [node-id]
  (assert node-id)
  (it/delete-node node-id))

(defn delete-nodes
  "Returns the transaction step for deleting nodes.
  Needs to be executed within a transact to actually delete the nodes from a graph."
  [node-ids]
  (it/delete-nodes node-ids))

(defn delete-node!
  "Creates the transaction step for deleting a node and runs it in a transaction.
  It returns the transaction results, tx-result

  Example:

  `(delete-node! node-id)`"
  [node-id]
  (assert node-id)
  (transact (delete-node node-id)))

(defn callback
  "Call the specified callback-fn with args when reaching the transaction step."
  [callback-fn & args]
  (it/callback callback-fn args nil))

(defn callback-ec
  "Same as callback, but injects the in-transaction evaluation-context
  as the first argument to the callback-fn."
  [callback-fn & args]
  (it/callback callback-fn args it/inject-evaluation-context-opts))

(defn expand
  "Call the specified function when reaching the transaction step and apply the
  returned transaction steps in the same transaction. opts may be nil or a map
  supporting :inject-evaluation-context and :catch-fn. The latter receives an
  Exception from generating or applying the steps and returns recovery steps,
  applied after discarding the failed expansion's graph changes, undo records
  and changes to :tx-data-context-atom. External side effects are not reverted."
  [opts tx-steps-fn & args]
  (it/expand tx-steps-fn args opts))

;; SDK api
(defn expand-ec
  "Call the specified function when reaching the transaction step with an
  in-transaction evaluation context as a first argument and apply the
  returned transaction steps in the same transaction

  NOTE: When used by outline's :tx-attach-fn, avoid creating g/connect txs in
  g/expand-ec to connect self to the child node. Outline inspects txs and
  filters out duplicate connections, but it can't see connection txs if they are
  created only when transaction is executed, as is the case with g/expand-ec"
  [f & args]
  (it/expand f args it/inject-evaluation-context-opts))

(defn connect
  "Make a connection from an output of the source node to an input on the target node.
   Takes effect when a transaction is applied.

  Example:

  `(transact (connect content-node :scalar view-node :first-name))`"
  [source-id source-label target-id target-label]
  (assert source-id)
  (assert target-id)
  (it/connect source-id source-label target-id target-label))

(defn connect!
  "Creates the transaction step to make a connection from an output of the source node to an input on the target node
  and applies it in a transaction

  Example:

  `(connect! content-node :scalar view-node :first-name)`"
  [source-id source-label target-id target-label]
  (assert source-id)
  (assert target-id)
  (transact (connect source-id source-label target-id target-label)))

(defn disconnect
  "Creates the transaction step to remove a connection from an output of the source node to the input on the target node.
  Note that there might still be connections between the two nodes,
  from other outputs to other inputs.  Takes effect when a transaction
  is applied with transact.

  Example:

  (`transact (disconnect aux-node :scalar view-node :last-name))`"
  [source-id source-label target-id target-label]
  (assert source-id)
  (assert target-id)
  (it/disconnect source-id source-label target-id target-label))

(defn disconnect!
  "Creates the transaction step to remove a connection from an output of the source node to the input on the target node.
  It also applies it in transaction, returning the transaction result, (tx-result).
  Note that there might still be connections between the two nodes,
  from other outputs to other inputs.

  Example:

  `(disconnect aux-node :scalar view-node :last-name)`"
  [source-id source-label target-id target-label]
  (transact (disconnect source-id source-label target-id target-label)))

(defn disconnect-sources
  ([target-id target-label]
   (disconnect-sources (now) target-id target-label))
  ([basis target-id target-label]
   (assert target-id)
   (it/disconnect-sources basis target-id target-label)))

(defn set-properties
  "Creates transaction steps to assign multiple values to a node's properties.
  You must call the transact function on the return value to see the effects.

  Example:
  `(transact (set-properties node-id :name \"item\" :opacity 0.5))`"
  [node-id & kvs]
  (coll/into-> kvs []
    (partition-all 2)
    (mapcat (fn [[property-label new-value]]
              (it/set-property node-id property-label new-value)))))

(defn set-properties!
  "Creates transaction steps to assign multiple values to a node's properties,
  then executes them in a transaction. Returns the result of the transaction,
  (tx-result)"
  [node-id & kvs]
  (transact (apply set-properties node-id kvs)))

(defn set-property
  "Creates a transaction step to assign a value to a node property. You must
  call the transact function on the return value to see the effects.

  Example:
  `(transact (set-property node-id :opacity 0.5))`"
  [node-id property-label value]
  (it/set-property node-id property-label value))

(defn set-property!
  "Creates a transaction step to assign a value to a node property, then
  executes it in a transaction. Returns the result of the transaction,
  (tx-result).

  Example:
  `(set-property! node-id :opacity 0.5)`"
  [node-id property-label value]
  (transact (set-property node-id property-label value)))

(defn update-property
  "Create the transaction step to apply a function to a node's property in a transaction. The
  function f will be invoked as if by (apply f current-value args).  It will take effect when the transaction is
  applied in a transact.

  Example:

  `(transact (g/update-property node-id :int-prop inc))`"
  [node-id p f & args]
  (it/update-property node-id p f args nil))

(defn update-property-ec
  "Same as update-property, but injects the in-transaction evaluation-context
  as the first argument to the update-fn."
  [node-id p f & args]
  (it/update-property node-id p f args it/inject-evaluation-context-opts))

(defn update-property!
  "Create the transaction step to apply a function to a node's property in a transaction. Then it applies the transaction.
   The function f will be invoked as if by (apply f current-value args).  The transaction results, (tx-result), are returned.

  Example:

  `g/update-property! node-id :int-prop inc)`"
  [node-id p f & args]
  (assert node-id)
  (transact (apply update-property node-id p f args)))

(defn clear-property
  [node-id p]
  (assert node-id)
  (it/clear-property node-id p))

(defn clear-property!
  [node-id p]
  (transact (clear-property node-id p)))

(defn update-graph-value [k f & args]
  (it/update-graph-value k f args))

(defn set-graph-value
  "Returns transaction steps assigning a graph value."
  [k v]
  (it/update-graph-value k (constantly v) []))

(defn set-graph-value!
  "Assigns a graph value in a transaction."
  [k v]
  (transact (set-graph-value k v)))

(defn user-data [node-id key]
  (is/user-data @*the-system* node-id key))

(defn user-data! [node-id key value]
  (swap! *the-system* is/assoc-user-data node-id key value)
  value)

(defn user-data-swap! [node-id key f & args]
  (-> (swap! *the-system* (fn [sys] (apply is/update-user-data sys node-id key f args)))
      (is/user-data node-id key)))

(defn user-data-merge! [values-by-key-by-node-id]
  (swap! *the-system* is/merge-user-data values-by-key-by-node-id)
  nil)

(defn invalidate
  "Creates the transaction step to invalidate all the outputs of the node.  It will take effect when the transaction is
  applied in a transact.

  Example:

  `(transact (invalidate node-id))`"
  [node-id]
  (assert node-id)
  (it/invalidate node-id))

(defn invalidate-output
  "Creates a transaction step to invalidate the specified output of the node.
  It will take effect when the transaction is applied in a transact call.

   Example:

   `(transact (invalidate-output node-id :output-label))`"
  [node-id output-label]
  {:pre [(node-id? node-id)
         (keyword? output-label)]}
  (it/invalidate-output node-id output-label))

(defn mark-defective
  "Creates the transaction step to mark a node as _defective_.
  This means that all the outputs of the node will be replace by the defective value.
  It will take effect when the transaction is applied in a transact.

  Example:

  `(transact (mark-defective node-id (g/error-fatal \"Resource Not Found\")))`"
  ([node-id defective-value]
   (assert node-id)
   (mark-defective node-id (node-type* node-id) defective-value))
  ([node-id node-type defective-value]
   (assert node-id)
   (let [jammable-outputs (in/jammable-output-labels node-type)]
     (list
       (set-property node-id :_output-jammers
         (zipmap jammable-outputs
                 (repeat defective-value)))
       (invalidate node-id)))))

(defn mark-defective!
  "Creates the transaction step to mark a node as _defective_.
  This means that all the outputs of the node will be replace by the defective value.
  It will take effect when the transaction is applied in a transact.

  Example:

  `(mark-defective! node-id (g/error-fatal \"Resource Not Found\"))`"
  [node-id defective-value]
  (assert node-id)
  (transact (mark-defective node-id defective-value)))

(defn defective?
  "Returns true if the specified node-id has been marked as _defective_, or
  false otherwise. The node-id must refer to a valid node."
  ([node-id]
   (defective? (now) node-id))
  ([basis node-id]
   (let [node (node-by-id basis node-id)]
     (assert node)
     (pos? (count (gt/get-property node basis :_output-jammers))))))

;; ---------------------------------------------------------------------------
;; Tracing
;; ---------------------------------------------------------------------------
;;
;; Run several tracers using (juxt (g/make-print-tracer) (g/make-tree-tracer result))
;;

(defn make-print-tracer
  "Prints an indented tree of all eval steps taken."
  []
  (let [depth (atom 0)]
    (fn [state node output-type label]
      (when (or (= :end state) (= :fail state))
        (swap! depth dec))
      (println (str (apply str (take @depth (repeat "  "))) state " " node " " output-type " " label))
      (when (= :begin state)
        (swap! depth inc)))))

(defn make-tree-tracer
  "Creates a tree trace of the evaluation of the form
  {:node-id ... :output-type ... :label ... :state ... :dependencies [{...} ...]}

  You can also pass in a function to decorate the steps.

    Timing:
    (defn timing-decorator [step state]
      (case state
        :begin (assoc step :start-time (System/currentTimeMillis))
        (:end :fail) (-> step
                         (assoc :elapsed (- (System/currentTimeMillis) (:start-time step)))
                         (dissoc :start-time))))

    Weight:
    (defn weight-decorator [step state]
      (case state
        :begin step
        :end (assoc step :weight (+ 1 (reduce + 0 (map :weight (:dependencies step)))))
        :fail (assoc step :weight 0)))

    Depth:
    (defn- depth-decorator [step state]
      (case state
        :begin step
        :end (assoc step :depth (+ 1 (or (:depth (first (:dependencies step))) 0)))
        :fail (assoc step :depth 0)))

    (g/with-evaluation-context
      [evaluation-context (g/make-evaluation-context
                            {:tracer (g/make-tree-tracer
                                       result-atom
                                       timing-decorator)})]
      (g/node-value node :output evaluation-context))"
  ([result-atom]
   (make-tree-tracer result-atom (fn [step _] step)))
  ([result-atom step-decorator]
   (let [stack (atom '())]
     (fn [state node output-type label]
       (case state
         :begin
         (swap! stack conj (step-decorator {:node-id node :output-type output-type :label label :dependencies []} state))

         (:end :fail)
         (let [step (step-decorator (assoc (first @stack) :state state) state)]
           (swap! stack rest)
           (let [parent (first @stack)]
             (if parent
               (swap! stack #(conj (rest %) (update parent :dependencies conj step)))
               (reset! result-atom step)))))))))

(defn tree-trace-seq [result]
  (tree-seq :dependencies :dependencies result))

;; ---------------------------------------------------------------------------
;; Values
;; ---------------------------------------------------------------------------

(defn pruned-evaluation-context
  "Selectively filters out cache entries from the supplied evaluation context.
  Returns a new evaluation context with only the cache entries that passed the
  cache-entry-pred predicate. The predicate function will be called with
  node-id, output-label, evaluation-context and should return true if the
  cache entry for the output-label should remain in the cache.
  The returned evaluation-context shares mutable state with the original, so
  the two evaluation-contexts must not be used concurrently by different
  threads."
  [evaluation-context cache-entry-pred]
  (in/pruned-evaluation-context evaluation-context cache-entry-pred))

(defn update-system-from-evaluation-context!
  "Commits materializations, shell property initializations and cache entries
  that remain valid in *the-system*. If that system has been replaced,
  discards the evaluation instead. Reuses the evaluated basis when the system
  basis is unchanged; otherwise re-performs the realized TransactionChanges.
  Does not rerun the materialize-fn or property setters. Stale prerequisites
  reject pending changes and cache entries; a later evaluation can materialize
  the shell again. Call on the system mutation thread after evaluation has
  finished, with exclusive ownership of the evaluation-context.
  Background evaluations must hand off their evaluation-context to that thread
  before calling this function, including for cache-only or empty evaluations.
  Every commit attempt closes the evaluation-context and all evaluation-contexts
  sharing its state, including when called on the wrong thread. For a tracing
  evaluation-context, commits only real changes and cache entries, excluding
  placeholders."
  [{:keys [basis-ref] :as evaluation-context}]
  (try
    (assert @basis-ref "Evaluation context is closed.")
    (is/assert-system-thread! @*the-system*)
    (let [[old-system new-system] (swap-vals! *the-system* is/update-system-from-evaluation-context evaluation-context)]
      (reset! basis-ref nil)
      (it/log-committed-materialization-results! @(:materialization-results-atom evaluation-context) old-system new-system))
    (finally
      (close-evaluation-context! evaluation-context)))
  nil)

(defmacro with-auto-evaluation-context
  "Evaluates the body and commits its materializations, shell property
  initializations and cache entries on the calling thread. Background callers
  must instead schedule the merge on the system mutation thread."
  [evaluation-context & body]
  `(with-evaluation-context [~evaluation-context (make-evaluation-context)]
     (let [result# (do-strict-evaluation-context-scope-body ~@body)]
       (update-system-from-evaluation-context! ~evaluation-context)
       result#)))

(defn- let-ec-strict-form
  [bindings & body]
  {:pre [(vector? bindings)
         (even? (count bindings))]}
  (let [private-bindings-per-binding (coll/into-> bindings []
                                       (partition-all 2)
                                       (map destructure))
        public-symbols (coll/into-> private-bindings-per-binding []
                         (mapcat #(take-nth 2 %))
                         (distinct))
        private-bindings (into [] cat private-bindings-per-binding)]
    (assert (every? symbol? public-symbols))
    (list*
      `let
      [public-symbols
       (list
         `with-auto-evaluation-context 'evaluation-context
         (list
           `let*
           private-bindings
           public-symbols))]
      body)))

(defn- form-references-evaluation-context? [form]
  (coll/some
    true?
    (coll/search
      form
      (fn [sub-form]
        (when (= 'evaluation-context sub-form)
          true)))))

(defn- let-ec-relaxed-form
  [evaluation-context-sym bindings & body]
  {:pre [(symbol? evaluation-context-sym)
         (vector? bindings)
         (even? (count bindings))]}
  (let [private-bindings
        (coll/into-> bindings []
          (partition-all 2)
          (mapcat
            (fn [[binding-form init-expr]]
              (destructure
                [binding-form
                 (if-not (form-references-evaluation-context? init-expr)
                   init-expr
                   `(let [~'evaluation-context ~evaluation-context-sym]
                      ~init-expr))]))))

        public-symbols
        (coll/into-> private-bindings []
          (take-nth 2)
          (distinct))]

    `(let [~public-symbols
           (with-evaluation-context [~evaluation-context-sym (make-evaluation-context)]
             (let ~private-bindings
               (update-system-from-evaluation-context! ~evaluation-context-sym)
               ~public-symbols))]
       ~@body)))

(defmacro let-ec
  "binding => binding-form init-expr
  binding-form => name, or destructuring-form
  destructuring-form => map-destructure-form, or seq-destructure-form

  Emit the supplied bindings in a let expression after creating a new
  evaluation-context from the current state of *the-system*. The
  evaluation-context is available for use inside the binding-forms, but is
  closed and merged back into the system before executing the body. Like
  with-auto-evaluation-context, this commits on the calling thread.

  Example:
  (g/let-ec [{:keys [view-id view-type]}
             (g/node-value app-view :active-view-info evaluation-context)

             camera-matrix
             (when (= :scene (:id view-type))
               (let [camera-id (g/node-value view-id :camera evaluation-context)]
                 (camera/matrix camera-id evaluation-context)))]

    (some-> camera-matrix
            math/invert))"
  [bindings & body]
  (if strict-evaluation-context-scopes
    (apply let-ec-strict-form bindings body)
    (apply let-ec-relaxed-form (gensym "evaluation-context__") bindings body)))

(def fake-system (is/make-system {:cache-size 0}))

(defmacro with-auto-or-fake-evaluation-context [evaluation-context & body]
  `(let [real-system# @*the-system*

         evaluation-context#
         (if real-system#
           (make-evaluation-context)
           (is/default-evaluation-context fake-system))]

     (with-evaluation-context [~evaluation-context evaluation-context#]
       (let [result# (do-strict-evaluation-context-scope-body ~@body)]
         (when real-system#
           (update-system-from-evaluation-context! ~evaluation-context))
         result#))))

(defmacro with-materialization-blocked
  "Evaluates body without materializing shell nodes.

  An attempt to materialize a shell throws (error-fn shell-node) before the
  caller starts or waits for the load."
  [error-fn & body]
  `(binding [it/*materialization-error-fn* ~error-fn]
     ~@body))

(defn materialize-node!
  "Materializes a shell before inspecting its structure in evaluation-context.

  With only a node-id, commits the materialization on the calling thread."
  ([node-id]
   (with-auto-evaluation-context evaluation-context
     (materialize-node! node-id evaluation-context)))
  ([node-id evaluation-context]
   (it/materialize-node! node-id evaluation-context)))

(defn node-value
  "Pull a value from a node's output, property or input, identified by `label`.
  The value may be cached, or it may be computed on demand. This is
  transparent to the caller.

  This uses the value of the node and its output at the time the
  evaluation-context was created. If the evaluation-context is left out, an
  evaluation-context will be created from the current state of the system and
  the caller will receive a value consistent with the most recently committed
  transaction.

  Materialized nodes and cache entries are committed to the system automatically
  on the calling thread if the evaluation-context was left out. Background
  callers must pass an explicit evaluation-context and commit it on the system
  thread by calling update-system-from-evaluation-context!.

  Example:

  `(node-value node-id :chained-output)`"
  ([node-id label]
   (with-auto-evaluation-context evaluation-context
     (node-value node-id label evaluation-context)))
  ([node-id label evaluation-context]
   (when (some? node-id)
     (let [basis @(:basis-ref evaluation-context)]
       (assert basis "Evaluation context is closed.")
       (in/node-value (ig/node-by-id-at basis node-id) label evaluation-context)))))

(defn valid-node-value
  "Like the node-value function, but throws an exception if evaluation produced
  an ErrorValue."
  ([node-id label]
   (with-auto-evaluation-context evaluation-context
     (valid-node-value node-id label evaluation-context)))
  ([node-id label evaluation-context]
   (let [value (node-value node-id label evaluation-context)]
     (if-not (error? value)
       value
       (let [{:keys [basis-ref]} evaluation-context
             node-type-kw (node-type-kw @basis-ref node-id)]
         (throw
           (ex-info
             (format "Evaluation produced an ErrorValue from %s on %s %d."
                     label
                     (symbol node-type-kw)
                     node-id)
             {:node-type-kw node-type-kw
              :label label
              :error value})))))))

(defn maybe-node-value
  "Like the node-value function, but returns nil if evaluation produced an
  ErrorValue or the label does not exist on the node."
  ([node-id label]
   (with-auto-evaluation-context evaluation-context
     (maybe-node-value node-id label evaluation-context)))
  ([node-id label evaluation-context]
   (when (some? node-id)
     (let [basis @(:basis-ref evaluation-context)]
       (assert basis "Evaluation context is closed.")
       (let [node (ig/node-by-id-at basis node-id)]
         (when (some-> node gt/node-type (in/behavior label))
           (let [value (in/node-value node label evaluation-context)]
             (when-not (error? value)
               value))))))))

(defmacro tx-cached-value!
  "With :tx-cache/reuse, returns the value at the key path in the evaluation
  context's transaction data if present. On a miss, or with :tx-cache/replace,
  evaluates value-expr, stores the result at the key path, and returns it.
  Use dry-run-evaluation-context to isolate writes during tracing."
  [evaluation-context-expr tx-data-context-key-path-expr value-expr tx-cache-policy-expr]
  `(let [tx-data-context-atom# (:tx-data-context-atom ~evaluation-context-expr)
         tx-data-context-key-path# ~tx-data-context-key-path-expr
         cached-value# (case ~tx-cache-policy-expr
                         :tx-cache/reuse (get-in @tx-data-context-atom# tx-data-context-key-path# :dynamo.graph/not-found)
                         :tx-cache/replace :dynamo.graph/not-found)]
     (if (not= :dynamo.graph/not-found cached-value#)
       cached-value#
       (let [evaluated-value# ~value-expr]
         (swap! tx-data-context-atom# assoc-in tx-data-context-key-path# evaluated-value#)
         evaluated-value#))))

(defn tx-cached-node-value!
  "Like the node-value function, but caches the result in the
  :tx-data-context-atom of the supplied evaluation-context if it doesn't have a
  cache. This is mostly a workaround for the fact that the evaluation-context
  supplied to property setters inside transactions does not contain a cache.
  Some operations, like resource lookups, can benefit hugely from caching the
  lookup maps. This cache bypasses regular graph invalidation. Use
  :tx-cache/reuse while the output is stable and :tx-cache/replace to refresh
  it from node-value after it may have changed. With a regular graph cache,
  both policies use node-value. See DEFEDIT-1411."
  [node-id label evaluation-context tx-cache-policy]
  (if (or (nil? node-id) (:cache-atom evaluation-context))
    (case tx-cache-policy
      (:tx-cache/reuse :tx-cache/replace) (node-value node-id label evaluation-context))
    (tx-cached-value! evaluation-context (pair :tx-node-value-cache (gt/endpoint node-id label))
      (node-value node-id label evaluation-context)
      tx-cache-policy)))

(definline raw-property-value*
  "Fast raw property access to the given node. Will bypass the property value
  fnk if present, but does traverse the override hierarchy. This can be more
  efficient than the node-value function, as it doesn't need to create an
  evaluation-context, check output jammers, and so on. It will simply return the
  value in the property map for the first node in the override chain that
  provides it. You should only really use this with properties that don't have a
  value fnk on nodes that you're sure haven't been marked defective."
  [basis node property-label]
  `(gt/get-property ~node ~basis ~property-label))

(definline raw-property-value
  "Fast raw property access to the given node-id. Will bypass the property value
  fnk if present, but does traverse the override hierarchy. This can be more
  efficient than the node-value function, as it doesn't need to create an
  evaluation-context, check output jammers, and so on. It will simply return the
  value in the property map for the first node in the override chain that
  provides it. You should only really use this with properties that don't have a
  value fnk on nodes that you're sure haven't been marked defective."
  [basis node-id property-label]
  `(let [basis# ~basis
         node# (ig/node-by-id-at basis# ~node-id)]
     (raw-property-value* basis# node# ~property-label)))

(defn graph-value
  "Reads a graph value from the current or supplied basis."
  ([k] (graph-value (now) k))
  ([basis k] (-> basis gt/graph-values (get k))))

;; ---------------------------------------------------------------------------
;; Interrogating the Graph
;; ---------------------------------------------------------------------------
(defn inputs
  "Return the input arcs to this node.

  If there are no inputs connected, returns an empty collection."
  ([node-id]       (inputs (now) node-id))
  ([basis node-id] (ig/arcs-by-target basis node-id))
  ([basis node-id label] (ig/arcs-by-target basis node-id label)))

(defn outputs
  "Return the output arcs from this node.

  If there are no outputs connected, returns an empty collection."
  ([node-id]       (outputs (now) node-id))
  ([basis node-id] (ig/arcs-by-source basis node-id))
  ([basis node-id label] (ig/arcs-by-source basis node-id label)))

(defn explicit-inputs
  "Return the explicit input arcs to this node as a collection of Arc records,
  or nil if there are no matching arcs. When a label is supplied, only arcs
  connected to that input are returned."
  ([node-id]
   (explicit-inputs (now) node-id))
  ([basis node-id]
   (ig/explicit-arcs-by-target basis node-id))
  ([basis node-id label]
   (ig/explicit-arcs-by-target basis node-id label)))

(defn explicit-outputs
  "Return the explicit output arcs from this node as a collection of Arc records,
  or nil if there are no matching arcs. When a label is supplied, only arcs
  connected to that output are returned."
  ([node-id]
   (explicit-outputs (now) node-id))
  ([basis node-id]
   (ig/explicit-arcs-by-source basis node-id))
  ([basis node-id label]
   (ig/explicit-arcs-by-source basis node-id label)))

(defn node-feeding-into
  "Find the one-and-only node ID that sources this input on this node.
   Should you use this on an input label with multiple connections,
   the result is undefined."
  ([node-id label]
   (node-feeding-into (now) node-id label))
  ([basis node-id label]
   (some-> (first (inputs basis node-id label))
           gt/source-id)))

(defn- input-source-endpoints [basis node-id input-label]
  (mapv gt/source-endpoint (inputs basis node-id input-label)))

(defn immediate-predecessor-endpoints
  "Returns the declared dependencies of a label in the supplied basis.

  Follows inputs to connected outputs and skips synthesized fnk arguments."
  [basis node-id label]
  (let [node-type (node-type* basis node-id)]
    (if-let [output (get (declared-outputs node-type) label)]
      (coll/into-> (:dependencies output) []
        (remove in/synthesized-arguments)
        (mapcat
          (fn [dependency-label]
            (if (not= label dependency-label)
              [(endpoint node-id dependency-label)]
              ;; A passthrough output reads the input of the same name.
              (when (has-input? node-type label)
                (input-source-endpoints basis node-id label))))))
      (when (has-input? node-type label)
        (input-source-endpoints basis node-id label)))))

(defn required-shell-node-ids
  "Finds shells with outputs that require materialization upstream of the
  supplied output endpoints. Follows value dependencies in the basis without
  evaluating nodes or consulting cached output values."
  [basis endpoints]
  (let [required-node-ids (LinkedHashSet.)
        deferred-labels-by-node-id (volatile! {})

        shell-input-source-endpoint
        (fn shell-input-source-endpoint [arc]
          (let [source-id (gt/source-id arc)
                source-label (gt/source-label arc)]
            (if (or (.contains required-node-ids source-id)
                    (not (in/output-will-materialize? (node-by-id basis source-id) source-label)))
              (gt/source-endpoint arc)
              ;; Another path may require the source later in this traversal.
              (do
                (vswap! deferred-labels-by-node-id update source-id coll/conj-vector source-label)
                nil))))]
    (pre-traverse
      basis
      (vec endpoints)
      (fn value-predecessors [basis endpoint]
        (let [node-id (endpoint-node-id endpoint)
              label (endpoint-label endpoint)
              node (node-by-id basis node-id)]
          (cond
            (or (not (shell-node? node))
                (.contains required-node-ids node-id))
            (immediate-predecessor-endpoints basis node-id label)

            ;; Follow the inputs this output can read while the node is a shell.
            (not (in/materializing-output? (gt/node-type node) label))
            (let [output (get (declared-outputs (gt/node-type node)) label)]
              (vswap! deferred-labels-by-node-id update node-id coll/conj-vector label)
              (coll/into-> (:shell-input-labels output) []
                (mapcat #(inputs basis node-id %))
                (keep shell-input-source-endpoint)))

            ;; This is the first output that requires this shell to materialize.
            ;; After materialization, previously deferred outputs on this node
            ;; can read their full dependencies too. Follow those paths now.
            :else
            (let [deferred-labels (get @deferred-labels-by-node-id node-id)]
              (.add required-node-ids node-id)
              (vswap! deferred-labels-by-node-id dissoc node-id)
              (coll/into-> (coll/conj-vector deferred-labels label) []
                (mapcat #(immediate-predecessor-endpoints basis node-id %))))))))
    (vec required-node-ids)))

(defn invalidate-outputs!
  "Invalidate the given outputs and _everything_ that could be
  affected by them. Outputs are specified as a seq of Endpoints
  for both the argument and return value."
  ([outputs]
   (when-not (coll/empty? outputs)
     (swap! *the-system* is/invalidate-outputs outputs)
     nil)))

(defn cache-output-values!
  "Write the supplied key-value pairs to the cache. Downstream endpoints will be
  invalidated if the value differs from the previously cached entry."
  [endpoint+value-pairs]
  (when-not (coll/empty? endpoint+value-pairs)
    (swap! *the-system* is/cache-output-values endpoint+value-pairs)
    nil))

(defn node-instance*?
  "Returns true if the node is a member of a given type, including
   supertypes."
  [type node]
  (if-let [nt (and type (gt/node-type node))]
    (in/inherits? nt type)
    false))

(defn node-instance?
  "Returns true if the node is a member of a given type, including
   supertypes."
  ([type node-id]
   (node-instance? (now) type node-id))
  ([basis type node-id]
   (node-instance*? type (ig/node-by-id-at basis node-id))))

(defn node-kw-instance?
  "Returns true if the node is a member of a given type keyword, including
   supertypes."
  [basis type-kw node-id]
  (isa? (node-type-kw basis node-id) type-kw))

(defn node-instance-match*
  "Returns the first node-type from the provided sequence of node-types that
  matches the node or one of its supertypes, or nil if no match was found."
  [node node-types]
  (when-some [node-type-key (-> node gt/node-type deref :key)]
    (some (fn [type]
            (let [type-key (:key @type)]
              (when (isa? node-type-key type-key)
                type)))
          node-types)))

(defn node-instance-match
  "Returns the first node-type from the provided sequence of node-types that
  matches the node or one of its supertypes, or nil if no match was found."
  ([node-id node-types]
   (node-instance-match (now) node-id node-types))
  ([basis node-id node-types]
   (node-instance-match* (ig/node-by-id-at basis node-id) node-types)))

;; ---------------------------------------------------------------------------
;; Support for serialization, copy & paste, and drag & drop
;; ---------------------------------------------------------------------------
(def ^:private write-handlers (transit/record-write-handlers internal.node.NodeTypeRef internal.node.ValueTypeRef))
(def ^:private read-handlers  (transit/record-read-handlers  internal.node.NodeTypeRef internal.node.ValueTypeRef))

(defn read-graph
  "Read a graph fragment from a string. Returns a fragment suitable
  for pasting."
  ([s] (read-graph s {}))
  ([^String s extra-handlers]
   (let [handlers (merge read-handlers extra-handlers)
         reader   (transit/reader (ByteArrayInputStream. (.getBytes s "UTF-8")) :json {:handlers handlers})]
     (transit/read reader))))

(defn write-graph
  "Return a serialized string representation of the graph fragment."
  ([fragment]
   (write-graph fragment {}))
  ([fragment extra-handlers]
   (let [handlers (merge write-handlers extra-handlers)
         out      (ByteArrayOutputStream. 4096)
         writer   (transit/writer out :json {:handlers handlers})]
     (transit/write writer fragment)
     (.toString out "UTF-8"))))

(defn- serialize-arc [id-dictionary ^Arc arc]
  [(id-dictionary (.source-id arc))
   (.source-label arc)
   (id-dictionary (.target-id arc))
   (.target-label arc)])

(defn- predecessors [pred basis node-id]
  (into []
        (keep (fn [^Arc arc]
                (when (pred basis arc)
                  (.source-id arc))))
        (inputs basis node-id)))

(defn override-predecessors
  "This is an optimized version of the predecessors function above that is used
  when processing overrides. We do this a lot, since a complex project can have
  a lot of override nodes. Instead of taking a general traversal predicate, this
  optimized function inlines some aspects of the graph traversal, with a few
  minor optimizations that apply specifically to overrides. Specifically, this
  function will only traverse :cascade-delete inputs."
  [pred basis ^long target-id]
  (when-some [target-node (ig/node-by-id-at basis target-id)]
    (let [nodes (gt/nodes basis)
          tarcs (gt/tarcs basis)]
      (loop [result []
             node-id target-id
             override-chain '()
             followed-inputs (in/cascade-deletes (gt/node-type target-node))]
        (let [node (get nodes node-id)]
          (if-not node
            result
            (let [arc-tables-by-input-label (tarcs node-id)
                  explicit-arcs (when arc-tables-by-input-label
                                  (into []
                                        (comp
                                          (mapcat (comp ig/arc-table-arcs arc-tables-by-input-label))
                                          (filter (fn [arc]
                                                    (let [source-id (gt/source-id arc)]
                                                      (and (contains? nodes source-id)
                                                           (pred basis arc))))))
                                        followed-inputs))
                  source-node-ids (into []
                                        (comp
                                          (map gt/source-id)
                                          (distinct))
                                        explicit-arcs)
                  result' (if (zero? (count source-node-ids))
                            result
                            (into result
                                  (reduce (fn [source-node-ids override-id]
                                            (mapv (fn [source-node-id]
                                                    (or (ig/override-of basis source-node-id override-id)
                                                        source-node-id))
                                                  source-node-ids))
                                          source-node-ids
                                          override-chain)))
                  original-node-id (gt/original node)]
              (if (nil? original-node-id)
                result'
                (recur result'
                       (long original-node-id)
                       (conj override-chain (gt/override-id node))
                       (persistent!
                         (transduce (map gt/target-label)
                                    disj!
                                    (transient followed-inputs)
                                    explicit-arcs)))))))))))

(defn- input-traverse
  [basis pred root-ids]
  (ig/pre-traverse basis root-ids (partial predecessors pred)))

(defn default-node-serializer [node]
  (let [node-id                (gt/node-id node)
        all-node-properties    (into {} (map (fn [[key value]] [key (:value value)])
                                             (:properties (node-value node-id :_declared-properties))))
        properties-without-fns (util/filterm (comp not fn? val) all-node-properties)]
    {:node-type  (gt/node-type node)
     :properties properties-without-fns}))

(def opts-schema {(s/optional-key :traverse?) Runnable
                  (s/optional-key :serializer) Runnable
                  (s/optional-key :external-refs) {s/Int s/Keyword}
                  (s/optional-key :external-labels) {s/Int #{s/Keyword}}})

(defn override-originals
  "Given a node id, returns a sequence of node ids starting with the
  non-override node and proceeding with every override node leading
  up to and including the supplied node id."
  ([node-id]
   (override-originals (now) node-id))
  ([basis node-id]
   (ig/override-originals basis node-id)))

(defn- deep-arcs-by-source
  "Like arcs-by-source, but also includes connections from nodes earlier in the
  override chain. Note that arcs-by-target already does this."
  ([source-id]
   (deep-arcs-by-source (now) source-id))
  ([basis source-id]
   (into []
         (mapcat (partial ig/arcs-by-source basis))
         (override-originals basis source-id))))

(defn copy
  "Given a vector of root ids, and an options map that can contain an
  `:traverse?` predicate and a `serializer` function, returns a copy
  graph fragment that can be serialized or pasted.  Works on the
  current basis, if a basis is not provided.

   The `:traverse?` predicate determines whether the target node will be
  included at all. If it returns a falsey value, then traversal stops
  there. That node and all arcs to it will be left behind. If the
  predicate returns true, then that node --- or a stand-in for it ---
  will be included in the fragment.

  `:traverse?` will be called with the basis and an Arc.

   The `:serializer` function determines _how_ to represent the node
  in the fragment.  `dynamo.graph/default-node-serializer` adds a map
  with the original node's properties and node type. `paste` knows how
  to turn that map into a new (copied) node.

   You would use a `:serializer` function if you wanted to record a
  memo that could later be used to resolve and connect to an existing
  node rather than copy it.

  `:serializer` will be called with the node value. It must return an
   associative data structure (e.g., a map or a record).

   Note that connections to or from any nodes along the override chain
  will be flattened to source or target the serialized node instead of
  the nodes that it overrides.

   You can use `:external-refs` and `:external-labels` to add
  connections to nodes that are not copied, even when there exist
  connections to these nodes. To do this, need to specify a mapping
  from external node id to it's referenced id keyword (`:external-refs`)
  and then specify which labels of that node we are interested in when
  performing a copy (`:external-labels`). Note that you need to provide
  an inverse map of external refs (a map from reference id keyword to
  node id) when doing paste for it to succeed.

  Example:

  `(g/copy root-ids {:traverse? (comp not resource-node-id? (fn [basis ^Arc arc] (.target-id arc))
                     :serializer (some-fn custom-serializer default-node-serializer %)
                     :external-refs {project :project}
                     :external-labels {project #{:settings}}})"
  ([root-ids opts]
   (copy (now) root-ids opts))
  ([basis root-ids {:keys [traverse? serializer external-refs external-labels]
                    :or {traverse? fn/constantly-false
                         serializer default-node-serializer}
                    :as opts}]
   (s/validate opts-schema opts)
   (let [arcs-by-source (partial deep-arcs-by-source basis)
         arcs-by-target (partial ig/arcs-by-target basis)
         serializer #(assoc (serializer (ig/node-by-id-at basis %2)) :serial-id %1)
         original-ids (input-traverse basis traverse? root-ids)
         replacements (zipmap original-ids (map-indexed serializer original-ids))
         serial-ids (into {}
                          (mapcat (fn [[original-id {serial-id :serial-id}]]
                                    (map #(vector % serial-id)
                                         (override-originals basis original-id))))
                          replacements)
         include-arc? (partial ig/arc-endpoints-p
                               (fn [id label]
                                 (or (contains? serial-ids id)
                                     (and (contains? external-refs id)
                                          (contains? (get external-labels id) label)))))
         serialize-dictionary (into serial-ids external-refs)
         serialize-arc (partial serialize-arc serialize-dictionary)
         incoming-arcs (mapcat arcs-by-target original-ids)
         outgoing-arcs (mapcat arcs-by-source original-ids)
         fragment-arcs (into []
                             (comp (filter include-arc?)
                                   (map serialize-arc)
                                   (distinct))
                             (concat incoming-arcs outgoing-arcs))]
     {:roots (mapv serial-ids root-ids)
      :nodes (vec (vals replacements))
      :arcs fragment-arcs
      :node-id->serial-id serial-ids})))

(defn- deserialize-arc
  [id-dictionary arc]
  (-> arc
      (update 0 id-dictionary)
      (update 2 id-dictionary)
      (->> (apply connect))))

(defn default-node-deserializer
  [_basis {:keys [node-type properties]}]
  (construct-node-with-id node-type properties))

(defn paste
  "Given a graph fragment from copying, provides the
  transaction data to create the nodes on the graph and connect all
  the new nodes together with the same arcs in the fragment.  It will
  take effect when it is applied with a transact.

  Any nodes that were replaced during the copy must be resolved into
  real nodes here. That is the job of the `:deserializer` function. It
  receives the current or supplied basis and whatever data the
  :serializer function returned.

  `dynamo.graph/default-node-deserializer` creates new nodes (copies)
  from the fragment. Yours may look up nodes in the graph, create new
  instances, or anything else. The deserializer _must_ return valid
  transaction data, even if that data is just an empty vector.

  If you serialized any arcs to external nodes when doing a copy, you
  need to provide `:external-refs` here to resolve references to
  external nodes - a map from reference id keyword to a referenced
  node id.

  Example:

  `(g/paste fragment {:deserializer default-node-deserializer
                      :external-refs {:project project}})"
  ([fragment opts] (paste (now) fragment opts))
  ([basis fragment {:keys [deserializer external-refs]
                    :or {deserializer default-node-deserializer
                         external-refs {}}}]
   (let [deserializer  (partial deserializer basis)
         nodes         (map deserializer (:nodes fragment))
         new-nodes     (into [] (remove #(ig/node-by-id-at basis (gt/node-id %))) nodes)
         node-txs      (it/add-nodes new-nodes)
         node-ids      (map gt/node-id nodes)
         id-dictionary (zipmap (map :serial-id (:nodes fragment)) node-ids)
         deserialize-dictionary (into id-dictionary external-refs)
         connect-txs   (mapcat #(deserialize-arc deserialize-dictionary %) (:arcs fragment))]
     {:root-node-ids      (map id-dictionary (:roots fragment))
      :nodes              node-ids
      :tx-data            (into node-txs connect-txs)
      :serial-id->node-id id-dictionary})))

;; ---------------------------------------------------------------------------
;; Sub-graph instancing
;; ---------------------------------------------------------------------------

(defn make-override-traverse-fn [traverse?]
  (partial override-predecessors traverse?))

(def always-override-traverse-fn
  (make-override-traverse-fn
    (fn always-override-traverse-fn [_basis ^Arc _arc]
      true)))

(def never-override-traverse-fn
  (make-override-traverse-fn
    (fn never-override-traverse-fn [_basis ^Arc _arc]
      false)))

(defn default-override-init-fn [_evaluation-context _original-node-id->override-node-id]
  [])

(defn default-override-properties-by-node-id [_node-id]
  {})

(defn override
  "Creates an override of root-id and its selected descendants.

  All originals must be materialized before this step runs."
  ([root-id]
   (override root-id {} default-override-init-fn))
  ([root-id opts]
   (override root-id opts default-override-init-fn))
  ([root-id opts init-fn]
   (let [{:keys [traverse-fn init-props-fn properties-by-node-id]
          :or {traverse-fn always-override-traverse-fn
               properties-by-node-id default-override-properties-by-node-id}} opts]
     (it/override root-id traverse-fn init-props-fn init-fn properties-by-node-id))))

(defn transfer-overrides
  "Transfers existing overrides to new originals.

  Any node receiving an override must already be materialized."
  [from-id->to-id]
  (it/transfer-overrides from-id->to-id))

(defn overrides
  ([root-id]
   (overrides (now) root-id))
  ([basis root-id]
   (ig/get-overrides basis root-id)))

(defn override-original
  ([node-id]
   (override-original (now) node-id))
  ([basis node-id]
   (ig/override-original basis node-id)))

(defn override-root
  ([node-id]
   (override-root (now) node-id))
  ([basis node-id]
   (if-some [original (some->> node-id (override-original basis))]
     (recur basis original)
     node-id)))

(defn override?
  ([node-id]
   (override? (now) node-id))
  ([basis node-id]
   (some? (override-original basis node-id))))

(defn override-id
  ([node-id]
   (override-id (now) node-id))
  ([basis node-id]
   (when-some [node (node-by-id basis node-id)]
     (:override-id node))))

(defn node-property-overridden? [node property]
  (gt/property-overridden? node property))

(defn property-overridden?
  ([node-id property]
   (property-overridden? (now) node-id property))
  ([basis node-id property]
   (if-let [node (node-by-id basis node-id)]
     (node-property-overridden? node property)
     false)))

(defn property-value-origin?
  ([node-id prop-kw]
   (property-value-origin? (now) node-id prop-kw))
  ([basis node-id prop-kw]
   (if (override? basis node-id)
     (property-overridden? basis node-id prop-kw)
     true)))

(defn node-property-dynamic
  "Returns the value of a dynamic associated with a specific node property
  If the dynamic does not exist, returns the provided not-found value, or throws
  an assertion error if there was no not-found value provided"
  ([node property-label dynamic-label evaluation-context]
   (let [ret (node-property-dynamic node property-label dynamic-label ::not-found evaluation-context)]
     (assert (not (identical? ret ::not-found))
             (format "Dynamic %s not found on property %s in node-type %s." dynamic-label property-label (:k (node-type node))))
     ret))
  ([node property-label dynamic-label not-found evaluation-context]
   (let [node-type (node-type node)
         property-def (get (in/all-properties node-type) property-label)
         _ (assert property-def (format "Property %s not found in node-type %s." property-label (:k node-type)))
         dynamic-fnk (-> property-def (get :dynamics) (get dynamic-label))]
     (if dynamic-fnk
       (let [dynamic-fn (:fn dynamic-fnk)
             dynamic-args (coll/into-> (:arguments dynamic-fnk) {}
                            (map (fn [arg-label]
                                   (let [arg-value (case arg-label
                                                     :_this node
                                                     (in/node-value node arg-label evaluation-context))]
                                     (pair arg-label arg-value)))))]
         (dynamic-fn dynamic-args))
       not-found))))

(defmulti node-key
  "Used to identify a node uniquely within a scope. This has various uses,
  among them is that we will restore overridden properties during resource sync
  for nodes that return a non-nil node-key. Usually this only happens for
  ResourceNodes, but this also enables us to restore overridden properties on
  nodes produced by the resource :load-fn."
  (fn [node-id {:keys [basis-ref] :as _evaluation-context}]
    (if-some [node-type-kw (node-type-kw @basis-ref node-id)]
      node-type-kw
      (throw (ex-info (str "Unknown node id: " node-id)
                      {:node-id node-id})))))

(defmethod node-key :default [_node-id _evaluation-context] nil)

(defn overridden-properties
  "Returns a map of overridden prop-keywords to property values. Values will be
  produced by property value functions if possible."
  [node-id {:keys [basis-ref] :as evaluation-context}]
  (if-let [node (node-by-id @basis-ref node-id)]
    (let [node-type (gt/node-type node)]
      (into {}
            (map (fn [[prop-kw raw-prop-value]]
                   [prop-kw (if (has-property? node-type prop-kw)
                              (in/node-value node prop-kw evaluation-context)
                              raw-prop-value)]))
            (in/node-value node :_overridden-properties evaluation-context)))
    {}))

(defn collect-overridden-properties
  "Collects overridden property values from override nodes originating from the
  scope of the specified source-node-id. The idea is that one should be able to
  delete source-node-id, recreate it from disk, and re-apply the collected
  property values to the freshly created override nodes resulting from the
  resource :load-fn. Overridden properties will be collected from nodes whose
  node-key multi-method implementation returns a non-nil value. This will be
  used as a key along with the override-id to uniquely identify the node among
  the new set of nodes created by the :load-fn."
  ([source-node-id]
   (with-auto-evaluation-context evaluation-context
     (collect-overridden-properties source-node-id evaluation-context)))
  ([source-node-id {:keys [basis-ref] :as evaluation-context}]
   (persistent!
     (reduce
       (fn [properties-by-override-node-key override-node-id]
         (or (when-some [override-id (override-id @basis-ref override-node-id)]
               (when-some [node-key (node-key override-node-id evaluation-context)]
                 (let [override-node-key [override-id node-key]
                       overridden-properties (overridden-properties override-node-id evaluation-context)]
                   (if (contains? properties-by-override-node-key override-node-key)
                     (let [node-type-kw (node-type-kw @basis-ref override-node-id)]
                       (throw
                         (ex-info
                           (format "Duplicate node key `%s` from %s"
                                   node-key
                                   node-type-kw)
                           {:node-key node-key
                            :node-type node-type-kw
                            :source-node-id source-node-id
                            :override-node-id override-node-id
                            :override-node-key override-node-key
                            :properties-by-override-node-key (persistent! properties-by-override-node-key)})))
                     (when (seq overridden-properties)
                       (assoc! properties-by-override-node-key
                         override-node-key overridden-properties))))))
             properties-by-override-node-key))
       (transient {})
       (ig/pre-traverse @basis-ref [source-node-id] ig/cascade-delete-sources)))))

(defn restore-overridden-properties
  "Restores collected-properties obtained from the collect-overridden-properties
  function to override nodes originating from the scope of the specified
  target-node-id. Returns a sequence of transaction steps. Target nodes are
  identified by the value returned from their node-key multi-method
  implementation along with the override-id that produced them."
  ([target-node-id collected-properties]
   (with-auto-evaluation-context evaluation-context
     (eager-tx-data
       (restore-overridden-properties target-node-id collected-properties evaluation-context))))
  ([target-node-id collected-properties {:keys [basis-ref] :as evaluation-context}]
   (for [node-id (ig/pre-traverse @basis-ref [target-node-id] ig/cascade-delete-sources)]
     (when-some [override-id (override-id @basis-ref node-id)]
       (when-some [node-key (node-key node-id evaluation-context)]
         (let [override-node-key [override-id node-key]
               overridden-properties (collected-properties override-node-key)]
           (for [[prop-kw prop-value] overridden-properties]
             (set-property node-id prop-kw prop-value))))))))

;; ---------------------------------------------------------------------------
;; Boot, initialization, and facade
;; ---------------------------------------------------------------------------
(defn initialize!
  "Set up the initial system including the graph, caches, and disposal queues"
  [config]
  (reset! *the-system* (is/make-system config))
  (low-memory/add-callback!
    (fn low-memory-callback! []
      (log/info :message "Clearing the system cache in desperation due to low-memory conditions.")
      (clear-system-cache!))))

(defn undo!
  "Reverts the changes from the top undo step and moves it to the redo stack.

  Example:
  `(undo! undo-key)`"
  [undo-key]
  (with-evaluation-contexts-open
    (swap! *the-system* is/undo-action undo-key))
  nil)

(defn has-undo?
  "Returns true/false if an undo is available"
  [undo-key]
  (not (coll/empty? (is/undo-stack (is/maybe-undo @*the-system* undo-key)))))

(defn undo-stack-count
  "Returns the number of entries in the undo stack"
  [undo-key]
  (let [undo-stack (is/undo-stack (is/maybe-undo @*the-system* undo-key))]
    (count undo-stack)))

(defn undo-stack-revision
  "Returns a monotonically increasing revision that changes whenever the undo
  or redo state for the undo-key changes."
  [undo-key]
  (is/undo-stack-revision @*the-system* undo-key))

(defn undo-stack-revisions
  "Returns a map of undo-key -> undo-stack-revision that includes all undo
  stacks. Useful when you need to know if there has been changes to any of the
  undo stacks."
  []
  (is/undo-stack-revisions @*the-system*))

(defn redo!
  "Reapplies the changes from the top redo step and moves it to the undo stack.

  Example:
  `(redo! undo-key)`"
  [undo-key]
  (with-evaluation-contexts-open
    (swap! *the-system* is/redo-action undo-key))
  nil)

(defn has-redo?
  "Returns true/false if a redo is available"
  [undo-key]
  (not (coll/empty? (is/redo-stack (is/maybe-undo @*the-system* undo-key)))))

(defn reset-undo!
  "Clears undo

  Example:
  `(reset-undo! undo-key)`"
  [undo-key]
  (swap! *the-system* is/clear-undo undo-key)
  nil)

(defn cancel!
  "Given an `undo-key` and a `sequence-id` reverts all undoable changes that were
  made using that `sequence-id`.

  Example:
  `(cancel! undo-key :a)`"
  [undo-key sequence-id]
  (with-evaluation-contexts-open
    (swap! *the-system* is/cancel-undo undo-key sequence-id))
  nil)

(defn evaluation-context?
  "Check if a value is an evaluation context"
  [x]
  (and (map? x)
       (contains? x :basis-ref)
       (contains? x :in-production)
       (contains? x :local-atom)
       (contains? x :hits-atom)))
