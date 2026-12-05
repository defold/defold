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

(ns internal.value-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [internal.util :as util]
            [internal.node :as in]
            [internal.transaction :as it]
            [support.test-support :as ts]
            [internal.graph.error-values :as ie]
            [internal.graph.types :as gt])
  (:import [internal.graph.error_values ErrorValue]))

(def ^:dynamic *calls*)

(defn tally [node fn-symbol]
  (swap! *calls* update-in [node fn-symbol] (fnil inc 0)))

(defn get-tally [node fn-symbol]
  (get-in @*calls* [node fn-symbol] 0))

(defmacro expect-call-when [node fn-symbol & body]
  `(let [calls-before# (get-tally ~node ~fn-symbol)]
     ~@body
     (is (= (inc calls-before#) (get-tally ~node ~fn-symbol)))))

(defmacro expect-no-call-when [node fn-symbol & body]
  `(let [calls-before# (get-tally ~node ~fn-symbol)]
     ~@body
     (is (= calls-before# (get-tally ~node ~fn-symbol)))))

(defn- cached? [cache node-id label]
  (contains? cache (gt/endpoint node-id label)))

(g/defnode CacheTestNode
  (input first-name g/Str)
  (input last-name  g/Str)
  (input operand    g/Str)

  (property scalar g/Str)

  (output uncached-value  g/Str
          (g/fnk [_node-id scalar]
            (tally _node-id 'produce-simple-value)
            scalar))

  (output expensive-value g/Str :cached
          (g/fnk [_node-id]
            (tally _node-id 'compute-expensive-value)
            "this took a long time to produce"))

  (output nickname g/Str :cached
          (g/fnk [_node-id first-name]
            (tally _node-id 'passthrough-first-name)
            first-name))

  (output derived-value g/Str :cached
          (g/fnk [_node-id first-name last-name]
            (tally _node-id 'compute-derived-value)
            (str first-name " " last-name)))

  (output another-value g/Str :cached
          (g/fnk [_node-id]
            "this is distinct from the other outputs"))

  (output nil-value g/Str :cached
          (g/fnk [_this]
            (tally _this 'compute-nil-value)
            nil)))

(defn build-sample-project
  []
  (g/tx-nodes-added
    (g/transact
      (g/make-nodes [name1     [CacheTestNode :scalar "Jane"]
                     name2     [CacheTestNode :scalar "Doe"]
                     combiner  CacheTestNode
                     expensive CacheTestNode
                     nil-val   CacheTestNode]
        (g/connect name1 :uncached-value combiner :first-name)
        (g/connect name2 :uncached-value combiner :last-name)
        (g/connect name1 :uncached-value expensive :operand)))))

(defn with-function-counts
  [f]
  (binding [*calls* (atom {})]
    (f)))

(use-fixtures :each with-function-counts)

(g/defnode LazyArgumentNode
  (inherits CacheTestNode)
  (property enabled g/Bool (default false))
  (output selected-value g/Str :cached
          (g/fnk [enabled ^:lazy uncached-value]
            (when enabled @uncached-value))))

;; A conditional output can skip an expensive argument. Edits still invalidate
;; it, and a dry run still traces the argument without producing it.
(deftest lazy-output-argument-test
  (ts/with-clean-system
    (let [node (g/make-node! LazyArgumentNode :scalar "first")
          traced-labels (atom #{})]
      (g/with-auto-evaluation-context evaluation-context
        (let [dry-evaluation-context
              (g/dry-run-evaluation-context evaluation-context
                                            (fn trace-label [_state _node-id _output-type label]
                                              (swap! traced-labels conj label)))]
          (g/node-value node :selected-value dry-evaluation-context)
          (is (contains? @traced-labels :uncached-value))
          (is (zero? (get-tally node 'produce-simple-value)))))
      (expect-no-call-when node 'produce-simple-value
                           (is (nil? (g/node-value node :selected-value))))
      (g/set-property! node :enabled true)
      (expect-call-when node 'produce-simple-value
                        (is (= "first" (g/node-value node :selected-value))))
      (g/set-property! node :scalar "second")
      (expect-call-when node 'produce-simple-value
                        (is (= "second" (g/node-value node :selected-value)))))))

;; Context conversion isolates direct writes and restores the original atoms,
;; including when temporary caching is disabled or tracing is nested.
(deftest dry-run-evaluation-context-isolates-state-test
  (doseq [no-local-temp [false true]]
    (ts/with-clean-system
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:no-local-temp no-local-temp})]
        (swap! (:tx-data-context-atom evaluation-context) assoc ::existing-value false)
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)
              live-run-evaluation-context (g/live-run-evaluation-context dry-evaluation-context)]
          (is (identical? evaluation-context (g/live-run-evaluation-context evaluation-context)))
          (is (identical? dry-evaluation-context (g/dry-run-evaluation-context dry-evaluation-context)))
          (is (identical? (:basis-ref evaluation-context) (:basis-ref dry-evaluation-context)))
          (is (identical? (:cache-atom evaluation-context) (:cache-atom dry-evaluation-context)))
          (doseq [atom-key [:local-atom :local-temp-atom :hits-atom :tx-data-context-atom]]
            (let [original-atom (get evaluation-context atom-key)
                  tracing-atom (get dry-evaluation-context atom-key)]
              (is (identical? original-atom (get live-run-evaluation-context atom-key)))
              (if-not original-atom
                (is (nil? tracing-atom))
                (do
                  (is (not (identical? original-atom tracing-atom)))
                  (is (= @original-atom @tracing-atom))))))
          (swap! (:tx-data-context-atom dry-evaluation-context) assoc ::tracing-value nil)
          (swap! (:tx-data-context-atom live-run-evaluation-context) assoc ::real-value 7)
          (let [nested-context (g/dry-run-evaluation-context live-run-evaluation-context)]
            (is (= {::existing-value false ::real-value 7} @(:tx-data-context-atom nested-context)))
            (swap! (:tx-data-context-atom nested-context) assoc ::nested-value nil)
            (is (identical? (:tx-data-context-atom evaluation-context)
                            (:tx-data-context-atom (g/live-run-evaluation-context nested-context)))))
          (is (= {::existing-value false ::real-value 7} @(:tx-data-context-atom evaluation-context)))
          (is (= {::existing-value false ::tracing-value nil} @(:tx-data-context-atom dry-evaluation-context))))))))

;; Tracing accepts an optional tracer without copying an already isolated
;; context again. Returning to live evaluation must stop trace callbacks.
;; A live context keeps the tracer its caller installed.
(deftest evaluation-context-conversion-manages-tracers-test
  (ts/with-clean-system
    (let [node (g/make-node! CacheTestNode :scalar "live value")
          traces (atom 0)
          inherited-traces (atom 0)
          tracer (fn trace-node [_state _node-id _output-type _label]
                   (swap! traces inc))
          inherited-tracer (fn inherited-tracer [_state _node-id _output-type _label]
                             (swap! inherited-traces inc))]
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:tracer inherited-tracer})]
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context tracer)
              retraced-context (g/dry-run-evaluation-context dry-evaluation-context inherited-tracer)
              live-run-evaluation-context (g/live-run-evaluation-context dry-evaluation-context)]
          (is (nil? (:tracer (g/dry-run-evaluation-context evaluation-context))))
          (is (nil? (:tracer (g/dry-run-evaluation-context dry-evaluation-context nil))))
          (is (identical? tracer (:tracer dry-evaluation-context)))
          (is (identical? inherited-tracer (:tracer retraced-context)))
          (doseq [atom-key [:local-atom :local-temp-atom :hits-atom :tx-data-context-atom]]
            (is (identical? (get dry-evaluation-context atom-key) (get retraced-context atom-key))))
          (is (nil? (g/node-value node :uncached-value dry-evaluation-context)))
          (is (pos? @traces))
          (is (nil? (g/node-value node :uncached-value retraced-context)))
          (is (pos? @inherited-traces))
          (let [trace-counts [@traces @inherited-traces]]
            (is (not (contains? live-run-evaluation-context :tracer)))
            (is (= "live value" (g/node-value node :uncached-value live-run-evaluation-context)))
            (is (= trace-counts [@traces @inherited-traces]))
            (is (identical? evaluation-context (g/live-run-evaluation-context evaluation-context)))
            (is (= "live value" (g/node-value node :uncached-value evaluation-context)))
            (is (< (second trace-counts) @inherited-traces))))))))

;; Raw mode changes would expose shared caches to placeholders or let live
;; evaluation consume them. Require conversion before evaluating any output.
(deftest evaluation-mode-requires-context-conversion-test
  (ts/with-clean-system
    (let [node (g/make-node! CacheTestNode :scalar "live value")]
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)]
          (doseq [context [(assoc evaluation-context :dry-run true)
                           (dissoc dry-evaluation-context :dry-run)
                           (assoc dry-evaluation-context :dry-run false)]]
            (is (thrown-with-msg? AssertionError #"Use g/dry-run-evaluation-context or g/live-run-evaluation-context"
                                  (g/node-value node :uncached-value context))))
          (doseq [dry-run [false true]]
            (is (thrown? AssertionError (g/make-evaluation-context {:dry-run dry-run}))))
          (is (= 0 (get-tally node 'produce-simple-value)))
          (is (= "live value" (g/node-value node :uncached-value evaluation-context))))))))

;; Converting and committing a dry-run context must isolate a supplied atom
;; and exclude tracing placeholders from the system cache.
(deftest constructed-dry-run-context-excludes-tracing-state-test
  (ts/with-clean-system
    (let [node (g/make-node! CacheTestNode)
          tx-data-context-atom (atom {::existing-value false})
          dry-evaluation-context (g/dry-run-evaluation-context
                                   (g/make-evaluation-context {:tx-data-context-atom tx-data-context-atom}))]
      (is (nil? (g/node-value node :another-value dry-evaluation-context)))
      (swap! (:tx-data-context-atom dry-evaluation-context) assoc ::tracing-value nil)
      (is (= {::existing-value false} @tx-data-context-atom))
      (is (identical? tx-data-context-atom (:tx-data-context-atom (g/live-run-evaluation-context dry-evaluation-context))))
      (g/update-system-from-evaluation-context! dry-evaluation-context)
      (is (= "this is distinct from the other outputs" (g/node-value node :another-value))))))

;; Tracing memoizes misses, including nil and false, in its isolated context.
;; Real cached values remain reusable and macro arguments are evaluated once.
(deftest tx-cached-values-isolate-dry-run-misses-test
  (doseq [value [nil false 7]]
    (ts/with-clean-system
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)
              context-evaluations (atom 0)
              path-evaluations (atom 0)
              value-evaluations (atom 0)
              query (fn query [context]
                      (g/tx-cached-value!
                        (do (swap! context-evaluations inc) context)
                        (do (swap! path-evaluations inc) [::cached-value])
                        (do (swap! value-evaluations inc) value)
                        :tx-cache/reuse))]
          (dotimes [_ 2]
            (is (= value (query dry-evaluation-context))))
          (is (= {} @(:tx-data-context-atom evaluation-context)))
          (is (= {::cached-value value} @(:tx-data-context-atom dry-evaluation-context)))
          (is (= 1 @value-evaluations))
          (is (= value (query evaluation-context)))
          (is (= {::cached-value value} @(:tx-data-context-atom evaluation-context)))
          (is (= value (query dry-evaluation-context)))
          (is (= value (query evaluation-context)))
          (is (= value (query (g/dry-run-evaluation-context evaluation-context))))
          (is (= 2 @value-evaluations))
          (is (= 6 @context-evaluations @path-evaluations)))))))

;; Replacing a transaction entry must publish the new value to later reuse
;; calls, even when the old or new value is falsey.
(deftest tx-cache-replace-test
  (ts/with-clean-system
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (let [source (atom nil)
            query (fn query [tx-cache-policy]
                    (g/tx-cached-value! evaluation-context [::value] @source tx-cache-policy))]
        (doseq [expected [nil false 7]]
          (reset! source expected)
          (is (= expected (query :tx-cache/replace)))
          (reset! source ::changed)
          (is (= expected (query :tx-cache/reuse))))
        (is (thrown? IllegalArgumentException (query :unknown-policy)))))))

;; A replacement must read the current transaction step's basis and publish
;; the result to later steps that reuse the same node output.
(deftest tx-cached-node-value-replace-test
  (ts/with-clean-system
    (let [node (g/make-node! CacheTestNode :scalar "first")
          expect-value (fn expect-value [expected tx-cache-policy]
                         (g/callback-ec
                           (fn check-value [evaluation-context]
                             (is (= expected (g/tx-cached-node-value! node :scalar evaluation-context tx-cache-policy))))))]
      (g/transact
        [(expect-value "first" :tx-cache/reuse)
         (g/set-property node :scalar "second")
         (expect-value "first" :tx-cache/reuse)
         (expect-value "second" :tx-cache/replace)
         (g/set-property node :scalar "third")
         (expect-value "second" :tx-cache/reuse)]))))

;; A transaction cache miss surrounding node-value must not leak its tracing
;; placeholder, including the node helper's fallback without a system cache.
(deftest tx-cached-values-isolate-tracing-placeholders-test
  (doseq [node-helper [false true]
          system-cache [false true]]
    (ts/with-clean-system
      (let [node (g/make-node! CacheTestNode :scalar "real value")]
        (g/with-evaluation-context [evaluation-context
                                    (if system-cache
                                      (g/make-evaluation-context)
                                      (in/custom-evaluation-context {:basis (g/now)}))]
          (let [query (fn query [context]
                        (if node-helper
                          (g/tx-cached-node-value! node :uncached-value context :tx-cache/reuse)
                          (g/tx-cached-value! context [::node-value]
                            (g/node-value node :uncached-value context)
                            :tx-cache/reuse)))]
            (is (nil? (query (g/dry-run-evaluation-context evaluation-context))))
            (is (= {} @(:tx-data-context-atom evaluation-context)))
            (is (= "real value" (query evaluation-context)))
            (is (= "real value" (g/node-value node :uncached-value evaluation-context)))))))))

;; Tracing records migrations only in its isolated context. A transaction
;; preview still executes real callbacks and reports their migration metadata.
(deftest migrated-nodes-isolate-dependency-tracing-test
  (ts/with-clean-system
    (let [node (g/make-node! CacheTestNode :scalar "original")]
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)]
          (is (nil? (g/flag-nodes-as-migrated! dry-evaluation-context [node])))
          (is (= #{node} (:migrated-node-ids @(:tx-data-context-atom dry-evaluation-context))))
          (is (= {} @(:tx-data-context-atom evaluation-context)))
          (g/flag-nodes-as-migrated! evaluation-context [node])
          (is (= #{node} (:migrated-node-ids @(:tx-data-context-atom evaluation-context))))
          (let [tx-result (g/transact {:dry-run true}
                            [(g/set-property node :scalar "preview")
                             (g/callback-ec
                               (fn record-migration [context]
                                 (g/flag-nodes-as-migrated! context [node])))])]
            (is (= #{node} (get-in tx-result [:tx-data-context :migrated-node-ids])))
            (is (= "original" (g/node-value node :scalar)))))))))

(deftest project-cache
  (ts/with-clean-system
    (let [[name1 name2 combiner expensive] (build-sample-project)]
      (testing "uncached values are unaffected"
        (is (= "Jane" (g/node-value name1 :uncached-value)))))))

(deftest caching-avoids-computation
  (testing "cached values are only computed once"
    (ts/with-clean-system
      (let [[name1 name2 combiner expensive] (build-sample-project)]
        (is (= "Jane Doe" (g/node-value combiner :derived-value)))
        (expect-no-call-when combiner 'compute-derived-value
                             (doseq [x (range 100)]
                               (g/node-value combiner :derived-value))))))

  (testing "cached nil values are only computed once"
    (ts/with-clean-system
      (let [[name1 name2 combiner expensive nil-value] (build-sample-project)]
        (is (nil? (g/node-value nil-value :nil-value)))
        (expect-no-call-when nil-value 'compute-nil-value
                             (doseq [x (range 100)]
                               (g/node-value nil-value :nil-value)))
        (let [cache (g/cache)]
          (is (cached? cache nil-value :nil-value))))))

  (testing "modifying inputs invalidates the cached value"
    (ts/with-clean-system
      (let [[name1 name2 combiner expensive] (build-sample-project)]
        (is (= "Jane Doe" (g/node-value combiner :derived-value)))
        (expect-call-when combiner 'compute-derived-value
                          (g/transact (it/update-property name1 :scalar (constantly "John") [] nil))
                          (is (= "John Doe" (g/node-value combiner :derived-value)))))))

  (testing "cached values are distinct"
    (ts/with-clean-system
      (let [[name1 name2 combiner expensive] (build-sample-project)]
        (is (= "this is distinct from the other outputs" (g/node-value combiner :another-value)))
        (is (not= (g/node-value combiner :another-value) (g/node-value combiner :expensive-value))))))

  (testing "cache invalidation only hits dependent outputs"
    (ts/with-clean-system
      (let [[name1 name2 combiner expensive] (build-sample-project)]
        (is (= "Jane" (g/node-value combiner :nickname)))
        (expect-call-when combiner 'passthrough-first-name
                          (g/transact (it/update-property name1 :scalar (constantly "Mark") [] nil))
                          (is (= "Mark" (g/node-value combiner :nickname))))
        (expect-no-call-when combiner 'passthrough-first-name
                             (g/transact (it/update-property name2 :scalar (constantly "Brandenburg") [] nil))
                             (is (= "Mark" (g/node-value combiner :nickname)))
                             (is (= "Mark Brandenburg" (g/node-value combiner :derived-value))))))))

(g/defnode OverrideValueNode
  (property int-prop g/Int)
  (property name g/Str)
  (input overridden g/Str)
  (input an-input g/Str)
  (output output g/Str (g/fnk [overridden] overridden))
  (output foo    g/Str (g/fnk [an-input] an-input)))

(defn build-override-project
  []
  (let [nodes (ts/tx-nodes
                (g/make-node OverrideValueNode)
                (g/make-node CacheTestNode :scalar "Jane"))
        [override jane]  nodes]
    (g/transact
      (g/connect jane :uncached-value override :overridden))
    nodes))

(deftest invalid-resource-values
  (ts/with-clean-system
    (let [[override jane] (build-override-project)]
      (testing "requesting a non-existent label throws"
        (is (thrown? AssertionError (g/node-value override :aint-no-thang)))))))

(deftest update-sees-in-transaction-value
  (ts/with-clean-system
    (let [[node]            (ts/tx-nodes (g/make-node OverrideValueNode :name "a project" :int-prop 0))
          after-transaction (g/transact
                              (concat
                                (g/update-property node :int-prop inc)
                                (g/update-property node :int-prop inc)
                                (g/update-property node :int-prop inc)
                                (g/update-property node :int-prop inc)))]
      (is (= 4 (g/node-value node :int-prop))))))

(g/defnode OutputChaining
  (property a-property g/Int (default 0))

  (output chained-output g/Int :cached
          (g/fnk [a-property]
            (inc a-property))))

(deftest output-caching-does-not-accidentally-cache-inputs
  (ts/with-clean-system
    (let [[node-id] (ts/tx-nodes (g/make-node OutputChaining))]
      (g/node-value node-id :chained-output)
      (let [cache (g/cache)]
        (is (cached? cache node-id :chained-output))
        (is (not (cached? cache node-id :a-property)))))))

(g/defnode Source
  (property constant g/Keyword))

(g/defnode ValuePrecedence
  (property overloaded-output-input-property g/Keyword (default :property))
  (output   overloaded-output-input-property g/Keyword (g/fnk [] :output))

  (input    overloaded-input-property g/Keyword)
  (output   overloaded-input-property g/Keyword (g/fnk [overloaded-input-property] overloaded-input-property))

  (property the-property g/Keyword (default :property))

  (output   output-using-overloaded-output-input-property g/Keyword (g/fnk [overloaded-output-input-property] overloaded-output-input-property))

  (input    eponymous g/Keyword)
  (output   eponymous g/Keyword (g/fnk [eponymous] eponymous))

  (property position g/Keyword (default :position-property))
  (output   position g/Str     (g/fnk [position] (name position)))
  (output   transform g/Str    (g/fnk [position] position))

  (input    renderables           g/Keyword :array)
  (output   renderables           g/Str     (g/fnk [renderables] (apply str (mapcat name renderables))))
  (output   transform-renderables g/Str     (g/fnk [renderables] renderables)))

(deftest node-value-precedence
  (ts/with-clean-system
    (let [[node s1] (ts/tx-nodes (g/make-node ValuePrecedence)
                                 (g/make-node Source :constant :input))]
      (g/transact
        (concat
          (g/connect s1 :constant node :overloaded-input-property)
          (g/connect s1 :constant node :eponymous)))
      (is (= :output             (g/node-value node :overloaded-output-input-property)))
      (is (= :input              (g/node-value node :overloaded-input-property)))
      (is (= :property           (g/node-value node :the-property)))
      (is (= :output             (g/node-value node :output-using-overloaded-output-input-property)))
      (is (= :input              (g/node-value node :eponymous)))
      (is (= "position-property" (g/node-value node :transform)))))

  (testing "output uses another output, which is a function of an input with the same name"
    (ts/with-clean-system
      (let [[combiner s1 s2 s3] (ts/tx-nodes (g/make-node ValuePrecedence)
                                             (g/make-node Source :constant :source-1)
                                             (g/make-node Source :constant :source-2)
                                             (g/make-node Source :constant :source-3))]
        (g/transact
          (concat
            (g/connect s1 :constant combiner :renderables)
            (g/connect s2 :constant combiner :renderables)
            (g/connect s3 :constant combiner :renderables)))
        (is (= "source-1source-2source-3" (g/node-value combiner :transform-renderables)))))))

(deftest invalidation
  (ts/with-clean-system
    (let [[content-node aux-node] (ts/tx-nodes (g/make-node CacheTestNode :scalar "Snake")
                                               (g/make-node CacheTestNode :scalar "Plissken"))
          [view-node]    (ts/tx-nodes (g/make-node CacheTestNode))]
      (g/transact
        [(g/connect content-node :scalar view-node :first-name)
         (g/connect aux-node     :scalar view-node :last-name)])

      (expect-call-when
        view-node 'compute-derived-value
        (is (= "Snake Plissken" (g/node-value view-node :derived-value))))

      (g/transact (g/set-property aux-node :scalar "Solid"))

      (expect-call-when
        view-node 'compute-derived-value
        (is (= "Snake Solid" (g/node-value view-node :derived-value))))

      (g/transact
        [(g/disconnect     aux-node :scalar view-node :last-name)
         (g/disconnect content-node :scalar view-node :first-name)
         (g/connect        aux-node :scalar view-node :first-name)
         (g/connect    content-node :scalar view-node :last-name)])

      (expect-call-when
        view-node 'compute-derived-value
        (is (= "Solid Snake" (g/node-value view-node :derived-value))))

      (expect-no-call-when
        view-node 'compute-derived-value
        (is (= "Solid Snake" (g/node-value view-node :derived-value)))))))

(g/defnode SubstitutingInputsNode
  (input unary-no-sub     g/Any)
  (input multi-no-sub     g/Any :array)
  (input unary-with-sub   g/Any :substitute 99)
  (input multi-with-sub   g/Any :array :substitute (fn [err]
                                                     (util/map-vals #(if (g/error? %) 4848 %) err)))

  (output unary-no-sub    g/Any  (g/fnk [unary-no-sub] unary-no-sub))
  (output multi-no-sub    g/Any  (g/fnk [multi-no-sub] multi-no-sub))
  (output unary-with-sub  g/Any  (g/fnk [unary-with-sub] unary-with-sub))
  (output multi-with-sub  g/Any  (g/fnk [multi-with-sub] multi-with-sub)))

(g/defnode ConstantNode
  (output nil-output        g/Any  (g/fnk [] nil))
  (output scalar-with-error g/Any  (g/fnk [] (g/error-fatal :scalar)))
  (output scalar            g/Any  (g/fnk [] 1))
  (output everything        g/Any  (g/fnk [] 42)))

(defn arrange-sv-error
  [label connected? source-label]
  (ts/with-clean-system
    (let [[receiver const] (ts/tx-nodes (g/make-node SubstitutingInputsNode)
                                        (g/make-node ConstantNode))]
      (when connected?
        (g/transact (g/connect const source-label receiver label)))
      (def sv-val (g/node-value receiver label))
      (g/node-value receiver label))))

(deftest error-value-replacement
  (testing "source doesn't send errors"
    (ts/with-clean-system
      (are [label connected? source-label expected-pfn-val]
        (= expected-pfn-val (arrange-sv-error label connected? source-label))
        ;; output-label connected? source-label  expected-pfn
        :unary-no-sub   false      :dontcare         nil
        :multi-no-sub   false      :dontcare         '()
        :unary-with-sub false      :dontcare         nil
        :multi-with-sub false      :dontcare         '()

        :unary-no-sub   true       :nil-output       nil
        :unary-with-sub true       :nil-output       nil

        :unary-no-sub   true       :scalar          1
        :unary-with-sub true       :everything      42

        :multi-no-sub   true       :scalar          '(1)
        :multi-with-sub true       :everything      '(42))))

  (binding [in/*suppress-schema-warnings* true]
    (testing "source sends errors"
      (testing "unary inputs"
        (ts/with-clean-system
          (let [[receiver const] (ts/tx-nodes
                                   (g/make-nodes [receiver SubstitutingInputsNode
                                                  const    ConstantNode]
                                     (g/connect const :scalar-with-error receiver :unary-no-sub)
                                     (g/connect const :scalar-with-error receiver :unary-with-sub)))]
            (is (g/error? (g/node-value receiver :unary-no-sub)))
            (is (= 99     (g/node-value receiver :unary-with-sub))))))
      (testing "multivalued inputs"
        (ts/with-clean-system
          (let [[receiver const] (ts/tx-nodes
                                   (g/make-nodes [receiver SubstitutingInputsNode
                                                  const    ConstantNode]
                                     (g/connect const :scalar            receiver :multi-no-sub)
                                     (g/connect const :scalar-with-error receiver :multi-no-sub)
                                     (g/connect const :scalar            receiver :multi-no-sub)
                                     (g/connect const :everything        receiver :multi-no-sub)

                                     (g/connect const :scalar            receiver :multi-with-sub)
                                     (g/connect const :scalar-with-error receiver :multi-with-sub)
                                     (g/connect const :scalar            receiver :multi-with-sub)
                                     (g/connect const :everything        receiver :multi-with-sub)))]
            (is (g/error?           (g/node-value receiver :multi-no-sub)))
            (is (= [1 4848 1 42]    (g/node-value receiver :multi-with-sub)))))))))

(g/defnode StringInputIntOutputNode
  (input string-input g/Str)
  (output int-output g/Str (g/fnk [] 1))
  (output combined g/Str (g/fnk [string-input] string-input)))

(deftest input-schema-validation-warnings
  (binding [in/*suppress-schema-warnings* true]
    (testing "schema validations on inputs"
      (ts/with-clean-system
        (let [[node1] (ts/tx-nodes (g/make-node StringInputIntOutputNode))]
          (g/transact (g/connect node1 :int-output node1 :string-input))
          (is (thrown-with-msg? Exception #"SCHEMA-VALIDATION" (g/node-value node1 :combined))))))))

(g/defnode ConstantPropertyNode
  (property a-property g/Any))

(defn- cause [ev]
  (when (instance? ErrorValue ev)
    (first (:causes ev))))

(deftest error-values-are-not-wrapped-from-properties
  (ts/with-clean-system
    (let [[node]      (ts/tx-nodes (g/make-node ConstantPropertyNode))
          _           (g/mark-defective! node (g/error-fatal "bad"))
          error-value (g/node-value node :a-property)]
      (is (g/error?      error-value))
      (is (empty?        (:causes   error-value)))
      (is (= node        (:_node-id error-value)))
      (is (= :a-property (:_label   error-value)))
      (is (= :fatal     (:severity error-value))))))

(g/defnode ErrorReceiverNode
  (input single g/Any)
  (input multi  g/Any :array)

  (output single-output g/Any (g/fnk [single] single))
  (output multi-output  g/Any (g/fnk [multi]  multi)))

(deftest error-values-are-aggregated
  (testing "single-valued input with an error results in single error out."
    (ts/with-clean-system
      (let [[sender receiver] (ts/tx-nodes
                                (g/make-nodes [sender   ConstantPropertyNode
                                               receiver ErrorReceiverNode]
                                  (g/connect sender :a-property receiver :single)))
            _                 (g/mark-defective! sender (g/error-fatal "Bad news, my friend."))
            error-value       (g/node-value receiver :single-output)]
        (are [node label sev e] (and (= node (:_node-id e)) (= label (:_label e)) (= sev (:severity error-value)))
          receiver :single-output :fatal   error-value
          receiver :single        :fatal   (cause error-value)
          sender   :a-property    :fatal   (cause (cause error-value))))))

  (testing "multi-valued input with an error results in a single error out."
    (ts/with-clean-system
      (let [[sender1 sender2 sender3 receiver] (ts/tx-nodes
                                                 (g/make-nodes [sender1 [ConstantPropertyNode :a-property 1]
                                                                sender2 [ConstantPropertyNode :a-property 2]
                                                                sender3 [ConstantPropertyNode :a-property 3]
                                                                receiver ErrorReceiverNode]
                                                   (g/connect sender1 :a-property receiver :multi)
                                                   (g/connect sender2 :a-property receiver :multi)
                                                   (g/connect sender3 :a-property receiver :multi)))
            _                                  (g/mark-defective! sender2 (g/error-fatal "Bad things have happened"))
            error-value                        (g/node-value receiver :multi-output)]
        (are [node label sev e]
          (and (= node (:_node-id e)) (= label (:_label e)) (= sev (:severity error-value)))
          receiver :multi-output :fatal   error-value
          receiver :multi        :fatal   (cause error-value)
          sender2  :a-property   :fatal   (cause (cause error-value)))))))

(g/defnode ListOutput
  (output list-output       g/Any (g/fnk []                  (list 1)))
  (output recycle           g/Any (g/fnk [list-output]       list-output))
  (output inner-list-output g/Any (g/fnk []                  [(list 1)]))
  (output inner-recycle     g/Any (g/fnk [inner-list-output] inner-list-output)))

(g/defnode ListInput
  (input list-input       g/Any)
  (input inner-list-input g/Any))

(g/defnode VecOutput
  (output vec-output       g/Any (g/fnk []                  [1]))
  (output recycle          g/Any (g/fnk [vec-output]        vec-output))
  (output inner-vec-output g/Any (g/fnk []                  (list [1])))
  (output inner-recycle    g/Any (g/fnk [inner-vec-output]  inner-vec-output)))

(g/defnode VecInput
  (input vec-input       g/Any)
  (input inner-vec-input g/Any))

(deftest list-values-are-preserved
  (ts/with-clean-system
    (let [list-type      (type (list 1))
          [output input] (ts/tx-nodes
                           (g/make-nodes [output ListOutput
                                          input  ListInput]
                             (g/connect output :list-output       input :list-input)
                             (g/connect output :inner-list-output input :inner-list-input)))]
      (is (= list-type (type (g/node-value output :recycle))))
      (is (= list-type (type (g/node-value input  :list-input))))
      (is (= list-type (type (first (g/node-value output :inner-recycle)))))
      (is (= list-type (type (first (g/node-value input :inner-list-input))))))))

(deftest vec-values-are-preserved
  (ts/with-clean-system
    (let [vec-type       (type (vector 1))
          [output input] (ts/tx-nodes
                           (g/make-nodes [output VecOutput
                                          input  VecInput]
                             (g/connect output :vec-output       input :vec-input)
                             (g/connect output :inner-vec-output input :inner-vec-input)))]
      (is (= vec-type (type (g/node-value output :recycle))))
      (is (= vec-type (type (g/node-value input  :vec-input))))
      (is (= vec-type (type (first (g/node-value output :inner-recycle)))))
      (is (= vec-type (type (first (g/node-value input :inner-vec-input))))))))

(g/defnode ConstantOutputNode
  (property real-val g/Any (default (list 1)))
  (output val g/Any (g/fnk [real-val] real-val)))

(deftest values-are-not-reconstructed-on-happy-path
  (ts/with-clean-system
    (let [[const input] (ts/tx-nodes
                          (g/make-nodes [const  ConstantOutputNode
                                         input  ListInput]
                            (g/connect const :val input :list-input)))]
      (is (identical? (g/node-value const :val) (g/node-value const :val)))
      (is (identical? (g/node-value const :val) (g/node-value input :list-input))))))
