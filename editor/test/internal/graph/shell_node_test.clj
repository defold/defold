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

(ns internal.graph.shell-node-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [internal.graph :as ig]
            [internal.graph.types :as gt]
            [internal.node :as in]
            [internal.transaction :as it]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll])
  (:import [clojure.lang ExceptionInfo]
           [internal.node NodeImpl]
           [internal.transaction MaterializationTXC]
           [java.util.concurrent CountDownLatch TimeUnit]))

(g/defnode ShellTestNode
  (property identity g/Str :non-materializing)
  (property value g/Int (default 0))
  (input dependency g/Int :cascade-delete)
  (output result g/Int :cached (g/fnk [value dependency] (+ value (or dependency 0)))))

(g/defnode ShellConsumer
  (property value g/Int)
  (property source g/NodeID
            (set (fn [evaluation-context self _old source]
                   (g/set-property self :value (g/node-value source :result evaluation-context))))))

(g/defnode ShellReadCacheNode
  (inherits ShellTestNode)
  ;; The stored value matches the dependency while its source output is blocked.
  (property forwarded-value g/Int :non-materializing
            (value (g/fnk [dependency forwarded-value] (or dependency forwarded-value))))
  (property setter-value g/Str :non-materializing
            (set (fn set-value [_evaluation-context self _old-value _new-value]
                   (g/set-property self :value 5))))
  (output cached-identity g/Str :cached :non-materializing
          (g/fnk [identity] identity))
  (output stored-forwarded-value g/Int :non-materializing
          (g/fnk [^:raw forwarded-value] forwarded-value))
  (output forwarded-value g/Int :cached :non-materializing
          (g/fnk [forwarded-value] forwarded-value)))

(g/defnode ShellFlagTestNode
  (property non-materializing-value g/Int :non-materializing)
  (property unjammable-value g/Int :unjammable (default 2))
  (output non-materializing-output g/Int :non-materializing (g/fnk [non-materializing-value] non-materializing-value))
  (output unjammable-output g/Int :unjammable (g/fnk [unjammable-value] unjammable-value)))

;; Materialization and jamming flags are independent for properties and outputs.
;; Shell initialization and dependency discovery must use :non-materializing.
(deftest shell-materialization-and-jamming-flags-test
  (doseq [[label non-materializing]
          [[:non-materializing-value true]
           [:non-materializing-output true]
           [:unjammable-value false]
           [:unjammable-output false]]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellFlagTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                {:tx-data (g/set-property self :unjammable-value 7)}))))
        (g/with-auto-evaluation-context evaluation-context
          (g/initialize-shell-properties! shell {:non-materializing-value 3} evaluation-context)
          (is (thrown-with-msg? AssertionError #"Shell property must be non-materializing"
                                (g/initialize-shell-properties! shell {:unjammable-value 9} evaluation-context)))
          (is (= (if non-materializing [] [shell])
                 (g/required-shell-node-ids @(:basis-ref evaluation-context) [(g/endpoint shell label)])))
          (is (= (if non-materializing 3 7) (g/node-value shell label evaluation-context)))
          (is (= non-materializing (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) shell)))))
        (g/transact (g/mark-defective shell :jammed))
        (is (= (if non-materializing :jammed 7) (g/node-value shell label)))))))

(g/defnode ShellArgumentNode
  (property observations g/Any :non-materializing)
  (property initial-value g/Int :non-materializing)
  (input fallback-value g/Int)
  (property value g/Int (default 7)
            (value (g/fnk [fallback-value value] (or value fallback-value))))
  (property current-value g/Int :non-materializing
            (value (g/fnk [_this ^:raw initial-value ^:raw value]
                     (if (g/shell-node? _this) initial-value value))))
  (output initial-value g/Int
          (g/fnk [initial-value] initial-value))
  (output value g/Int :non-materializing
          (g/fnk [_this current-value value]
            (if (g/shell-node? _this) current-value value)))
  (input values g/Int :array)
  (output values g/Any :cached :non-materializing
          (g/fnk [_node-id _this current-value initial-value observations ^:raw value ^:try values]
            (swap! observations conj [_node-id (g/shell-node? _this) initial-value value values])
            [current-value (count values)])))

;; Shell evaluation preserves each array slot, including blocked inputs.
;; The count stays cached across materialization. Edits invalidate the consumer.
(deftest non-materializing-output-arguments-test
  (with-clean-system
    (let [[node-id source-id] (g/take-node-ids 2)
          observations (atom [])]
      (g/transact
        [(g/add-node (g/construct-shell ShellArgumentNode {:_node-id node-id :observations observations}
                       (fn materialize-argument-node [_self _evaluation-context] {:tx-data []})))
         (g/add-node (g/construct-shell ShellFlagTestNode {:_node-id source-id :non-materializing-value 5}
                       (fn materialize-source [_self _evaluation-context] {:tx-data []})))
         (g/connect source-id :unjammable-value node-id :fallback-value)])
      (g/with-auto-evaluation-context evaluation-context
        (g/initialize-shell-properties! node-id {:initial-value 7} evaluation-context)
        (let [basis @(:basis-ref evaluation-context)
              value (g/endpoint node-id :value)
              initial-value (g/endpoint node-id :initial-value)]
          ;; The property getter reads the fallback after materialization.
          (is (= [] (g/required-shell-node-ids basis [value])))
          (is (= [node-id source-id] (g/required-shell-node-ids basis [value initial-value])))
          (is (= [node-id source-id] (g/required-shell-node-ids basis [initial-value value]))))
        (is (= [7 0] (g/node-value node-id :values evaluation-context))))
      (is (= [[node-id true nil nil []]] @observations))
      (g/transact [(g/connect source-id :non-materializing-output node-id :values)
                   (g/connect source-id :unjammable-value node-id :values)])
      (g/with-auto-evaluation-context evaluation-context
        (let [basis @(:basis-ref evaluation-context)]
          (is (= 7 (g/node-value node-id :value evaluation-context)))
          (is (= [] (g/required-shell-node-ids basis [(g/endpoint node-id :values)])))
          (is (nil? (g/node-value node-id :values (g/dry-run-evaluation-context evaluation-context))))
          (let [cached (g/node-value node-id :values evaluation-context)]
            (is (= [7 2] cached))
            (is (identical? basis @(:basis-ref evaluation-context)))
            (g/materialize-node! source-id evaluation-context)
            (is (identical? cached (g/node-value node-id :values evaluation-context))))))
      (g/set-property! source-id :non-materializing-value 6)
      (g/with-auto-evaluation-context evaluation-context
        (let [cached (g/node-value node-id :values evaluation-context)]
          (is (= [7 2] cached))
          (is (g/shell-node? (g/node-by-id @(:basis-ref evaluation-context) node-id)))
          (g/materialize-node! node-id evaluation-context)
          (is (identical? cached (g/node-value node-id :values evaluation-context)))))
      (g/transact (g/set-property node-id :value 8))
      (is (= [8 2] (g/node-value node-id :values)))
      (g/transact (g/override node-id))
      (let [[override-node-id] (g/overrides node-id)]
        (g/transact (g/set-property override-node-id :value 10))
        (is (= [10 2] (g/node-value override-node-id :values)))
        (is (= [[node-id true nil nil []]
                [node-id true nil nil [5 nil]]
                [node-id true nil nil [6 2]]
                [node-id false 7 8 [6 2]]
                [override-node-id false 7 10 [6 2]]]
               @observations))))))

;; Loading the receiver preserves its cache and leaves its source a shell.
;; Recomputing through the materialized receiver must give the same value.
(deftest materializing-shell-with-cached-input-test
  (with-clean-system
    (let [[source receiver] (g/take-node-ids 2)
          materialize (fn materialize [_self _evaluation-context] {:tx-data []})]
      (g/transact [(g/add-node (g/construct-shell ShellFlagTestNode {:_node-id source} materialize))
                   (g/add-node (g/construct-shell ShellReadCacheNode {:_node-id receiver :forwarded-value 2} materialize))
                   (g/connect source :unjammable-value receiver :dependency)])
      (is (= 2 (g/node-value receiver :forwarded-value)))
      (g/materialize-node! receiver)
      (is (= 2 (g/node-value receiver :forwarded-value)))
      (is (g/shell-node? (g/node-by-id source)))
      (g/invalidate-outputs! [(g/endpoint receiver :forwarded-value)])
      (is (= 2 (g/node-value receiver :forwarded-value)))
      (is (not (g/shell-node? (g/node-by-id source))))
      (g/set-property! source :unjammable-value 3)
      (is (= 3 (g/node-value receiver :forwarded-value)))
      (is (= 2 (g/node-value receiver :stored-forwarded-value))))))

;; Incoming connections established during shell node materialization should not
;; invalidate dependent cache entries. However, a connection installed before
;; materialization or before replay must be invalidated when replaced. Later
;; edits must follow the new connection.
(deftest materializing-shell-input-invalidation-test
  (doseq [connect-other [:never :before-materialization :before-commit]]
    (with-clean-system
      (let [source (g/make-node! ShellTestNode :value 2)
            other (g/make-node! ShellTestNode :value 9)
            receiver (first (g/take-node-ids 1))

            connect-other!
            (fn connect-other! []
              (g/transact (g/connect other :result receiver :dependency))
              (is (= 9 (g/node-value receiver :forwarded-value))))]
        (g/transact
          (g/add-node
            (g/construct-shell ShellReadCacheNode {:_node-id receiver :forwarded-value 2}
              (fn materialize-receiver [self _evaluation-context]
                {:tx-data (g/connect source :result self :dependency)}))))
        (is (= 2 (g/node-value receiver :forwarded-value)))
        (when (= :before-materialization connect-other)
          (connect-other!))
        (g/with-auto-evaluation-context evaluation-context
          (g/materialize-node! receiver evaluation-context)
          (when (= :before-commit connect-other)
            (connect-other!)))
        (when (= :never connect-other)
          (is (contains? (g/cache) (g/endpoint receiver :forwarded-value))))
        (is (= source (g/node-feeding-into receiver :dependency)))
        (is (= 2 (g/node-value receiver :forwarded-value)))
        (g/set-property! source :value 3)
        (is (= 3 (g/node-value receiver :forwarded-value)))))))

;; Replaying materialization transaction changes from a prerequisite can
;; establish a connection to an input on the shell node that requested it. The
;; shell node's own initialization has not started yet, so the connection
;; must invalidate any value computed before the prerequisite was applied.
(deftest replayed-prerequisite-invalidates-requesting-shell-test
  (with-clean-system
    (let [[parent prerequisite] (g/take-node-ids 2)]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellReadCacheNode {:_node-id parent :forwarded-value 2}
             (fn materialize-parent [self evaluation-context]
               (g/materialize-prerequisites! self #{prerequisite} evaluation-context)
               {:tx-data []})))
         (g/add-node
           (g/construct-shell ShellTestNode {:_node-id prerequisite}
             (fn materialize-prerequisite [self _evaluation-context]
               {:tx-data (g/connect self :result parent :dependency)})))])
      (is (= 2 (g/node-value parent :forwarded-value)))
      (g/with-evaluation-context [producer-evaluation-context (g/make-evaluation-context)]
        (g/materialize-node! prerequisite producer-evaluation-context)
        (g/materialize-node! parent)
        (is (= 0 (g/node-value parent :forwarded-value)))))))

(g/defnode ShellDependencyGroup
  (property caption g/Str (default "group")
            (dynamic tooltip (g/fnk [unused] (str unused))))
  (input values g/Int :array)
  (input unused g/Int)
  (input source-identity g/Str)
  (output values g/Int (g/fnk [values] (reduce + 0 values)))
  (output summary g/Any :cached (g/fnk [caption source-identity values] [caption source-identity values])))

;; Marking a shell defective during loading must invalidate cached consumers,
;; even when the materializer makes no other changes to the shell.
(deftest defective-materialization-invalidates-consumers-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))
          consumer (g/make-node! ShellDependencyGroup)]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellReadCacheNode {:_node-id shell :identity "before"}
             (fn fail-load [self _evaluation-context]
               (let [error (g/->error self nil :fatal nil "Load failed")]
                 {:tx-data (g/mark-defective self ShellReadCacheNode error)}))))
         (g/connect shell :cached-identity consumer :source-identity)])
      (is (= ["group" "before" 0] (g/node-value consumer :summary)))
      (g/materialize-node! shell)
      (is (g/error-fatal? (g/node-value consumer :summary))))))

;; Discovery skips a blocked input, then follows its dependencies when another
;; path requires the source or receiver. The requested endpoint order and
;; downstream caches must not hide a required dependency.
(deftest required-shell-node-ids-test
  (with-clean-system
    (let [[dependency leaf other relay root] (g/take-node-ids 5)

          load-value (fn load-value [self _evaluation-context]
                       {:tx-data (g/set-property self :value 7)})

          endpoint (g/endpoint root :summary)
          summary ["group" "other" 28]]
      (g/transact
        [(g/add-node (g/construct-shell ShellTestNode {:_node-id dependency} load-value))
         (g/add-node (g/construct-shell ShellTestNode {:_node-id leaf} load-value))
         (g/add-node (g/construct-shell ShellReadCacheNode {:_node-id other :identity "other"} load-value))
         (g/add-node (g/construct ShellDependencyGroup {:_node-id relay}))
         (g/add-node (g/construct ShellDependencyGroup {:_node-id root}))
         (g/connect dependency :value leaf :dependency)
         (g/connect other :forwarded-value relay :values)
         (g/connect leaf :result relay :values)
         (g/connect relay :values root :values)
         (g/connect other :value root :unused)
         (g/connect other :cached-identity root :source-identity)])
      (is (nil? (g/node-value other :forwarded-value)))
      (g/transact [(g/set-property other :forwarded-value 14)
                   (g/connect leaf :result other :dependency)])
      (g/cache-output-values! [[endpoint summary]])
      (g/with-auto-evaluation-context evaluation-context
        (let [{:keys [basis-ref]} evaluation-context
              basis @basis-ref
              forwarded-value (g/endpoint other :forwarded-value)
              value (g/endpoint other :value)
              leaf-value (g/endpoint leaf :value)]
          (is (= [] (g/required-shell-node-ids basis [(g/endpoint other :stored-forwarded-value)])))
          (is (= 14 (g/node-value other :stored-forwarded-value evaluation-context)))
          (is (= [] (g/required-shell-node-ids basis [forwarded-value])))
          (is (= [other leaf dependency] (g/required-shell-node-ids basis [forwarded-value value])))
          (is (= [other leaf dependency] (g/required-shell-node-ids basis [value forwarded-value])))
          (is (= [leaf dependency] (g/required-shell-node-ids basis [forwarded-value leaf-value])))
          (is (= [leaf dependency] (g/required-shell-node-ids basis [leaf-value forwarded-value])))
          (is (identical? basis @basis-ref))
          (is (= [leaf dependency] (g/required-shell-node-ids basis [endpoint]))))
        (is (identical? summary (g/node-value root :summary evaluation-context))))
      (g/invalidate-outputs! [endpoint])
      (g/with-auto-evaluation-context evaluation-context
        (let [{:keys [basis-ref]} evaluation-context
              basis @basis-ref]
          (is (= [leaf dependency] (g/required-shell-node-ids basis [endpoint])))
          (is (= [other] (g/required-shell-node-ids basis [(g/endpoint root :_declared-properties)])))
          (is (= 14 (g/node-value other :forwarded-value evaluation-context)))
          (is (identical? basis @basis-ref))
          ;; The first slot forwards 14 while the leaf is a shell. Pulling the
          ;; second slot materializes the leaf and yields the same 14.
          (is (= summary (g/node-value root :summary evaluation-context)))
          (is (not (g/shell-node? (g/node-by-id @basis-ref leaf))))
          (is (= 14
                 (g/node-value leaf :result evaluation-context)
                 (g/node-value other :forwarded-value evaluation-context)))
          (is (= summary (g/node-value root :summary evaluation-context)))
          (is (in/shell-node? (g/node-by-id @basis-ref other)))
          (is (= [] (g/required-shell-node-ids @basis-ref [endpoint]))))))))

;; Overlapping snapshots must share materializations until the last evaluation
;; closes, after which the system must release both copies of the replay data.
(deftest materialization-results-lifetime-test
  (doseq [discard-first [false true]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)
            calls (atom 0)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                (swap! calls inc)
                {:tx-data (g/set-property self :value 7)}))))
        (let [first-context (g/make-evaluation-context)
              second-context (g/make-evaluation-context)
              derived-context (g/dry-run-evaluation-context first-context)]
          (is (= 2 (g/evaluation-context-count)))
          (is (= 7 (g/node-value shell :result first-context)))
          (if discard-first
            (g/close-evaluation-context! derived-context)
            (g/update-system-from-evaluation-context! first-context))
          (g/close-evaluation-context! first-context)
          (is (= 1 (g/evaluation-context-count)))
          (is (contains? @(:shared-materialization-registry-atom @g/*the-system*) shell))
          (is (= 7 (g/node-value shell :result second-context)))
          (is (= 1 @calls))
          (g/update-system-from-evaluation-context! second-context)
          (is (zero? (g/evaluation-context-count)))
          (is (= {} (:materialization-results @g/*the-system*)))
          (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))
          (is (= 7 (g/node-value shell :result)))
          (is (= 1 @calls)))))))

;; Nested retention scopes must preserve replay data across closed evaluations
;; and release it on either normal or exceptional exit.
(deftest evaluation-contexts-open-lifetime-test
  (doseq [commit [false true]
          fail [false true]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)
            calls (atom 0)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                (swap! calls inc)
                {:tx-data (g/set-property self :value 7)}))))
        (let [basis (g/now)

              run-scope!
              (fn run-scope! []
                (g/with-evaluation-contexts-open
                  (is (= 1 (g/evaluation-context-count)))
                  (g/with-evaluation-contexts-open
                    (is (= 2 (g/evaluation-context-count)))
                    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
                      (is (= 7 (g/node-value shell :result evaluation-context)))
                      (when commit
                        (g/update-system-from-evaluation-context! evaluation-context))))
                  (is (= 1 (g/evaluation-context-count)))
                  (is (= commit (contains? (:materialization-results @g/*the-system*) shell)))
                  (is (contains? @(:shared-materialization-registry-atom @g/*the-system*) shell))
                  (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:basis basis})]
                    (is (= 7 (g/node-value shell :result evaluation-context))))
                  (is (= 1 @calls))
                  (when fail
                    (throw (ex-info "Expected scope failure" {})))
                  ::scope-result))]

          (if-not fail
            (is (= ::scope-result (run-scope!)))
            (is (thrown-with-msg? ExceptionInfo #"Expected scope failure"
                                  (run-scope!)))))
        (is (zero? (g/evaluation-context-count)))
        (is (= {} (:materialization-results @g/*the-system*)))
        (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))
        (is (= (not commit) (in/shell-node? (g/node-by-id shell))))))))

;; A retention scope belonging to a replaced system must not decrement the
;; replacement system's count when the scope exits.
(deftest evaluation-contexts-open-replaced-system-test
  (with-clean-system
    (g/with-evaluation-context
      [evaluation-context
       (g/with-evaluation-contexts-open
         (reset! g/*the-system* (g/clone-system))
         (g/make-evaluation-context))]
      (is (= 1 (g/evaluation-context-count)))
      (is (some? @(:basis-ref evaluation-context))))
    (is (zero? (g/evaluation-context-count)))))

;; Completing the last evaluation must publish its count and released replay
;; data together, without changing the count in earlier system snapshots.
(deftest evaluation-context-completion-is-atomic-test
  (doseq [commit [false true]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                {:tx-data (g/set-property self :value 7)}))))
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (is (= 7 (g/node-value shell :result evaluation-context)))
          (let [snapshot @g/*the-system*
                published-systems (atom [])]
            (add-watch g/*the-system* ::completion
                       (fn record-system [_ _ _ system]
                         (swap! published-systems conj system)))
            (try
              (if commit
                (g/update-system-from-evaluation-context! evaluation-context)
                (g/close-evaluation-context! evaluation-context))
              (finally
                (remove-watch g/*the-system* ::completion)))
            (is (= 1 (:evaluation-context-count snapshot)))
            (is (integer? (:evaluation-context-count snapshot)))
            (is (= 1 (count @published-systems)))
            (let [system (first @published-systems)]
              (is (zero? (:evaluation-context-count system)))
              (is (= {} (:materialization-results system)))
              (is (= {} @(:shared-materialization-registry-atom system))))
            (is (= (not commit) (in/shell-node? (g/node-by-id shell)))))
          (g/close-evaluation-context! evaluation-context)
          (is (zero? (g/evaluation-context-count))))))))

;; Concurrent registration and discards must retain shared materializations
;; through a system-thread commit until the final evaluation finishes.
(deftest concurrent-evaluation-context-lifetimes-test
  (with-clean-system
    (let [[shell] (g/take-node-ids 1)
          ordinary (g/make-node! ShellTestNode :value 11)
          worker-count 8
          start (promise)
          ready (CountDownLatch. worker-count)
          release (promise)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value 7)}))))
      (g/with-evaluation-context [materializing-context (g/make-evaluation-context)]
        (is (= 7 (g/node-value shell :result materializing-context)))
        (let [workers (mapv (fn [_]
                              (future
                                (when (= ::timeout (deref start 10000 ::timeout))
                                  (throw (ex-info "Timed out starting evaluations." {})))
                                (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
                                  (let [result (g/node-value ordinary :result evaluation-context)]
                                    (.countDown ready)
                                    (when (= ::timeout (deref release 10000 ::timeout))
                                      (throw (ex-info "Timed out finishing evaluations." {})))
                                    result))))
                            (range worker-count))]
          (try
            (deliver start true)
            (is (.await ready 10 TimeUnit/SECONDS))
            (is (= (inc worker-count) (g/evaluation-context-count)))
            (g/update-system-from-evaluation-context! materializing-context)
            (is (= worker-count (g/evaluation-context-count)))
            (is (contains? (:materialization-results @g/*the-system*) shell))
            (is (contains? @(:shared-materialization-registry-atom @g/*the-system*) shell))
            (deliver release true)
            (is (coll/every? #(= 11 %)
                             (mapv #(deref % 10000 ::timeout) workers)))
            (is (zero? (g/evaluation-context-count)))
            (is (= {} (:materialization-results @g/*the-system*)))
            (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))
            (finally
              (deliver start true)
              (deliver release true)
              (doseq [worker workers]
                (future-cancel worker)))))))))

;; Failed evaluations and binding initializers must release their snapshots
;; without publishing partially evaluated graph changes.
(deftest evaluation-context-exception-cleanup-test
  (with-clean-system
    (let [[shell] (g/take-node-ids 1)
          fail! (fn fail-evaluation! [evaluation-context]
                  (g/materialize-node! shell evaluation-context)
                  (throw (ex-info "Evaluation failed" {})))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value 7)}))))
      (is (thrown-with-msg? ExceptionInfo #"Evaluation failed"
                            (g/with-auto-evaluation-context evaluation-context
                              (fail! evaluation-context))))
      (is (zero? (g/evaluation-context-count)))
      (is (in/shell-node? (g/node-by-id shell)))
      (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))
      (is (thrown-with-msg? ExceptionInfo #"Evaluation failed"
                            (g/let-ec [_ (fail! evaluation-context)]
                              :unreachable)))
      (is (zero? (g/evaluation-context-count)))
      (is (in/shell-node? (g/node-by-id shell)))
      (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))
      (is (thrown? AssertionError (g/make-evaluation-context {:cache (g/cache)})))
      (is (zero? (g/evaluation-context-count))))))

;; Evaluation handoffs must convey the originating system binding so completion
;; updates its count without affecting a different system bound by the caller.
(deftest evaluation-context-system-binding-test
  (doseq [complete! [g/update-system-from-evaluation-context! g/close-evaluation-context!]]
    (with-clean-system
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [complete-evaluation-context! (bound-fn complete-evaluation-context! []
                                             (complete! evaluation-context))]
          (with-clean-system
            (g/with-evaluation-context [other-evaluation-context (g/make-evaluation-context)]
              @(future (complete-evaluation-context!))
              (is (= 1 (g/evaluation-context-count)))
              (is (some? @(:basis-ref other-evaluation-context))))))
        (is (nil? @(:basis-ref evaluation-context)))
        (is (zero? (g/evaluation-context-count)))))))

;; Closing a fake evaluation before system initialization must leave the system
;; unset, including when the evaluation fails.
(deftest fake-evaluation-context-cleanup-test
  (binding [g/*the-system* (atom nil)]
    (let [basis-ref (g/with-auto-or-fake-evaluation-context evaluation-context
                      (:basis-ref evaluation-context))]
      (is (nil? @basis-ref))
      (is (nil? @g/*the-system*)))
    (is (thrown-with-msg? ExceptionInfo #"Expected evaluation failure"
                          (g/with-auto-or-fake-evaluation-context _evaluation-context
                            (throw (ex-info "Expected evaluation failure" {})))))
    (is (nil? @g/*the-system*))))

;; Replacing a system while evaluations remain open must isolate both the
;; replacement's counter and graph from late commits or discards.
(deftest evaluation-context-replaced-system-test
  (doseq [complete! [g/update-system-from-evaluation-context! g/close-evaluation-context!]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                {:tx-data (g/set-property self :value 7)}))))
        (g/with-evaluation-context [old-context (g/make-evaluation-context)]
          (is (= 7 (g/node-value shell :result old-context)))
          (reset! g/*the-system* (g/clone-system))
          (g/with-evaluation-context [new-context (g/make-evaluation-context)]
            (complete! old-context)
            (is (nil? @(:basis-ref old-context)))
            (is (= 1 (g/evaluation-context-count)))
            (is (in/shell-node? (g/node-by-id shell)))
            (is (some? @(:basis-ref new-context)))))
        (is (zero? (g/evaluation-context-count)))))))

;; Materializations performed by transaction-local setters must not remain in
;; the shared registry after a transaction fails or is only a dry run.
(deftest discarded-transaction-releases-materializations-test
  (doseq [fail [false true]]
    (with-clean-system
      (let [[shell] (g/take-node-ids 1)
            consumer (g/make-node! ShellConsumer)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                {:tx-data (g/set-property self :value 7)}))))
        (if-not fail
          (g/transact {:dry-run true} (g/set-property consumer :source shell))
          (is (thrown? ExceptionInfo
                       (g/transact
                         [(g/set-property consumer :source shell)
                          (g/expand nil (fn fail-transaction []
                                          (throw (ex-info "Expected transaction failure" {}))))]))))
        (is (in/shell-node? (g/node-by-id shell)))
        (is (zero? (g/evaluation-context-count)))
        (is (= {} (:materialization-results @g/*the-system*)))
        (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))))))

;; The manual transaction path used by load_project.clj must release replay
;; data as part of committing, even when no evaluation scope is open.
(deftest manually-committed-transaction-releases-materializations-test
  (with-clean-system
    (let [[shell] (g/take-node-ids 1)
          consumer (g/make-node! ShellConsumer)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value 7)}))))
      (let [transaction-context (g/make-transaction-context {})
            tx-result (it/transact* transaction-context nil
                                    [(g/set-property consumer :source shell)])]
        (is (zero? (g/evaluation-context-count)))
        (is (contains? @(:shared-materialization-registry-atom @g/*the-system*) shell))
        (g/commit-tx-result! tx-result {} (:basis transaction-context))
        (is (= 7 (g/raw-property-value (g/now) consumer :value)))
        (is (not (in/shell-node? (g/node-by-id shell))))
        (is (zero? (g/evaluation-context-count)))
        (is (= {} (:materialization-results @g/*the-system*)))
        (is (= {} @(:shared-materialization-registry-atom @g/*the-system*)))))))

;; Shell reads remain local until committed, invalidate cached outputs, survive
;; undo and can be replayed together with a subsequent materialization.
(deftest initialize-shell-properties-test
  (doseq [replay [false true]
          materialize-before-commit [false true]]
    (with-clean-system
      (let [node-id (first (g/take-node-ids 1))
            other (g/make-node! ShellTestNode)
            calls (atom 0)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellReadCacheNode {:_node-id node-id}
              (fn materialize-fn [self evaluation-context]
                (swap! calls inc)
                (is (= "read" (g/node-value self :identity evaluation-context)))
                {:tx-data (g/set-property self :value 7)}))))
        (g/reset-undo! :undo/global)
        (is (nil? (g/node-value node-id :cached-identity)))
        (let [initial-basis (g/now)
              evaluation-context (g/make-evaluation-context)]
          (g/initialize-shell-properties! node-id {:identity "read"} evaluation-context)
          (is (= "read" (g/node-value node-id :cached-identity evaluation-context)))
          (is (nil? (g/raw-property-value initial-basis node-id :identity)))
          (is (nil? (g/node-value node-id :cached-identity)))
          (is (zero? @calls))
          (doseq [properties [{:identity "overwrite"} {:value 8} {:setter-value "setter"} {:unknown 1}]]
            (is (thrown? AssertionError
                         (g/initialize-shell-properties! node-id properties evaluation-context))))
          (when materialize-before-commit
            (g/materialize-node! node-id evaluation-context))
          (when replay
            (g/set-property! other :value 1))
          (g/update-system-from-evaluation-context! evaluation-context))
        (is (= (not materialize-before-commit) (in/shell-node? (g/node-by-id (g/now) node-id))))
        (is (= "read" (g/node-value node-id :cached-identity)))
        (when-not replay
          (g/set-property! other :value 1))
        (g/undo! :undo/global)
        (is (= "read" (g/node-value node-id :identity)))
        (is (= 7 (g/node-value node-id :result)))
        (is (= 1 @calls))))))

;; Pending shell reads must not overwrite a node that was edited, replaced or
;; deleted after the reading evaluation-context was created.
(deftest initialize-shell-properties-rejects-stale-shell-test
  (doseq [change [:edit :replace :delete]]
    (with-clean-system
      (let [node-id (first (g/take-node-ids 1))
            materialize-fn (fn materialize-fn [self _evaluation-context]
                             {:tx-data (g/set-property self :value 7)})]
        (g/transact (g/add-node (g/construct-shell ShellReadCacheNode {:_node-id node-id} materialize-fn)))
        (let [evaluation-context (g/make-evaluation-context)]
          (g/initialize-shell-properties! node-id {:identity "obsolete"} evaluation-context)
          (is (= "obsolete" (g/node-value node-id :cached-identity evaluation-context)))
          (case change
            :edit (g/set-property! node-id :identity "current")
            :replace (g/transact (g/add-node (g/construct-shell ShellReadCacheNode {:_node-id node-id :identity "current"} materialize-fn)))
            :delete (g/transact (g/delete-node node-id)))
          (g/update-system-from-evaluation-context! evaluation-context))
        (if (= :delete change)
          (is (nil? (g/node-by-id (g/now) node-id)))
          (is (= "current" (g/node-value node-id :cached-identity))))))))

;; Committing against the original basis must reuse evaluated nodes and update
;; the transaction revision, cached values, and downstream invalidations.
(deftest evaluation-context-direct-commit-test
  (doseq [custom-evaluation-context [false true]]
    (with-clean-system
      (let [consumer (g/make-node! ShellTestNode :value 3)
            [shell child] (g/take-node-ids 2)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-fn [self _evaluation-context]
                {:tx-data [(g/set-property self :value 7)
                           (g/add-node (g/construct ShellTestNode :_node-id child :value 5))
                           (g/connect child :result self :dependency)
                           (g/connect self :result consumer :dependency)]}))))
        (is (= 3 (g/node-value consumer :result)))
        (let [initial-basis (g/now)
              evaluation-context (if custom-evaluation-context
                                   (g/make-evaluation-context {:basis initial-basis})
                                   (g/make-evaluation-context))
              initial-invalidate-counters (g/invalidate-counters)]
          (is (= 12 (g/node-value shell :result evaluation-context)))
          (is (identical? initial-basis (g/now)))
          (let [evaluated-basis @(:basis-ref evaluation-context)]
            (g/update-system-from-evaluation-context! evaluation-context)
            (doseq [node-id [shell child]]
              (is (identical? (g/node-by-id evaluated-basis node-id)
                              (g/node-by-id (g/now) node-id)))))
          (is (= (inc (long (gt/tx-id initial-basis))) (gt/tx-id (g/now))))
          (is (= 12 (get (g/cache) (gt/endpoint shell :result))))
          (is (.contains (g/invalidate-counters) child))
          (is (not (contains? (g/cache) (gt/endpoint consumer :result))))
          (is (g/endpoint-invalidated-since? (gt/endpoint consumer :result)
                                             initial-invalidate-counters
                                             (g/invalidate-counters)))
          (is (= 15 (g/node-value consumer :result))))))))

;; Successive materializations must retain only live added nodes in the
;; invalidation counters, including nodes deleted and recreated before commit,
;; both when committing directly and when replaying into a changed system.
(deftest materialization-additions-track-node-lifetimes-test
  (doseq [custom-evaluation-context [false true]
          replay [false true]
          child-action [:keep :delete :recreate]]
    (with-clean-system
      (let [[first-shell second-shell first-child second-child] (g/take-node-ids 4)
            other (g/make-node! ShellTestNode)]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id first-shell}
               (fn materialize-first [_self _evaluation-context]
                 {:tx-data (g/add-node (g/construct ShellTestNode :_node-id first-child :value 5))})))
           (g/add-node
             (g/construct-shell ShellTestNode {:_node-id second-shell}
               (fn materialize-second [self _evaluation-context]
                 {:tx-data [(g/set-property self :value 7)
                            (g/add-node (g/construct ShellTestNode :_node-id second-child :value 7))
                            (when (not= :keep child-action)
                              (g/delete-node second-child))
                            (when (= :recreate child-action)
                              (g/add-node (g/construct ShellTestNode :_node-id second-child :value 11)))]})))])
        (let [evaluation-context (if custom-evaluation-context
                                   (g/make-evaluation-context {:basis (g/now)})
                                   (g/make-evaluation-context))]
          (g/materialize-node! first-shell evaluation-context)
          (g/materialize-node! second-shell evaluation-context)
          (when replay
            ;; Modify something in the system so that the update can't simply
            ;; replace the system basis with the updated basis from the
            ;; evaluation-context.
            (g/set-property! other :value 1))
          (g/update-system-from-evaluation-context! evaluation-context))
        (is (.contains (g/invalidate-counters) first-child))
        (is (= 5 (g/node-value first-child :result)))
        (is (= (not= :delete child-action)
               (.contains (g/invalidate-counters) second-child)))
        (case child-action
          :keep (is (= 7 (g/node-value second-child :result)))
          :delete (is (nil? (g/node-by-id second-child)))
          :recreate (is (= 11 (g/node-value second-child :result))))))))

;; Successive materializations can replace connections and delete obsolete
;; overrides. Committing must clean up every deleted node's cache and user data.
(deftest materialization-deletions-clean-up-system-test
  (doseq [custom-evaluation-context [false true]]
    (with-clean-system
      (let [source (g/make-node! ShellTestNode :value 7)
            targets [(g/make-node! ShellTestNode) (g/make-node! ShellTestNode)]
            shells (vec (g/take-node-ids 2))]
        (doseq [target targets]
          (g/transact (g/connect source :result target :dependency))
          (g/transact (g/override target {})))
        (g/transact
          (mapv (fn [shell target]
                  (g/add-node
                    (g/construct-shell ShellTestNode {:_node-id shell}
                      (fn materialize-fn [self _evaluation-context]
                        {:tx-data [(g/set-property self :value 11)
                                   (g/connect self :result target :dependency)]}))))
                shells targets))
        (g/user-data! source :marker :retained)
        (let [obsolete-overrides (g/overrides source)]
          (is (= 2 (count obsolete-overrides)))
          (doseq [overridden obsolete-overrides]
            (is (= 7 (g/node-value overridden :result)))
            (g/user-data! overridden :marker :obsolete))
          (let [initial-basis (g/now)
                evaluation-context (if custom-evaluation-context
                                     (g/make-evaluation-context {:basis initial-basis})
                                     (g/make-evaluation-context))]
            (doseq [shell shells]
              (g/materialize-node! shell evaluation-context))
            (is (identical? initial-basis (g/now)))
            (g/update-system-from-evaluation-context! evaluation-context)
            (doseq [overridden obsolete-overrides]
              (is (nil? (g/node-by-id (g/now) overridden)))
              (is (nil? (g/user-data overridden :marker)))
              (is (not (contains? (g/cache) (gt/endpoint overridden :result)))))
            (is (= :retained (g/user-data source :marker)))
            (is (= 7 (g/node-value source :result)))
            (is (= [11 11] (mapv #(g/node-value % :result) targets)))))))))

;; Output invalidations discard stale cache entries without rejecting compatible
;; materializations. Full invalidation still rejects the entire contribution.
(deftest evaluation-context-commit-filters-invalidations-test
  (doseq [invalidation [:output :full]]
    (with-clean-system
      (let [shell (first (g/take-node-ids 1))]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-fn [self _evaluation-context]
                {:tx-data (g/set-property self :value 7)}))))
        (let [evaluation-context (g/make-evaluation-context)]
          (is (= 7 (g/node-value shell :result evaluation-context)))
          (case invalidation
            :output (do
                      (g/invalidate-outputs! [(gt/endpoint shell :result)])
                      (is (identical? (:initial-basis evaluation-context) (g/now))))
            :full (g/transact {:full-invalidation true} (g/invalidate-output shell :result)))
          (g/update-system-from-evaluation-context! evaluation-context)
          (is (nil? @(:basis-ref evaluation-context)))
          (is (= (= :full invalidation) (in/shell-node? (g/node-by-id (g/now) shell))))
          (is (not (contains? (g/cache) (gt/endpoint shell :result)))))))))

;; Failure after node tracking changes must restore the evaluation-context,
;; preserving user data and node lifetimes after a successful retry.
(deftest failed-materialization-restores-deletion-tracking-test
  (with-clean-system
    (let [[shell child failed-child] (g/take-node-ids 3)
          fail (atom true)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-fn [self _evaluation-context]
              {:tx-data [(when @fail
                           (g/add-node (g/construct ShellTestNode :_node-id failed-child)))
                         (g/add-node (g/construct ShellTestNode :_node-id child :value 5))
                         (if @fail
                           (g/delete-node child)
                           (g/set-property self :value 7))]}))))
      (let [{:keys [nodes-deleted-atom] :as evaluation-context} (g/make-evaluation-context)
            initial-nodes-deleted @nodes-deleted-atom]
        ;; Atom watches run after the change. Remove this watch before throwing
        ;; so rollback and the subsequent retry can complete normally.
        (add-watch nodes-deleted-atom ::fail-after-deletion
                   (fn fail-after-deletion [watch-key watched-atom _old-nodes-deleted nodes-deleted]
                     (when (contains? nodes-deleted child)
                       (remove-watch watched-atom watch-key)
                       (throw (ex-info "materialization failed" {})))))
        (try
          (is (thrown-with-msg? ExceptionInfo #"materialization failed"
                                (g/materialize-node! shell evaluation-context)))
          (is (identical? initial-nodes-deleted @nodes-deleted-atom))
          (reset! fail false)
          (is (= 7 (g/node-value shell :result evaluation-context)))
          (g/user-data! child :marker :retained)
          (g/update-system-from-evaluation-context! evaluation-context)
          (is (.contains (g/invalidate-counters) child))
          (is (not (.contains (g/invalidate-counters) failed-child)))
          (is (= :retained (g/user-data child :marker)))
          (is (= 5 (g/node-value child :result)))
          (finally
            (remove-watch nodes-deleted-atom ::fail-after-deletion)))))))

;; Identity and override metadata remain readable without materializing a shell.
(deftest deferred-materialization-test
  (with-clean-system
    (let [[node-id child-id] (g/take-node-ids 2)
          calls (atom 0)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id node-id
             :identity "shell"}
            (fn materialize-test-shell [self _evaluation-context]
              (swap! calls inc)
              {:tx-data [(g/set-property self :value 7)
                         (g/add-node (g/construct ShellTestNode :_node-id child-id :value 5))
                         (g/connect child-id :result self :dependency)]}))))
      (let [evaluation-context (g/make-evaluation-context)
            shell (g/node-by-id @(:basis-ref evaluation-context) node-id)]
        (is (= "shell" (g/node-value node-id :identity evaluation-context)))
        (is (= []
               (g/required-shell-node-ids @(:basis-ref evaluation-context)
                                          [(g/endpoint node-id :_overridden-properties)])))
        (is (= {} (g/node-value node-id :_overridden-properties evaluation-context)))
        (is (zero? @calls))
        (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) node-id)))
        (is (thrown? ExceptionInfo (gt/get-property shell @(:basis-ref evaluation-context) :value)))
        (is (thrown? ExceptionInfo (g/own-property-values @(:basis-ref evaluation-context) shell)))
        (is (= 12 (g/node-value node-id :result evaluation-context)))
        (is (= 12 (g/node-value node-id :result evaluation-context)))
        (is (= 1 @calls))
        (is (in/shell-node? (g/node-by-id (g/now) node-id)))
        (is (nil? (g/node-by-id (g/now) child-id)))
        (is (instance? NodeImpl (g/node-by-id @(:basis-ref evaluation-context) node-id)))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (not (in/shell-node? (g/node-by-id (g/now) node-id))))
        (is (= 12 (g/node-value node-id :result)))
        (is (thrown-with-msg? AssertionError #"Evaluation context is closed"
                              (g/update-system-from-evaluation-context! evaluation-context)))
        (is (= 1 @calls))))))

(deftest shell-property-access-uses-supplied-basis-test
  (with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell
            ShellTestNode
            {:_node-id node-id
             :identity "shell"}
            (fn materialize-fn [self _evaluation-context]
              {:tx-data [(g/set-property self :identity "materialized")
                         (g/set-property self :value 7)]}))))
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [initial-basis @(:basis-ref evaluation-context)
              shell (g/node-by-id initial-basis node-id)]
          (is (= 7 (g/node-value node-id :result evaluation-context)))
          (let [materialized-basis @(:basis-ref evaluation-context)
                materialized-node (g/node-by-id materialized-basis node-id)]
            (doseq [node [shell materialized-node]]
              (testing "Property reads use the materialized node in the supplied basis."
                (is (= "materialized" (gt/get-property node materialized-basis :identity)))
                (is (= 7 (gt/get-property node materialized-basis :value)))
                (is (= {:identity "materialized" :value 7}
                       (g/own-property-values materialized-basis node)))))
            (testing "A stale shell delegates mutations to the resolved NodeImpl."
              (is (instance? NodeImpl (gt/set-property shell materialized-basis :value 8))))
            (testing "The shell retains its guards in the original basis."
              (is (= "shell" (gt/get-property shell initial-basis :identity)))
              (is (thrown? ExceptionInfo (gt/get-property shell initial-basis :value)))
              (is (thrown? ExceptionInfo (gt/set-property shell initial-basis :value 8)))
              (is (thrown? ExceptionInfo (g/own-property-values initial-basis shell))))))))))

(deftest materialization-in-property-setter-test
  (with-clean-system
    (let [[source-id consumer-id] (g/take-node-ids 2)

          materialize-fn
          (fn materialize-fn [self _evaluation-context]
            {:tx-data (g/set-property self :value 42)})]

      (g/transact
        (concat
          (g/add-node (g/construct-shell ShellTestNode {:_node-id source-id} materialize-fn))
          (g/add-node (g/construct ShellConsumer :_node-id consumer-id))))
      (g/transact
        (g/set-property consumer-id :source source-id))
      (is (= 42 (g/node-value consumer-id :value)))
      (is (= 42 (g/node-value source-id :result)))
      (is (not (in/shell-node? (g/node-by-id (g/now) source-id)))))))

(deftest nested-materialization-test
  (with-clean-system
    (let [[parent child unrelated] (g/take-node-ids 3)
          materialized-node-ids (atom [])

          materialize-fn
          (fn materialize-fn [self _evaluation-context]
            (swap! materialized-node-ids conj self)
            {:tx-data (g/set-property self :value 10)})]

      (g/transact
        (concat
          (g/add-node (g/construct-shell ShellTestNode {:_node-id parent} materialize-fn))
          (g/add-node (g/construct-shell ShellTestNode {:_node-id child} materialize-fn))
          (g/add-node (g/construct-shell ShellTestNode {:_node-id unrelated} materialize-fn))
          (g/connect child :result parent :dependency)))
      (is (= 20 (g/node-value parent :result)))
      (is (= [parent child] @materialized-node-ids))
      (is (in/shell-node? (g/node-by-id (g/now) unrelated))))))

;; Verifies rollback and retry of materialized properties, including
;; non-undoable state that must remain isolated until the materialization
;; succeeds.
(deftest failed-materialization-can-be-retried-test
  (with-clean-system
    (let [node-id (first (g/take-node-ids 1))
          fail (atom true)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id node-id}
            (fn materialize-fn [self _evaluation-context]
              {:tx-data [(g/non-undoable (g/set-property self :identity "materialized"))
                         (g/set-property self :value 9)
                         (g/callback #(when @fail (throw (ex-info "materialization failed" {}))))]}))))
      (let [{:keys [basis-ref changes-atom materialization-results-atom invalidated-endpoints-atom] :as evaluation-context} (g/make-evaluation-context)
            initial-basis @basis-ref
            initial-materialization-results @materialization-results-atom]
        (is (thrown-with-msg? ExceptionInfo #"materialization failed" (g/node-value node-id :result evaluation-context)))
        (is (identical? initial-basis @basis-ref))
        (is (identical? initial-materialization-results @materialization-results-atom))
        (is (coll/empty? @changes-atom))
        (is (coll/empty? @invalidated-endpoints-atom))
        (is (in/shell-node? (g/node-by-id @basis-ref node-id)))
        (is (nil? (g/node-value node-id :identity evaluation-context)))
        (is (nil? (g/node-value node-id :identity)))
        (reset! fail false)
        (is (= 9 (g/node-value node-id :result evaluation-context)))
        (is (= "materialized" (g/node-value node-id :identity evaluation-context)))
        (is (nil? (g/node-value node-id :identity)))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (= "materialized" (g/node-value node-id :identity)))))))

;; Failure after cache eviction must restore the evaluation-context's cache
;; alongside its basis, allowing subsequent reads to reuse cached values.
(deftest failed-materialization-restores-evaluation-context-cache-test
  (with-clean-system
    (let [cached-node (g/make-node! ShellTestNode :value 7)
          source (g/make-node! ShellTestNode :value 4)
          shell (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-fn [_self _evaluation-context]
              {:tx-data (g/connect source :result cached-node :dependency)}))))
      (is (= 7 (g/node-value cached-node :result)))
      (let [trace (atom nil)
            {:keys [cache-atom] :as evaluation-context} (g/make-evaluation-context {:tracer (g/make-tree-tracer trace)})
            initial-cache @cache-atom
            cached-endpoint (gt/endpoint cached-node :result)]
        ;; Fail only after the real transaction evicts the retained entry.
        (add-watch cache-atom ::fail-after-cache-eviction
                   (fn fail-after-cache-eviction [watch-key watched-atom old-cache new-cache]
                     (when (and (contains? old-cache cached-endpoint)
                                (not (contains? new-cache cached-endpoint)))
                       (remove-watch watched-atom watch-key)
                       (throw (ex-info "materialization failed" {})))))
        (try
          (is (thrown-with-msg? ExceptionInfo #"materialization failed"
                                (g/materialize-node! shell evaluation-context)))
          (is (identical? initial-cache @cache-atom))
          (reset! trace nil)
          (is (= 7 (g/node-value cached-node :result evaluation-context)))
          (is (= :cache (:output-type @trace)))
          (is (= 7 (g/node-value cached-node :result)))
          (finally
            (remove-watch cache-atom ::fail-after-cache-eviction)
            (g/close-evaluation-context! evaluation-context)))))))

(deftest materialization-replays-non-undoable-changes-test
  (with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id node-id}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/non-undoable (g/set-property self :value 13))}))))
      (is (= 13 (g/node-value node-id :result)))
      (is (= 13 (g/raw-property-value (g/now) node-id :value))))))

(deftest stale-materialization-does-not-resurrect-deleted-nodes-test
  (with-clean-system
    (let [node-id (first (g/take-node-ids 1))

          materialize-fn
          (fn materialize-fn [self _evaluation-context]
            {:tx-data (g/set-property self :value 1)})]

      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id node-id} materialize-fn)))
      (let [evaluation-context (g/make-evaluation-context)]
        (is (= 1 (g/node-value node-id :result evaluation-context)))
        (g/transact (g/delete-node node-id))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (nil? (g/node-by-id (g/now) node-id)))))))

;; A retained basis-ref observes successive materializations through derived
;; evaluation-contexts and is cleared on commit. Dereferenced bases remain
;; immutable snapshots.
(deftest retained-evaluation-context-basis-ref-test
  (doseq [custom-evaluation-context [false true]]
    (with-clean-system
      (let [[a b] (g/take-node-ids 2)
            materialize-fn (fn materialize-fn [self _evaluation-context] {:tx-data (g/set-property self :value 17)})]
        (g/transact
          [(g/add-node (g/construct-shell ShellTestNode {:_node-id a} materialize-fn))
           (g/add-node (g/construct-shell ShellTestNode {:_node-id b} materialize-fn))])
        (let [{:keys [basis-ref] :as evaluation-context} (if custom-evaluation-context
                                                           (g/make-evaluation-context {:no-local-temp true})
                                                           (g/make-evaluation-context))
              initial-basis @basis-ref
              derived-evaluation-context (g/pruned-evaluation-context evaluation-context (constantly true))]
          (g/with-evaluation-context [independent-evaluation-context (g/make-evaluation-context)]
            (is (identical? basis-ref (:basis-ref derived-evaluation-context)))
            (is (= 17 (g/node-value a :result derived-evaluation-context)))
            (is (= 17 (g/raw-property-value @basis-ref a :value)))
            (let [first-materialized-basis @basis-ref]
              (is (= 17 (g/node-value b :result evaluation-context)))
              (is (= 17 (g/raw-property-value @basis-ref b :value)))
              (is (in/shell-node? (g/node-by-id first-materialized-basis b))))
            (is (in/shell-node? (g/node-by-id initial-basis a)))
            (is (identical? initial-basis @(:basis-ref independent-evaluation-context)))
            (g/update-system-from-evaluation-context! derived-evaluation-context)
            (is (nil? @basis-ref))
            (is (identical? initial-basis @(:basis-ref independent-evaluation-context)))
            (is (= 17 (g/node-value a :result)))
            (is (= 17 (g/node-value b :result)))))))))

;; Committing a derived evaluation-context closes every evaluation-context
;; sharing its mutable state.
(deftest committed-evaluation-context-is-closed-test
  (with-clean-system
    (let [[a b] (g/take-node-ids 2)
          materialize-fn (fn materialize-fn [self _evaluation-context] {:tx-data (g/set-property self :value 17)})]
      (g/transact
        (concat
          (g/add-node (g/construct-shell ShellTestNode {:_node-id a} materialize-fn))
          (g/add-node (g/construct-shell ShellTestNode {:_node-id b} materialize-fn))))
      (let [evaluation-context (g/make-evaluation-context)
            derived-evaluation-context (assoc evaluation-context :tracer nil)
            initial-basis @(:basis-ref evaluation-context)]
        (is (g/evaluation-context? evaluation-context))
        (is (not (contains? evaluation-context :basis)))
        (is (= 17 (g/node-value a :result derived-evaluation-context)))
        (is (identical? initial-basis (:initial-basis evaluation-context)))
        (is (not (identical? initial-basis @(:basis-ref evaluation-context))))
        (is (identical? @(:basis-ref evaluation-context) @(:basis-ref derived-evaluation-context)))
        (g/update-system-from-evaluation-context! derived-evaluation-context)
        (doseq [evaluation-context [evaluation-context derived-evaluation-context]]
          (is (nil? @(:basis-ref evaluation-context)))
          (is (thrown-with-msg? AssertionError #"Evaluation context is closed"
                                (g/node-value b :result evaluation-context)))
          (is (thrown-with-msg? AssertionError #"Evaluation context is closed"
                                (g/maybe-node-value b :result evaluation-context)))
          (is (thrown-with-msg? AssertionError #"Evaluation context is closed"
                                (g/materialize-node! b evaluation-context)))
          (is (thrown-with-msg? AssertionError #"Evaluation context is closed"
                                (g/update-system-from-evaluation-context! evaluation-context))))
        (is (in/shell-node? (g/node-by-id (g/now) b)))
        (g/with-auto-evaluation-context fresh-evaluation-context
          (is (= 17 (g/node-value b :result fresh-evaluation-context))))))))

(g/defnode SharedMaterializationState
  (property values g/Any (default {})))

(deftest restore-overridden-properties-preserves-evaluation-context-test
  (with-clean-system
    (with-redefs [g/node-key (fn [node-id evaluation-context]
                               (g/node-value node-id :identity evaluation-context))]
      (let [source (g/make-node! ShellTestNode :identity "source")]
        (g/transact (g/override source))
        (let [override-node-id (first (g/overrides source))]
          (g/transact (g/set-property override-node-id :value 7))
          (let [collected-properties (g/collect-overridden-properties override-node-id)]
            (g/transact (g/set-property override-node-id :value 19))
            (g/transact (g/restore-overridden-properties override-node-id collected-properties))
            (is (= 7 (g/node-value override-node-id :value)))))))))

;; A materialization must not overwrite existing shared properties when its
;; result is replayed.
(deftest materialization-rejects-external-property-mutation-test
  (with-clean-system
    (let [[shell shared] (g/take-node-ids 2)]
      (g/transact
        [(g/add-node (g/construct SharedMaterializationState :_node-id shared))
         (g/add-node
           (g/construct-shell ShellTestNode {:_node-id shell}
             (fn materialize-test-shell [_self _evaluation-context]
               {:tx-data (g/update-property shared :values assoc shell :materialized)})))])
      (is (thrown-with-msg? ExceptionInfo #"cannot modify an existing external node"
                            (g/node-value shell :result)))
      (is (= {} (g/node-value shared :values)))
      (is (in/shell-node? (g/node-by-id (g/now) shell))))))

(deftest tracing-materializes-with-real-values-test
  (with-clean-system
    (let [[parent child] (g/take-node-ids 2)]
      (g/transact
        (concat
          (g/add-node
            (g/construct-shell ShellTestNode
              {:_node-id parent}
              (fn materialize-fn [self evaluation-context]
                (g/materialize-prerequisites! self #{child} evaluation-context)
                {:tx-data (g/set-property self :value (g/node-value child :result evaluation-context))})))
          (g/add-node
            (g/construct-shell ShellTestNode
              {:_node-id child}
              (fn materialize-fn [self _evaluation-context]
                {:tx-data (g/set-property self :value 23)})))))
      (let [evaluation-context (g/make-evaluation-context)]
        (g/node-value parent :result (g/dry-run-evaluation-context evaluation-context))
        (is (= 23 (g/node-value parent :result evaluation-context)))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (= 23 (g/node-value parent :result)))
        (is (= 23 (g/node-value child :result)))))))

;; Real materializations triggered by tracing still share transaction caches
;; and retain direct migration writes from their transaction callbacks. An outer
;; dry-run cache miss must not overwrite a value supplied by its materializer.
(deftest tracing-materialization-preserves-transaction-context-test
  (with-clean-system
    (let [shells (vec (g/take-node-ids 2))
          value-evaluations (atom 0)]
      (g/transact
        (mapv (fn [shell]
                (g/add-node
                  (g/construct-shell ShellTestNode {:_node-id shell}
                    (fn materialize-fn [self evaluation-context]
                      (is (not (contains? @(:tx-data-context-atom evaluation-context) ::tracing-value)))
                      {:tx-data [(g/set-property self :value
                                   (g/tx-cached-value! evaluation-context [::shared-value]
                                     (do (swap! value-evaluations inc) 7)
                                     :tx-cache/reuse))
                                 (g/callback-ec
                                   (fn record-migration [context]
                                     (g/flag-nodes-as-migrated! context [self])))]}))))
              shells))
      (let [evaluation-context (g/make-evaluation-context)
            dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)]
        (swap! (:tx-data-context-atom dry-evaluation-context) assoc ::tracing-value nil)
        (is (nil? (g/tx-cached-value! dry-evaluation-context [::shared-value]
                    (g/node-value (first shells) :result dry-evaluation-context)
                    :tx-cache/reuse)))
        (g/node-value (second shells) :result dry-evaluation-context)
        (is (= 1 @value-evaluations))
        (is (= {::shared-value 7 :migrated-node-ids (set shells)}
               @(:tx-data-context-atom evaluation-context)))
        (is (= {::shared-value nil ::tracing-value nil}
               @(:tx-data-context-atom dry-evaluation-context)))
        (g/update-system-from-evaluation-context! dry-evaluation-context)
        (is (= [7 7] (mapv #(g/node-value % :result) shells)))))))

;; Failed materialization rolls back real transaction-data writes without
;; replacing the isolated bookkeeping of the surrounding dependency trace.
(deftest tracing-materialization-restores-transaction-context-on-failure-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-fn [_self _evaluation-context]
              {:tx-data (g/callback-ec
                          (fn fail-materialization [evaluation-context]
                            (swap! (:tx-data-context-atom evaluation-context) assoc ::attempted-value 7)
                            (throw (ex-info "materialization failed" {}))))}))))
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)]
          (swap! (:tx-data-context-atom dry-evaluation-context) assoc ::tracing-value nil)
          (is (thrown-with-msg? ExceptionInfo #"materialization failed"
                                (g/node-value shell :result dry-evaluation-context)))
          (is (= {} @(:tx-data-context-atom evaluation-context)))
          (is (= {::tracing-value nil} @(:tx-data-context-atom dry-evaluation-context)))
          (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) shell))))))))

;; Shell property initialization changes real graph state even during tracing,
;; so it must invalidate the real caches before they can be reused or committed.
(deftest tracing-shell-property-initialization-invalidates-real-caches-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellReadCacheNode {:_node-id shell}
            (fn materialize-fn [self _evaluation-context]
              {:tx-data (g/set-property self :value 7)}))))
      (let [evaluation-context (g/make-evaluation-context)]
        (is (nil? (g/node-value shell :cached-identity evaluation-context)))
        (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)]
          (g/initialize-shell-properties! shell {:identity "initialized"} dry-evaluation-context)
          (is (= "initialized" (g/node-value shell :cached-identity evaluation-context)))
          (g/update-system-from-evaluation-context! dry-evaluation-context)))
      (is (in/shell-node? (g/node-by-id (g/now) shell)))
      (is (= "initialized" (g/node-value shell :cached-identity))))))

(g/defnode MaterializationCacheProbe
  (property evaluations g/Any)
  (input values g/Int :array)
  (output cached-total g/Int :cached
          (g/fnk [evaluations values]
            (swap! evaluations update :cached-total (fnil inc 0))
            (reduce + 0 values)))
  (output uncached-total g/Int
          (g/fnk [evaluations values]
            (swap! evaluations update :uncached-total (fnil inc 0))
            (reduce + 0 values))))

;; Materializers reuse real cached and temporary values across a dependency
;; trace, even when the trace has already cached placeholders for those outputs.
(deftest tracing-materialization-reuses-real-caches-test
  (doseq [[output-label evaluation-context-options]
          [[:cached-total {}]
           [:cached-total {:no-local-temp true}]
           [:uncached-total {}]]
          warm-cache [false true]]
    (with-clean-system
      (let [evaluations (atom {})
            lookup (g/make-node! MaterializationCacheProbe :evaluations evaluations)
            source (g/make-node! ShellTestNode :value 7)
            collector (g/make-node! MaterializationCacheProbe :evaluations (atom {}))
            shells (vec (g/take-node-ids 8))]
        (g/transact
          [(g/connect source :result lookup :values)
           ;; Visit the lookup before the shells, so a cold trace caches a
           ;; placeholder before the first materializer needs its real value.
           (g/connect lookup output-label collector :values)
           (mapv (fn [shell]
                   [(g/add-node
                      (g/construct-shell ShellTestNode {:_node-id shell}
                        (fn materialize-fn [self evaluation-context]
                          {:tx-data (let [value (g/node-value lookup output-label evaluation-context)]
                                      (is (= 7 value))
                                      (g/set-property self :value value))})))
                    (g/connect shell :result collector :values)])
                 shells)])
        (let [evaluation-context (g/make-evaluation-context evaluation-context-options)]
          (when warm-cache
            (is (= 7 (g/node-value lookup output-label evaluation-context))))
          (g/node-value collector :cached-total (g/dry-run-evaluation-context evaluation-context))
          (is (= {output-label 1} @evaluations))
          (is (= 63 (g/node-value collector :cached-total evaluation-context)))
          (is (= {output-label 1} @evaluations))
          (g/update-system-from-evaluation-context! evaluation-context)
          (is (= 63 (g/node-value collector :cached-total))))))))

;; Both newly realized and shared materializations invalidate the caller's real
;; caches, so tracing cannot publish stale values when its context is committed.
(deftest tracing-materialization-invalidates-real-caches-test
  (doseq [replay [:none :evaluation-context :system]
          system-cache [false true]]
    (with-clean-system
      (let [collector (g/make-node! MaterializationCacheProbe :evaluations (atom {}))
            shells (vec (g/take-node-ids 2))
            calls (atom [])]
        (g/transact
          (mapv (fn [shell value]
                  (g/add-node
                    (g/construct-shell ShellTestNode {:_node-id shell}
                      (fn materialize-contributor [self _evaluation-context]
                        (swap! calls conj self)
                        {:tx-data [(g/set-property self :value value)
                                   (g/connect self :result collector :values)]}))))
                shells [7 11]))
        (when system-cache
          (is (= 0 (g/node-value collector :cached-total))))
        (let [evaluation-context (g/make-evaluation-context)]
          (doseq [output-label [:cached-total :uncached-total]]
            (is (= 0 (g/node-value collector output-label evaluation-context))))
          (when (not= :none replay)
            (g/with-evaluation-context [other-evaluation-context (g/make-evaluation-context)]
              (doseq [shell shells]
                (g/materialize-node! shell other-evaluation-context))
              (when (= :system replay)
                (g/update-system-from-evaluation-context! other-evaluation-context))))
          (doseq [[shell expected-total] (mapv vector shells [7 18])]
            (g/node-value shell :result (g/dry-run-evaluation-context evaluation-context))
            (doseq [output-label [:cached-total :uncached-total]]
              (is (= expected-total (g/node-value collector output-label evaluation-context)))))
          (g/update-system-from-evaluation-context! evaluation-context)
          (doseq [output-label [:cached-total :uncached-total]]
            (is (= 18 (g/node-value collector output-label))))
          (is (= shells @calls)))))))

;; Invalidation reaches the active tracing caches, and a failed prerequisite
;; restores those caches before its owner catches the failure and tracing
;; resumes.
(deftest tracing-materialization-invalidates-and-restores-tracing-caches-test
  (doseq [output-label [:cached-total :uncached-total]
          fail [false true]]
    (with-clean-system
      (let [lookup (g/make-node! MaterializationCacheProbe :evaluations (atom {}))
            collector (g/make-node! MaterializationCacheProbe :evaluations (atom {}))
            consumers [(g/make-node! ShellTestNode) (g/make-node! ShellTestNode)]
            [parent child] (g/take-node-ids 2)
            caught-errors (atom [])]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id child}
               (fn materialize-child [self _evaluation-context]
                 {:tx-data [(g/set-property self :value 7)
                            (g/connect self :result lookup :values)]})))
           (g/add-node
             (g/construct-shell ShellTestNode {:_node-id parent}
               (fn materialize-parent [self evaluation-context]
                 (try
                   (g/materialize-prerequisites! self #{child} evaluation-context)
                   (catch ExceptionInfo error
                     (swap! caught-errors conj (ex-message error))))
                 {:tx-data (g/set-property self :value 1)})))
           (mapv #(g/connect lookup output-label % :dependency) consumers)
           (mapv #(g/connect % :result collector :values)
                 [(first consumers) parent (second consumers)])])
        (let [evaluation-context (g/make-evaluation-context)
              local-temp-atom (:local-temp-atom evaluation-context)
              cached-endpoint (g/endpoint lookup :uncached-total)
              traced-output-types (atom [])
              tracer (fn trace-lookup [state node-id output-type label]
                       (when (and (= :begin state) (= lookup node-id) (= output-label label))
                         (swap! traced-output-types conj output-type)))]
          (doseq [label [:cached-total :uncached-total]]
            (is (= 0 (g/node-value lookup label evaluation-context))))
          (when fail
            ;; Fail after eviction from the real temporary cache. The owner
            ;; catches the error, so the same dependency trace must continue.
            (add-watch local-temp-atom ::fail-after-tracing-cache-eviction
                       (fn fail-after-eviction [watch-key watched-atom old-cache new-cache]
                         (when (and (contains? old-cache cached-endpoint)
                                    (not (contains? new-cache cached-endpoint)))
                           (remove-watch watched-atom watch-key)
                           (throw (ex-info "materialization failed" {}))))))
          (try
            (g/node-value collector :cached-total (g/dry-run-evaluation-context evaluation-context tracer))
            (is (= (if fail [:cache :cache] [:cache :output]) @traced-output-types))
            (is (= (if fail ["materialization failed"] []) @caught-errors))
            (is (= fail (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) child))))
            (doseq [label [:cached-total :uncached-total]]
              (is (= (if fail 0 7) (g/node-value lookup label evaluation-context))))
            (is (= 7 (g/node-value child :result evaluation-context)))
            (is (= 15 (g/node-value collector :cached-total evaluation-context)))
            (g/update-system-from-evaluation-context! evaluation-context)
            (is (= 15 (g/node-value collector :cached-total)))
            (finally
              (remove-watch local-temp-atom ::fail-after-tracing-cache-eviction))))))))

;; Setting and updating non-materializing properties preserve the shell and
;; invalidate cached outputs. Undo and redo work before and after
;; materialization.
(deftest editing-non-materializing-property-preserves-shell-test
  (doseq [operation [:set :update]
          materialize-before-undo [false true]]
    (testing (str operation ", materialize-before-undo: " materialize-before-undo)
      (with-clean-system
        (let [[node-id] (g/take-node-ids 1)
              materialized-identities (atom [])]
          (g/transact
            (g/add-node
              (g/construct-shell
                ShellReadCacheNode
                {:_node-id node-id
                 :identity "before"}
                (fn materialize-test-shell [self evaluation-context]
                  (swap! materialized-identities conj (g/node-value self :identity evaluation-context))
                  {:tx-data (g/set-property self :value 7)}))))
          (is (= "before" (g/node-value node-id :cached-identity)))
          (g/transact
            (case operation
              :set (g/set-property node-id :identity "before-after")
              :update (g/update-property node-id :identity str "-after")))
          (is (= "before-after" (g/node-value node-id :identity)))
          (is (= "before-after" (g/node-value node-id :cached-identity)))
          (is (= [] @materialized-identities))
          (is (in/shell-node? (g/node-by-id (g/now) node-id)))
          (when materialize-before-undo
            (is (= 7 (g/node-value node-id :result))))
          (g/undo! :undo/global)
          (is (= "before" (g/node-value node-id :identity)))
          (is (= "before" (g/node-value node-id :cached-identity)))
          (is (= (not materialize-before-undo)
                 (in/shell-node? (g/node-by-id (g/now) node-id))))
          (g/redo! :undo/global)
          (is (= "before-after" (g/node-value node-id :identity)))
          (is (= "before-after" (g/node-value node-id :cached-identity)))
          (is (= (not materialize-before-undo)
                 (in/shell-node? (g/node-by-id (g/now) node-id))))
          (is (= 7 (g/node-value node-id :result)))
          (is (= ["before-after"] @materialized-identities)))))))

;; A non-materializing property can still trigger materialization through its
;; setter. The setter's edit must survive loading and remain undoable.
(deftest non-materializing-property-setter-can-materialize-shell-test
  (doseq [operation [:set :update]]
    (testing operation
      (with-clean-system
        (let [[node-id] (g/take-node-ids 1)
              calls (atom 0)]
          (g/transact
            (g/add-node
              (g/construct-shell
                ShellReadCacheNode
                {:_node-id node-id}
                (fn materialize-test-shell [self _evaluation-context]
                  (swap! calls inc)
                  {:tx-data (g/set-property self :value 7)}))))
          (g/transact
            (case operation
              :set (g/set-property node-id :setter-value "after")
              :update (g/update-property node-id :setter-value str "after")))
          (is (= "after" (g/node-value node-id :setter-value)))
          (is (= 5 (g/node-value node-id :result)))
          (is (= 1 @calls))
          (g/undo! :undo/global)
          (is (nil? (g/node-value node-id :setter-value)))
          (is (= 7 (g/node-value node-id :result)))
          (g/redo! :undo/global)
          (is (= "after" (g/node-value node-id :setter-value)))
          (is (= 5 (g/node-value node-id :result)))
          (is (= 1 @calls)))))))

(deftest materialization-while-producing-transaction-steps-test
  (with-clean-system
    (let [[source target] (g/take-node-ids 2)]
      (g/transact
        (concat
          (g/add-node
            (g/construct-shell ShellTestNode
              {:_node-id source}
              (fn materialize-fn [self _evaluation-context]
                {:tx-data (g/set-property self :value 31)})))
          (g/add-node
            (g/construct ShellTestNode :_node-id target))))
      (g/transact
        (g/set-property target :value (g/node-value source :result)))
      (is (= 31 (g/node-value target :result)))
      (is (= 31 (g/node-value source :result))))))

;; The caller must materialize the original before requesting an override.
;; Its loaded children must then participate in the override traversal.
(deftest overriding-shell-requires-materialization-test
  (with-clean-system
    (let [[source child] (g/take-node-ids 2)
          overrides (atom nil)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id source}
            (fn materialize-fn [self _evaluation-context]
              {:tx-data [(g/add-node (g/construct ShellTestNode :_node-id child :value 19))
                         (g/connect child :result self :dependency)]}))))
      (is (thrown-with-msg? AssertionError #"override.*shell"
                            (g/transact (g/override source))))
      (is (g/shell-node? (g/node-by-id source)))
      (g/materialize-node! source)
      (g/transact
        (g/override source {}
          (fn init-fn [_evaluation-context original->override]
            (reset! overrides original->override)
            (g/set-property (original->override child) :value 29))))
      (is (= #{source child} (into #{} (map key) @overrides)))
      (is (= 19 (g/node-value source :result)))
      (is (= 29 (g/node-value (@overrides source) :result))))))

;; A shell on a :cascade-delete input cannot become an override original
;; during the initial traversal or when extending an existing override tree.
(deftest overriding-shell-descendant-test
  (doseq [connect-first [false true]]
    (with-clean-system
      (let [root (g/make-node! ShellTestNode)
            child (first (g/take-node-ids 1))
            connect (g/connect child :result root :dependency)
            override (g/override root)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id child}
              (fn materialize-child [_self _evaluation-context] {:tx-data []}))))
        (g/transact (if connect-first connect override))
        (is (thrown-with-msg? AssertionError #"override.*shell"
                              (g/transact (if connect-first override connect))))
        (is (g/shell-node? (g/node-by-id child)))
        (is (nil? (g/overrides child)))))))

;; Resource sync can include replacements without overrides. Only an actual
;; transfer to a shell must fail, both for roots and individual override nodes.
(deftest transferring-overrides-to-shell-test
  (doseq [transfer-root [false true]]
    (with-clean-system
      (let [root (g/make-node! ShellTestNode)
            child (g/make-node! ShellTestNode)
            replacement (first (g/take-node-ids 1))
            original (if transfer-root root child)
            transfer (g/transfer-overrides {original replacement})]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id replacement}
               (fn materialize-replacement [_self _evaluation-context] {:tx-data []})))
           (g/connect child :result root :dependency)])
        (g/transact transfer)
        (is (g/shell-node? (g/node-by-id replacement)))
        (g/transact (g/override root))
        (let [[override] (g/overrides original)]
          (is (thrown-with-msg? AssertionError #"override.*shell"
                                (g/transact transfer)))
          (is (= original (g/override-original override)))
          (is (g/shell-node? (g/node-by-id replacement))))))))

;; Creating a shell in the same edit must not bypass the checks for overrides,
;; transfers or direct insertion of an override node.
(deftest adding-override-node-with-shell-original-test
  (with-clean-system
    (let [previous (g/make-node! ShellTestNode)
          [original override] (g/take-node-ids 2)

          shell
          (g/construct-shell ShellTestNode {:_node-id original}
            (fn materialize [_self _evaluation-context] {:tx-data []}))

          override-node
          (in/make-override-node 1000 override ShellTestNode original {})]
      (g/transact (g/override previous))
      (doseq [tx-data [[(g/add-node shell) (g/override original)]
                       [(g/add-node shell) (g/transfer-overrides {previous original})]
                       (g/add-nodes [shell override-node])]]
        (is (thrown-with-msg? AssertionError #"override.*shell"
                              (g/transact {:undo-key :undo/global} tx-data)))
        (is (nil? (g/node-by-id original)))))))

(g/defnode ShellWithChild
  (property child g/NodeID)
  (property source-value g/Any :non-materializing :unjammable))

;; Verifies that competing evaluation-contexts share one materialization and
;; replay its non-undoable properties through the same transactions as its child
;; nodes.
(deftest competing-evaluation-contexts-share-materialization-test
  (doseq [commit-before-second-evaluation [false true]]
    (with-clean-system
      (let [shell (first (g/take-node-ids 1))
            calls (atom 0)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellWithChild
              {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                (swap! calls inc)
                {:tx-data (let [child (first (g/take-node-ids 1))]
                            [(g/add-node (g/construct ShellTestNode :_node-id child :value 42))
                             (g/non-undoable (g/set-property self :source-value :materialized))
                             (g/set-property self :child child)])}))))
        (let [first-evaluation-context (g/make-evaluation-context)
              second-evaluation-context (g/make-evaluation-context)
              child (g/node-value shell :child first-evaluation-context)]
          (is (= :materialized (g/node-value shell :source-value first-evaluation-context)))
          (is (nil? (g/node-value shell :source-value second-evaluation-context)))
          (is (nil? (g/node-value shell :source-value)))
          (when commit-before-second-evaluation
            (g/update-system-from-evaluation-context! first-evaluation-context))
          (is (= child (g/node-value shell :child second-evaluation-context)))
          (is (= 42 (g/node-value child :result second-evaluation-context)))
          (is (= :materialized (g/node-value shell :source-value second-evaluation-context)))
          (when-not commit-before-second-evaluation
            (g/update-system-from-evaluation-context! first-evaluation-context))
          (g/update-system-from-evaluation-context! second-evaluation-context)
          (is (= child (g/node-value shell :child)))
          (is (= 42 (g/node-value child :result)))
          (is (= :materialized (g/node-value shell :source-value)))
          (is (= 1 @calls)))))))

(deftest shared-materialization-retains-prerequisites-test
  (doseq [materialize-prerequisite-first [false true]]
    (with-clean-system
      (let [[parent prerequisite] (g/take-node-ids 2)
            calls (atom [])]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellWithChild
               {:_node-id parent}
               (fn materialize-test-shell [self evaluation-context]
                 (g/materialize-prerequisites! self #{prerequisite} evaluation-context)
                 (swap! calls conj self)
                 {:tx-data (g/set-property self :child (g/node-value prerequisite :child evaluation-context))})))
           (g/add-node
             (g/construct-shell ShellWithChild
               {:_node-id prerequisite}
               (fn materialize-test-shell [self _evaluation-context]
                 (swap! calls conj self)
                 {:tx-data (let [child (first (g/take-node-ids 1))]
                             [(g/add-node (g/construct ShellTestNode :_node-id child :value 37))
                              (g/set-property self :child child)])})))])
        (let [first-evaluation-context (g/make-evaluation-context)
              second-evaluation-context (g/make-evaluation-context)
              third-evaluation-context (g/make-evaluation-context)]
          (when materialize-prerequisite-first
            (g/node-value prerequisite :child first-evaluation-context))
          (let [child (g/node-value parent :child first-evaluation-context)]
            (is (= child (g/node-value parent :child second-evaluation-context)))
            (is (= 37 (g/node-value child :result second-evaluation-context)))
            (is (= child (g/node-value prerequisite :child third-evaluation-context)))
            (g/update-system-from-evaluation-context! third-evaluation-context)
            (g/update-system-from-evaluation-context! second-evaluation-context)
            (g/update-system-from-evaluation-context! first-evaluation-context)
            (is (= child (g/node-value parent :child)))
            (is (= 37 (g/node-value child :result)))
            (is (= {parent 1 prerequisite 1} (frequencies @calls)))))))))

;; Competing claims must share one materialization result, and
;; evaluation-contexts can be handed back for commit.
(deftest simultaneous-evaluation-contexts-materialize-once-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))
          evaluation-context-count 8
          calls (atom 0)
          ready (CountDownLatch. evaluation-context-count)
          start (promise)
          entered (promise)
          release (promise)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellWithChild
            {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              (swap! calls inc)
              (deliver entered true)
              (when (= ::timeout (deref release 10000 ::timeout))
                (throw (ex-info "Timed out waiting to finish materialization" {})))
              {:tx-data (let [child (first (g/take-node-ids 1))]
                          [(g/add-node (g/construct ShellTestNode :_node-id child :value 11))
                           (g/set-property self :child child)])}))))
      (let [evaluation-contexts (mapv (fn [_] (g/make-evaluation-context)) (range evaluation-context-count))
            results (mapv (fn [evaluation-context]
                            (future
                              (.countDown ready)
                              (when (= ::timeout (deref start 10000 ::timeout))
                                (throw (ex-info "Timed out starting competing materializations." {})))
                              (g/node-value shell :child evaluation-context)))
                          evaluation-contexts)]
        (try
          (is (.await ready 10 TimeUnit/SECONDS))
          (deliver start true)
          (is (= true (deref entered 10000 ::timeout)))
          (testing "A guarded reader returns while another thread is loading the shell"
            (g/with-materialization-blocked #(ex-info "Materialization blocked" {:node-id (g/node-id %)})
              (is (thrown-with-msg? ExceptionInfo #"Materialization blocked" (g/node-value shell :child)))))
          (deliver release true)
          (let [children (mapv #(deref % 10000 ::timeout) results)
                child (first children)]
            (is (g/node-id? child))
            (is (coll/every? #(= child %) children))
            (doseq [evaluation-context evaluation-contexts]
              (g/update-system-from-evaluation-context! evaluation-context))
            (is (= 11 (g/node-value child :result)))
            (is (= 1 @calls)))
          (finally
            (deliver start true)
            (deliver release true)
            (doseq [result results]
              (future-cancel result))))))))

;; Independent materializations must run concurrently without losing another
;; shell's registry entry.
(deftest independent-evaluation-contexts-materialize-concurrently-test
  (with-clean-system
    (let [shells (vec (g/take-node-ids 4))
          entered (CountDownLatch. (count shells))
          calls (atom [])]
      (g/transact
        (mapv (fn [shell]
                (g/add-node
                  (g/construct-shell ShellTestNode {:_node-id shell}
                    (fn materialize-test-shell [self _evaluation-context]
                      (swap! calls conj self)
                      (.countDown entered)
                      (when-not (.await entered 10 TimeUnit/SECONDS)
                        (throw (ex-info "Timed out starting independent materializations." {})))
                      {:tx-data (g/set-property self :value 7)}))))
              shells))
      (let [evaluation-contexts (mapv (fn [_] (g/make-evaluation-context)) shells)
            results (mapv (fn [shell evaluation-context]
                            (future (g/node-value shell :result evaluation-context)))
                          shells
                          evaluation-contexts)]
        (try
          (is (= [7 7 7 7] (mapv #(deref % 10000 ::timeout) results)))
          (is (= (into {} (map #(vector % 1)) shells) (frequencies @calls)))
          (let [shared-materialization-registry @(:shared-materialization-registry-atom (first evaluation-contexts))]
            (is (= (set shells) (set (coll/keys shared-materialization-registry))))
            (is (coll/every? #(realized? (:promise %)) (coll/vals shared-materialization-registry))))
          (doseq [evaluation-context evaluation-contexts]
            (g/update-system-from-evaluation-context! evaluation-context))
          (is (= [7 7 7 7] (mapv #(g/node-value % :result) shells)))
          (finally
            (doseq [result results]
              (future-cancel result))))))))

(deftest shared-materialization-does-not-overwrite-later-edit-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value 1)}))))
      (let [first-evaluation-context (g/make-evaluation-context)
            second-evaluation-context (g/make-evaluation-context)]
        (is (= 1 (g/node-value shell :result first-evaluation-context)))
        (is (= 1 (g/node-value shell :result second-evaluation-context)))
        (g/update-system-from-evaluation-context! first-evaluation-context)
        (g/transact (g/set-property shell :value 99))
        (g/update-system-from-evaluation-context! second-evaluation-context)
        (is (= 99 (g/node-value shell :result)))))))

;; Explicit historical bases can share results while an evaluation keeps them
;; alive, or materialize again after all earlier evaluations have closed.
(deftest shared-materialization-can-replay-into-explicit-old-basis-test
  (doseq [keep-results [false true]]
    (with-clean-system
      (let [shell (first (g/take-node-ids 1))
            calls (atom 0)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode
              {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                (swap! calls inc)
                {:tx-data (g/set-property self :value 5)}))))
        (g/with-evaluation-context [pending-context (g/make-evaluation-context)]
          (let [old-basis @(:basis-ref pending-context)]
            (when-not keep-results
              (g/close-evaluation-context! pending-context))
            (is (= 5 (g/node-value shell :result)))
            (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:basis old-basis})]
              (is (= 5 (g/node-value shell :result evaluation-context)))
              (is (= (if keep-results 1 2) @calls)))))))))

;; Failure of a dependent must preserve a successfully published prerequisite.
(deftest failed-materialization-retains-completed-prerequisites-test
  (doseq [materialize-child-first [false true]]
    (with-clean-system
      (let [[parent child] (g/take-node-ids 2)
            fail (atom true)
            child-calls (atom 0)]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode
               {:_node-id parent}
               (fn materialize-test-shell [self evaluation-context]
                 (g/materialize-prerequisites! self #{child} evaluation-context)
                 {:tx-data (let [value (g/node-value child :result evaluation-context)]
                             (when @fail
                               (throw (ex-info "outer materialization failed" {})))
                             (g/set-property self :value value))})))
           (g/add-node
             (g/construct-shell ShellTestNode
               {:_node-id child}
               (fn materialize-test-shell [self _evaluation-context]
                 (swap! child-calls inc)
                 {:tx-data (g/set-property self :value 23)})))])
        (let [first-evaluation-context (g/make-evaluation-context)
              second-evaluation-context (g/make-evaluation-context)]
          (when materialize-child-first
            (g/node-value child :result second-evaluation-context))
          (is (thrown-with-msg? ExceptionInfo #"outer materialization failed"
                                (g/node-value parent :result first-evaluation-context)))
          (is (instance? NodeImpl (g/node-by-id @(:basis-ref first-evaluation-context) child)))
          (reset! fail false)
          (is (= 23 (g/node-value parent :result second-evaluation-context)))
          (is (= 23 (g/node-value parent :result first-evaluation-context)))
          (is (= 1 @child-calls))
          (g/update-system-from-evaluation-context! second-evaluation-context)
          (g/update-system-from-evaluation-context! first-evaluation-context)
          (is (= 23 (g/node-value parent :result))))))))

(deftest cloned-systems-have-independent-materializations-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))
          calls (atom 0)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value (swap! calls inc))}))))
      (let [clone (atom (g/clone-system))]
        (is (= 1 (g/node-value shell :result)))
        (binding [g/*the-system* clone]
          (is (= 2 (g/node-value shell :result))))
        (is (= 1 (g/node-value shell :result)))
        (is (= 2 @calls))))))

(deftest shared-committed-materialization-does-not-resurrect-deleted-node-test
  (with-clean-system
    (let [shell (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode
            {:_node-id shell}
            (fn materialize-test-shell [self _evaluation-context]
              {:tx-data (g/set-property self :value 1)}))))
      (let [evaluation-context (g/make-evaluation-context)]
        (is (= 1 (g/node-value shell :result evaluation-context)))
        (is (= 1 (g/node-value shell :result)))
        (g/transact (g/delete-node shell))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (nil? (g/node-by-id (g/now) shell)))))))

(deftest shared-materialization-survives-prerequisite-commit-test
  (with-clean-system
    (let [[parent prerequisite] (g/take-node-ids 2)
          calls (atom 0)]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellWithChild
             {:_node-id parent}
             (fn materialize-test-shell [self evaluation-context]
               (g/materialize-prerequisites! self #{prerequisite} evaluation-context)
               (swap! calls inc)
               {:tx-data (let [value (g/node-value prerequisite :result evaluation-context)
                               child (first (g/take-node-ids 1))]
                           [(g/add-node (g/construct ShellTestNode :_node-id child :value value))
                            (g/set-property self :child child)])})))
         (g/add-node
           (g/construct-shell ShellTestNode
             {:_node-id prerequisite}
             (fn materialize-test-shell [self _evaluation-context]
               {:tx-data (g/set-property self :value 17)})))])
      (let [first-evaluation-context (g/make-evaluation-context)
            child (g/node-value parent :child first-evaluation-context)]
        (is (= 17 (g/node-value prerequisite :result)))
        (let [second-evaluation-context (g/make-evaluation-context)]
          (is (= child (g/node-value parent :child second-evaluation-context)))
          (is (= 1 @calls))
          (g/update-system-from-evaluation-context! second-evaluation-context)
          (g/update-system-from-evaluation-context! first-evaluation-context)
          (is (= 17 (g/node-value child :result))))))))

;; Setters must not start undeclared materializations while a resource's changes
;; are collected.
(deftest materialization-rejects-undeclared-setter-materialization-test
  (with-clean-system
    (let [[parent prerequisite consumer] (g/take-node-ids 3)]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellTestNode {:_node-id parent}
             (fn materialize-test-shell [_self _evaluation-context]
               {:tx-data [(g/add-node (g/construct ShellConsumer :_node-id consumer))
                          (g/set-property consumer :source prerequisite)]})))
         (g/add-node
           (g/construct-shell ShellTestNode {:_node-id prerequisite}
             (fn materialize-test-shell [self _evaluation-context]
               {:tx-data (g/set-property self :value 11)})))])
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (let [error (try
                      (g/materialize-node! parent evaluation-context)
                      (catch Exception exception exception))]
          (is (= :undeclared-materialization (-> error ex-cause ex-data :ex-type))))
        (is (nil? (g/node-by-id @(:basis-ref evaluation-context) consumer)))
        (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) prerequisite)))))))

;; Independent evaluation-contexts on the same thread must not inherit another
;; materialization's owner, while the caller's evaluation-context remains usable
;; after materialization.
(deftest materialization-state-is-local-to-evaluation-context-test
  (with-clean-system
    (let [[parent independent] (g/take-node-ids 2)
          independent-evaluation-context-atom (atom nil)]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellTestNode {:_node-id parent}
             (fn materialize-parent [self _evaluation-context]
               {:tx-data (g/set-property self :value (g/node-value independent :result @independent-evaluation-context-atom))})))
         (g/add-node
           (g/construct-shell ShellTestNode {:_node-id independent}
             (fn materialize-independent [self _evaluation-context]
               {:tx-data (g/set-property self :value 11)})))])
      (g/with-evaluation-context [independent-evaluation-context (g/make-evaluation-context)]
        (reset! independent-evaluation-context-atom independent-evaluation-context)
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (is (= 11 (g/node-value parent :result evaluation-context)))
          (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) independent)))
          (is (in/shell-node? (g/node-by-id @(:basis-ref independent-evaluation-context) parent)))
          (is (= 11 (g/node-value independent :result evaluation-context))))))))

;; Expansion callbacks, including deferred step producers, must retain the
;; materialization owner through conversion between transaction-contexts and
;; evaluation-contexts.
(deftest materialization-rejects-undeclared-expansion-materialization-test
  (doseq [deferred [false true]]
    (testing (str "Deferred transaction step production: " deferred)
      (with-clean-system
        (let [[parent prerequisite] (g/take-node-ids 2)]
          (g/transact
            [(g/add-node
               (g/construct-shell ShellTestNode {:_node-id parent}
                 (fn materialize-parent [self _evaluation-context]
                   {:tx-data (g/expand-ec
                               (fn expand-parent [evaluation-context]
                                 (let [steps
                                       (coll/into-> [prerequisite] :eduction
                                         (map (fn materialize-prerequisite [prerequisite]
                                                (let [prerequisite-result (g/node-value prerequisite :result evaluation-context)]
                                                  (g/set-property self :value prerequisite-result)))))]
                                   (if deferred
                                     steps
                                     (vec steps)))))})))
             (g/add-node
               (g/construct-shell ShellTestNode {:_node-id prerequisite}
                 (fn materialize-prerequisite [self _evaluation-context]
                   {:tx-data (g/set-property self :value 11)})))])
          (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
            (let [error (try
                          (g/materialize-node! parent evaluation-context)
                          (catch ExceptionInfo exception exception))]
              (is (= {:ex-type :undeclared-materialization
                      :node-id parent
                      :prerequisite-node-id prerequisite}
                     (ex-data error)))
              (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) parent)))
              (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) prerequisite)))
              (is (= 11 (g/node-value prerequisite :result evaluation-context))))))))))

(g/defnode MaterializationCollector
  (input values g/Int :array)
  (output total g/Int :cached (g/fnk [values] (reduce + 0 values))))

;; Materializing an array contributor must invalidate the collector, preserve
;; unaffected successor caches, and still handle inherited input shadowing.
(deftest materialization-preserves-unaffected-array-successors-test
  (doseq [collector-mode [:plain :overridden-original :override]]
    (with-clean-system
      (let [collector (g/make-node! MaterializationCollector)
            existing-source (g/make-node! ShellTestNode :value 3)
            _ (g/transact (g/connect existing-source :result collector :values))
            override-collector (when (not= :plain collector-mode)
                                 (first (g/tx-nodes-added (g/transact (g/override collector)))))
            target (if (= :override collector-mode) override-collector collector)
            shell (first (g/take-node-ids 1))]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-contributor [self _evaluation-context]
                {:tx-data [(g/set-property self :value 7)
                           (g/connect self :result target :values)]}))))
        (is (= 3 (g/node-value collector :total)))
        (when override-collector
          (is (= 3 (g/node-value override-collector :total))))
        (let [existing-successors (ig/successors (g/now) existing-source :result)]
          (is (= 7 (g/node-value shell :result)))
          (is (= (if (= :override collector-mode) 3 10)
                 (g/node-value collector :total)))
          (when override-collector
            (is (= (if (= :override collector-mode) 7 10)
                   (g/node-value override-collector :total))))
          (is (= (cond-> #{(g/endpoint collector :total)}
                   (= :overridden-original collector-mode)
                   (conj (g/endpoint override-collector :total)))
                 (set (ig/successors (g/now) existing-source :result))))
          (when (= :plain collector-mode)
            (is (identical? existing-successors
                            (ig/successors (g/now) existing-source :result))))
          (g/transact (g/disconnect shell :result target :values))
          (is (= 3 (g/node-value collector :total)))
          (when override-collector
            (is (= 3 (g/node-value override-collector :total))))
          (is (= #{} (set (ig/successors (g/now) shell :result))))
          (when (= :plain collector-mode)
            (is (identical? existing-successors
                            (ig/successors (g/now) existing-source :result)))))))))

;; Sharing one materialization must not make an older evaluation-context's
;; cached total valid after another evaluation-context has also materialized a
;; second contributor.
(deftest shared-materialization-subset-does-not-overwrite-cache-test
  (with-clean-system
    (let [[a b collector] (g/take-node-ids 3)]
      (g/transact
        [(g/add-node (g/construct MaterializationCollector :_node-id collector))
         (mapv (fn [node-id value]
                 (g/add-node
                   (g/construct-shell ShellTestNode {:_node-id node-id}
                     (fn materialize-contributor [self _evaluation-context]
                       {:tx-data [(g/set-property self :value value)
                                  (g/connect self :result collector :values)]}))))
               [a b]
               [7 11])])
      (let [older-evaluation-context (g/make-evaluation-context)
            newer-evaluation-context (g/make-evaluation-context)]
        (g/materialize-node! a older-evaluation-context)
        (is (= 7 (g/node-value collector :total older-evaluation-context)))
        (g/materialize-node! a newer-evaluation-context)
        (g/materialize-node! b newer-evaluation-context)
        (is (= 18 (g/node-value collector :total newer-evaluation-context)))
        (g/update-system-from-evaluation-context! newer-evaluation-context)
        (is (= 18 (g/node-value collector :total)))
        (g/update-system-from-evaluation-context! older-evaluation-context)
        (is (= 18 (g/node-value collector :total)))
        (g/clear-system-cache!)
        (is (= 18 (g/node-value collector :total)))))))

;; A shared materialization committed after a user edit must not hide that
;; edit's invalidations when an older evaluation-context subsequently
;; contributes cached values.
(deftest shared-materialization-preserves-cache-after-intervening-edit-test
  (with-clean-system
    (let [consumer (g/make-node! ShellTestNode :value 3)
          [shell] (g/take-node-ids 1)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellTestNode {:_node-id shell}
            (fn materialize-contributor [self _evaluation-context]
              {:tx-data [(g/set-property self :value 7)
                         (g/connect self :result consumer :dependency)]}))))
      (let [older-evaluation-context (g/make-evaluation-context)]
        (g/materialize-node! shell older-evaluation-context)
        (is (= 10 (g/node-value consumer :result older-evaluation-context)))
        (g/transact
          (g/set-property consumer :value 13))
        (let [newer-evaluation-context (g/make-evaluation-context)]
          (g/materialize-node! shell newer-evaluation-context)
          (is (= 20 (g/node-value consumer :result newer-evaluation-context)))
          (g/update-system-from-evaluation-context! newer-evaluation-context))
        (is (= 20 (g/node-value consumer :result)))
        (g/update-system-from-evaluation-context! older-evaluation-context)
        (is (= 20 (g/node-value consumer :result)))
        (g/clear-system-cache!)
        (is (= 20 (g/node-value consumer :result)))))))

;; An edit cannot invalidate a shell's result through an input that has yet
;; to be connected. Whether the old evaluation loads the shell first or
;; replays a shared materialization, only its unaffected output may be cached.
(deftest materialization-cache-after-source-edit-test
  (doseq [newer-evaluation [:none :materialize :cache-result]]
    (with-clean-system
      (let [source (g/make-node! ShellTestNode :value 2)
            [shell consumer] (g/take-node-ids 2)]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id shell}
               (fn materialize-shell [self _evaluation-context]
                 {:tx-data (g/connect source :result self :dependency)})))
           (g/add-node
             (g/construct-shell ShellReadCacheNode {:_node-id consumer :identity "unaffected"}
               (fn materialize-consumer [self _evaluation-context]
                 {:tx-data (g/connect shell :result self :dependency)})))])
        (g/with-evaluation-context [older-evaluation-context (g/make-evaluation-context)]
          (g/set-property! source :value 5)
          (case newer-evaluation
            :none nil
            :materialize (g/materialize-node! shell)
            :cache-result (is (= 5 (g/node-value shell :result))))

          (is (= 2 (g/node-value consumer :result older-evaluation-context)))
          (is (= "unaffected" (g/node-value consumer :cached-identity older-evaluation-context)))
          (g/update-system-from-evaluation-context! older-evaluation-context))

        (is (not (g/shell-node? (g/node-by-id consumer))))
        (is (= "unaffected" (get (g/cache) (g/endpoint consumer :cached-identity))))
        (is (not (contains? (g/cache) (g/endpoint consumer :result))))
        (is (= (when (= :cache-result newer-evaluation) 5)
               (get (g/cache) (g/endpoint shell :result))))
        (is (= 5 (g/node-value consumer :result)))))))

;; The new child carries the source value through two new connections. Sharing
;; the child alone must preserve the cached result. Editing either the source
;; before loading or the shared child before connecting it must reject it.
(deftest materialization-cache-through-new-child-test
  (doseq [edit [:unrelated :source :child]]
    (with-clean-system
      (let [source (g/make-node! ShellTestNode :value 2)
            [parent child consumer] (g/take-node-ids 3)]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id parent}
               (fn materialize-parent [_self _evaluation-context]
                 {:tx-data [(g/add-node (g/construct ShellTestNode :_node-id child))
                            (g/connect source :result child :dependency)]})))
           (g/add-node
             (g/construct-shell ShellTestNode {:_node-id consumer}
               (fn materialize-consumer [self _evaluation-context]
                 {:tx-data (g/connect child :result self :dependency)})))])
        (g/with-evaluation-context [older-evaluation-context (g/make-evaluation-context)]
          (when (= :source edit)
            (g/set-property! source :value 5))
          (g/materialize-node! parent)
          (case edit
            :unrelated (g/set-property! source :identity "unrelated")
            :source nil
            :child (g/set-property! child :value 3))

          (g/materialize-node! parent older-evaluation-context)
          (is (= 2 (g/node-value consumer :result older-evaluation-context)))
          (g/update-system-from-evaluation-context! older-evaluation-context))

        (is (= (when (= :unrelated edit) 2)
               (get (g/cache) (g/endpoint consumer :result))))
        (is (= (if (= :unrelated edit) 2 5)
               (g/node-value consumer :result)))))))

;; Replay preserves contributions realized against different bases.
;; Materialization invalidates cache snapshots and local totals, including
;; through derived evaluation-contexts, without affecting independent
;; evaluation-contexts.
(deftest independent-materializations-preserve-array-connections-test
  (doseq [cache-size [-1 0 10]
          custom-evaluation-context [false true]]
    (with-clean-system {:cache-size cache-size}
      (let [[a b collector] (g/take-node-ids 3)
            calls (atom [])]
        (g/transact
          [(g/add-node (g/construct MaterializationCollector :_node-id collector))
           (mapv (fn [node-id value]
                   (g/add-node
                     (g/construct-shell ShellTestNode {:_node-id node-id}
                       (fn materialize-fn [self _evaluation-context]
                         (swap! calls conj self)
                         {:tx-data [(g/set-property self :value value)
                                    (g/connect self :result collector :values)]}))))
                 [a b] [7 11])])
        (is (= 0 (g/node-value collector :total)))
        (let [first-evaluation-context (if custom-evaluation-context
                                         (g/make-evaluation-context {})
                                         (g/make-evaluation-context))
              second-evaluation-context (g/make-evaluation-context)
              derived-evaluation-context (g/pruned-evaluation-context first-evaluation-context (constantly true))]
          (g/materialize-node! a derived-evaluation-context)
          (is (= 7 (g/tx-cached-node-value! collector :total first-evaluation-context :tx-cache/reuse)))
          (is (= 0 (g/node-value collector :total second-evaluation-context)))
          (is (= 0 (g/node-value collector :total)))
          (g/materialize-node! b second-evaluation-context)
          (is (= 11 (g/node-value collector :total second-evaluation-context)))
          (g/materialize-node! b first-evaluation-context)
          (is (= 18 (g/tx-cached-node-value! collector :total first-evaluation-context :tx-cache/reuse)))
          (g/materialize-node! a second-evaluation-context)
          (is (= 18 (g/node-value collector :total second-evaluation-context)))
          (g/update-system-from-evaluation-context! first-evaluation-context)
          (g/update-system-from-evaluation-context! second-evaluation-context)
          (is (= 18 (g/node-value collector :total)))
          (is (= #{a b} (set @calls)))
          (is (= 2 (count @calls))))))))

;; Replaying independent overrides must allocate distinct slots on their shared
;; original without treating each other's registrations as prerequisite edits.
(deftest independent-materializations-preserve-overrides-test
  (with-clean-system
    (let [original (g/make-node! ShellTestNode :value 5)
          [a b] (g/take-node-ids 2)]
      (g/transact
        (mapv (fn [node-id]
                (g/add-node
                  (g/construct-shell ShellWithChild {:_node-id node-id}
                    (fn materialize-override [self evaluation-context]
                      (g/materialize-prerequisites! self #{original} evaluation-context)
                      {:tx-data (g/override original {}
                                  (fn initialize-override [_evaluation-context original->override]
                                    (g/set-property self :child (original->override original))))}))))
              [a b]))
      (let [first-evaluation-context (g/make-evaluation-context)
            second-evaluation-context (g/make-evaluation-context)
            first-child (g/node-value a :child first-evaluation-context)
            second-child (g/node-value b :child second-evaluation-context)]
        (is (= second-child (g/node-value b :child first-evaluation-context)))
        (g/update-system-from-evaluation-context! first-evaluation-context)
        (g/update-system-from-evaluation-context! second-evaluation-context)
        (is (= #{first-child second-child} (set (g/overrides original))))))))

;; Creating or replaying an override tree preserves sibling successor caches
;; while updating the original's successors so later edits reach the new tree.
(deftest materialization-preserves-sibling-override-successors-test
  (doseq [replay-mode [:none :evaluation-context :system]]
    (with-clean-system
      (let [source (g/make-node! ShellTestNode :value 3)
            owner (g/make-node! ShellTestNode :value 1)
            unrelated (g/make-node! ShellTestNode)
            shell (first (g/take-node-ids 1))]
        (g/transact (g/connect source :result owner :dependency))
        (g/transact (g/override owner))
        (g/transact
          (g/add-node
            (g/construct-shell ShellWithChild {:_node-id shell}
              (fn materialize-override [self evaluation-context]
                (g/materialize-prerequisites! self #{owner} evaluation-context)
                {:tx-data (g/override owner {}
                            (fn initialize-override [_evaluation-context original->override]
                              (g/set-property self :child (original->override owner))))}))))
        (let [existing-source (first (g/overrides source))
              existing-owner (first (g/overrides owner))
              existing-successors (ig/successors (g/now) existing-source :result)
              original-successors (set (ig/successors (g/now) source :result))
              evaluation-context (g/make-evaluation-context)
              replay-context (when (= :evaluation-context replay-mode)
                               (g/make-evaluation-context))
              new-owner (g/node-value shell :child evaluation-context)]
          (is (= #{(g/endpoint existing-owner :result)} (set existing-successors)))
          (is (= #{(g/endpoint owner :result) (g/endpoint existing-source :result)}
                 original-successors))
          (is (= 4 (g/node-value new-owner :result evaluation-context)))
          (when replay-context
            (is (= new-owner (g/node-value shell :child replay-context)))
            (g/update-system-from-evaluation-context! replay-context))
          (when (= :system replay-mode)
            (g/set-property! unrelated :value 1))
          (g/update-system-from-evaluation-context! evaluation-context)
          (let [new-source (coll/first-where #(not= existing-source %) (g/overrides source))]
            (is (g/node-id? new-source))
            (is (identical? existing-successors
                            (ig/successors (g/now) existing-source :result)))
            (is (= (conj original-successors (g/endpoint new-source :result))
                   (set (ig/successors (g/now) source :result)))))
          (is (= 4 (g/node-value existing-owner :result)))
          (is (= 4 (g/node-value new-owner :result)))
          (g/set-property! source :value 7)
          (is (= 8 (g/node-value existing-owner :result)))
          (is (= 8 (g/node-value new-owner :result))))))))

(defn- prerequisite-test-materialize-fn [prerequisite-ids entered]
  (fn materialize-prerequisite-test-shell [self evaluation-context]
    (when entered
      (.countDown ^CountDownLatch entered)
      (when-not (.await ^CountDownLatch entered 10 TimeUnit/SECONDS)
        (throw (ex-info "Timed out starting concurrent prerequisite materializations." {}))))
    {:tx-data (try
                (g/materialize-prerequisites! self prerequisite-ids evaluation-context)
                (g/set-property self :value 1)
                (catch ExceptionInfo error
                  (if-not (contains? #{:prerequisite-cycle :prerequisite-failed} (:ex-type (ex-data error)))
                    (throw error)
                    (g/mark-defective self ShellTestNode
                                      (g/->error self nil :fatal nil (ex-message error) (ex-data error))))))}))

;; Both recursion and cross-thread waits must turn cycles into replayable
;; errors.
(deftest prerequisite-cycles-settle-promises-test
  (doseq [node-count [1 2 3]
          concurrent [false true]]
    (with-clean-system
      (let [node-ids (vec (g/take-node-ids node-count))
            entered (when concurrent (CountDownLatch. node-count))
            prerequisites (zipmap node-ids (conj (subvec node-ids 1) (first node-ids)))]
        (g/transact
          (mapv (fn [node-id]
                  (g/add-node
                    (g/construct-shell ShellTestNode {:_node-id node-id}
                      (prerequisite-test-materialize-fn #{(prerequisites node-id)} entered))))
                node-ids))
        (let [evaluation-contexts (mapv (fn [_] (g/make-evaluation-context)) node-ids)
              results (when concurrent
                        (mapv (fn [node-id evaluation-context]
                                (future (g/node-value node-id :result evaluation-context)))
                              node-ids
                              evaluation-contexts))]
          (try
            (doseq [[index node-id] (map-indexed vector node-ids)]
              (is (g/error-value? (if concurrent
                                    (deref (results index) 10000 ::timeout)
                                    (g/node-value node-id :result (evaluation-contexts index))))))
            (doseq [[_node-id entry] @(:shared-materialization-registry-atom (first evaluation-contexts))]
              (is (realized? (:promise entry)))
              (is (= #{} (:prerequisite-shell-node-ids entry))))
            (doseq [evaluation-context evaluation-contexts]
              (g/update-system-from-evaluation-context! evaluation-context))
            (doseq [node-id node-ids]
              (is (g/error-value? (g/node-value node-id :result))))
            (finally
              (doseq [result results]
                (future-cancel result)))))))))

;; A diamond is not a cycle, and a parent's own delta must exclude prerequisite deltas.
(deftest prerequisite-diamond-keeps-changes-separate-test
  (with-clean-system
    (let [[root a b leaf] (g/take-node-ids 4)
          prerequisites {root #{a b} a #{leaf} b #{leaf} leaf #{}}]
      (g/transact
        (mapv (fn [[node-id prerequisite-ids]]
                (g/add-node
                  (g/construct-shell ShellTestNode {:_node-id node-id}
                    (prerequisite-test-materialize-fn prerequisite-ids nil))))
              prerequisites))
      (let [evaluation-context (g/make-evaluation-context)]
        (is (= 1 (g/node-value root :result evaluation-context)))
        (doseq [[node-id prerequisite-ids] prerequisites
                :let [info (get @(:materialization-results-atom evaluation-context) node-id)]]
          (is (= prerequisite-ids (:prerequisite-shell-node-ids info)))
          (is (= prerequisite-ids (set (coll/keys (:dependencies info)))))
          (is (coll/not-any? #(instance? MaterializationTXC %) (:changes info))))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (= 1 (g/node-value root :result)))))))

;; Exceptions in either phase must settle the shared promise and permit an explicit retry.
(deftest materialization-failure-settles-shared-promise-test
  (doseq [failure-phase [:prepare :realize]]
    (with-clean-system
      (let [shell (first (g/take-node-ids 1))
            entered (promise)
            release (promise)
            fail (atom true)
            failure (ex-info "Loader failed." {})
            fail-fn (fn []
                      (when @fail
                        (deliver entered true)
                        (when (= ::timeout (deref release 10000 ::timeout))
                          (throw (ex-info "Timed out releasing failing materialization." {})))
                        (throw failure)))]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id shell}
              (fn materialize-test-shell [self _evaluation-context]
                (when (= :prepare failure-phase)
                  (fail-fn))
                {:tx-data [(g/set-property self :value 7)
                           (when (= :realize failure-phase)
                             (g/callback fail-fn))]}))))
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [result (future
                         (try (g/node-value shell :result evaluation-context)
                              (catch Exception exception exception)))]
            (try
              (is (= true (deref entered 10000 ::timeout)))
              (let [result-promise (get-in @(:shared-materialization-registry-atom evaluation-context) [shell :promise])
                    waiter (future @result-promise)]
                (deliver release true)
                (is (identical? failure (deref result 10000 ::timeout)))
                (is (identical? failure (:error (deref waiter 10000 ::timeout)))))
              (is (in/shell-node? (g/node-by-id @(:basis-ref evaluation-context) shell)))
              (reset! fail false)
              (is (= 7 (g/node-value shell :result evaluation-context)))
              (finally
                (deliver release true)
                (future-cancel result)))))))))

;; Finishing an obsolete shell must neither overwrite nor evict the replacement's result.
(deftest replaced-shell-retains-new-materialization-test
  (doseq [old-materialization-fails [false true]]
    (with-clean-system
      (let [node-id (first (g/take-node-ids 1))
            entered (promise)
            release (promise)]
        (g/transact
          (g/add-node
            (g/construct-shell ShellTestNode {:_node-id node-id}
              (fn materialize-test-shell [self _evaluation-context]
                (deliver entered true)
                (when (= ::timeout (deref release 10000 ::timeout))
                  (throw (ex-info "Timed out releasing obsolete materialization." {})))
                (when old-materialization-fails
                  (throw (ex-info "Obsolete materialization failed." {})))
                {:tx-data (g/set-property self :value 1)}))))
        (let [old-evaluation-context (g/make-evaluation-context)
              old-result (future
                           (try (g/node-value node-id :result old-evaluation-context)
                                (catch Exception exception exception)))]
          (try
            (is (= true (deref entered 10000 ::timeout)))
            (g/transact
              (g/add-node
                (g/construct-shell ShellTestNode {:_node-id node-id}
                  (fn materialize-test-shell [self _evaluation-context]
                    {:tx-data (g/set-property self :value 2)}))))
            (is (= 2 (g/node-value node-id :result)))
            (let [new-promise (get-in @(:shared-materialization-registry-atom old-evaluation-context) [node-id :promise])]
              (deliver release true)
              (let [result (deref old-result 10000 ::timeout)]
                (if old-materialization-fails
                  (is (instance? ExceptionInfo result))
                  (is (= 1 result))))
              (g/update-system-from-evaluation-context! old-evaluation-context)
              (is (= 2 (g/node-value node-id :result)))
              (is (identical? new-promise (get-in @(:shared-materialization-registry-atom old-evaluation-context) [node-id :promise]))))
            (finally
              (deliver release true)
              (future-cancel old-result))))))))

;; Loaders may initialize new nodes, but cannot remove or replace pre-existing
;; graph state.
(deftest materialization-rejects-destructive-steps-test
  (doseq [action [:delete :disconnect :replace :graph-value :transfer-overrides]]
    (with-clean-system
      (let [[shell source target] (g/take-node-ids 3)]
        (g/transact
          [(g/add-node (g/construct ShellTestNode :_node-id source :value 5))
           (g/add-node (g/construct ShellTestNode :_node-id target))
           (g/connect source :result target :dependency)
           (g/add-node
             (g/construct-shell ShellTestNode {:_node-id shell}
               (fn materialize-test-shell [_self _evaluation-context]
                 {:tx-data (case action
                             :delete (g/delete-node source)
                             :disconnect (g/disconnect source :result target :dependency)
                             :replace (g/add-node (g/construct ShellTestNode :_node-id source :value 9))
                             :graph-value (g/set-graph-value :example 9)
                             :transfer-overrides (g/transfer-overrides {source target}))})))])
        (is (thrown-with-msg? ExceptionInfo #"Materialization cannot" (g/node-value shell :result)))
        (is (= 5 (g/node-value target :result)))
        (is (nil? (g/graph-value :example)))))))

;; Clearing an existing override must obey the same isolation rule as assigning a property.
(deftest materialization-rejects-clearing-external-property-test
  (with-clean-system
    (let [[shell original] (g/take-node-ids 2)
          _ (g/transact (g/add-node (g/construct ShellTestNode :_node-id original :value 5)))
          overridden (first (g/tx-nodes-added (g/transact (g/override original {}))))]
      (g/transact
        [(g/set-property overridden :value 9)
         (g/add-node
           (g/construct-shell ShellTestNode {:_node-id shell}
             (fn materialize-test-shell [_self _evaluation-context]
               {:tx-data (g/clear-property overridden :value)})))])
      (is (thrown-with-msg? ExceptionInfo #"Materialization cannot clear" (g/node-value shell :result)))
      (is (= 9 (g/node-value overridden :value))))))

;; Independent materializations can invalidate the same collector. Both graph
;; contributions must survive, while neither partial cached total may win.
(deftest independent-materialization-commits-merge-array-inputs-test
  (doseq [reverse-commit-order [false true]]
    (with-clean-system
      (let [[a b collector] (g/take-node-ids 3)]
        (g/transact
          [(g/add-node (g/construct MaterializationCollector :_node-id collector))
           (mapv (fn [node-id value]
                   (g/add-node
                     (g/construct-shell ShellTestNode {:_node-id node-id}
                       (fn materialize-contribution [self _evaluation-context]
                         {:tx-data [(g/set-property self :value value)
                                    (g/connect self :result collector :values)]}))))
                 [a b] [7 11])])
        (let [evaluation-contexts [(g/make-evaluation-context) (g/make-evaluation-context)]]
          (doseq [[node-id value evaluation-context] (mapv vector [a b] [7 11] evaluation-contexts)]
            (g/materialize-node! node-id evaluation-context)
            (is (= value (g/node-value collector :total evaluation-context))))
          (doseq [evaluation-context (if reverse-commit-order (rseq evaluation-contexts) evaluation-contexts)]
            (g/update-system-from-evaluation-context! evaluation-context))
          (is (not (in/shell-node? (g/node-by-id (g/now) a))))
          (is (not (in/shell-node? (g/node-by-id (g/now) b))))
          (is (= 18 (g/node-value collector :total)))
          (g/clear-system-cache!)
          (is (= 18 (g/node-value collector :total))))))))

;; Connections are resolved against the destination: the last materialization
;; wins single inputs, removes obsolete source arcs, and updates overrides.
(deftest materialization-single-input-last-writer-wins-test
  (doseq [commit-to-system [false true]
          override-target [false true]]
    (with-clean-system
      (let [[a b target] (g/take-node-ids 3)]
        (g/transact
          [(g/add-node (g/construct ShellTestNode :_node-id target))
           (mapv (fn [node-id value]
                   (g/add-node
                     (g/construct-shell ShellTestNode {:_node-id node-id}
                       (fn materialize-contribution [self _evaluation-context]
                         {:tx-data [(g/set-property self :value value)
                                    (g/connect self :result target :dependency)]}))))
                 [a b] [7 11])])
        (let [overridden (when override-target
                           (first (g/tx-nodes-added (g/transact (g/override target {})))))
              first-evaluation-context (g/make-evaluation-context)]
          (g/with-evaluation-context [second-evaluation-context (g/make-evaluation-context)]
            (g/materialize-node! a first-evaluation-context)
            (g/materialize-node! b second-evaluation-context)
            (if commit-to-system
              (do
                (g/update-system-from-evaluation-context! first-evaluation-context)
                (g/update-system-from-evaluation-context! second-evaluation-context))
              (do
                (g/materialize-node! b first-evaluation-context)
                (g/update-system-from-evaluation-context! first-evaluation-context)))
            (is (= [[b :result]] (mapv (juxt :source-id :source-label) (g/inputs (g/now) target :dependency))))
            (is (coll/empty? (g/outputs (g/now) a :result)))
            (is (= 11 (g/node-value target :result)))
            (when overridden
              (is (coll/empty? (g/overrides a)))
              (is (= 1 (count (g/overrides b))))
              (is (= 11 (g/node-value overridden :result))))))))))

;; A prerequisite edit rejects the old result at commit without eager retries.
;; Old snapshots must keep sharing it, even after a newer version is produced.
(deftest materialization-versions-follow-prerequisite-snapshots-test
  (doseq [prerequisite-in-initial-basis [false true]
          edit-child [false true]]
    (with-clean-system
      (let [[parent prerequisite child] (g/take-node-ids 3)
            calls (atom 0)]
        (g/transact
          [(g/add-node
             (g/construct-shell ShellTestNode {:_node-id prerequisite}
               (fn materialize-prerequisite [self _evaluation-context]
                 {:tx-data [(g/set-property self :value 7)
                            (g/add-node (g/construct ShellTestNode :_node-id child :value 3))
                            (g/connect child :result self :dependency)]})))
           (g/add-node
             (g/construct-shell ShellTestNode {:_node-id parent}
               (fn materialize-parent [self evaluation-context]
                 (g/materialize-prerequisites! self #{prerequisite} evaluation-context)
                 (swap! calls inc)
                 {:tx-data (g/set-property self :value (g/node-value prerequisite :result evaluation-context))})))])
        (when prerequisite-in-initial-basis
          (is (= 10 (g/node-value prerequisite :result))))
        (let [first-evaluation-context (g/make-evaluation-context)
              old-evaluation-context (g/make-evaluation-context)
              last-old-evaluation-context (g/make-evaluation-context)]
          (is (= 10 (g/node-value parent :result first-evaluation-context)))
          (is (= 10 (g/node-value prerequisite :result)))
          (g/transact (g/set-property (if edit-child child prerequisite) :value 99))
          (g/update-system-from-evaluation-context! first-evaluation-context)
          (is (= 1 @calls))
          (is (in/shell-node? (g/node-by-id (g/now) parent)))
          (is (not (contains? (g/cache) (gt/endpoint parent :result))))
          (is (= 10 (g/node-value parent :result old-evaluation-context)))
          (is (= 1 @calls))
          (g/update-system-from-evaluation-context! old-evaluation-context)
          (is (in/shell-node? (g/node-by-id (g/now) parent)))
          (let [new-evaluation-context (g/make-evaluation-context)
                expected (if edit-child 106 102)]
            (is (= expected (g/node-value parent :result new-evaluation-context)))
            (is (= 2 @calls))
            (is (= 10 (g/node-value parent :result last-old-evaluation-context)))
            (is (= 2 @calls))
            (g/update-system-from-evaluation-context! last-old-evaluation-context)
            (is (in/shell-node? (g/node-by-id (g/now) parent)))
            (g/update-system-from-evaluation-context! new-evaluation-context)
            (is (= expected (g/node-value parent :result)))
            (is (= 2 @calls))))))))

;; A stale dependency must reject the entire pending chain. New demands rebuild
;; both levels with new child ids. Old evaluation-contexts retain the original
;; child.
(deftest stale-materialization-dependency-chain-test
  (with-clean-system
    (let [source (g/make-node! ShellTestNode :value 7)
          [parent dependent] (g/take-node-ids 2)
          calls (atom [])]
      (g/transact
        [(g/add-node
           (g/construct-shell ShellWithChild {:_node-id parent}
             (fn materialize-parent [self evaluation-context]
               (g/materialize-prerequisites! self #{source} evaluation-context)
               (swap! calls conj self)
               {:tx-data (let [child (first (g/take-node-ids 1))]
                           [(g/add-node (g/construct ShellTestNode :_node-id child
                                          :value (g/node-value source :result evaluation-context)))
                            (g/set-property self :child child)])})))
         (g/add-node
           (g/construct-shell ShellWithChild {:_node-id dependent}
             (fn materialize-dependent [self evaluation-context]
               (g/materialize-prerequisites! self #{parent} evaluation-context)
               (swap! calls conj self)
               {:tx-data (g/set-property self :child (g/node-value parent :child evaluation-context))})))])
      (let [first-evaluation-context (g/make-evaluation-context)
            old-evaluation-context (g/make-evaluation-context)
            old-child (g/node-value dependent :child first-evaluation-context)]
        (g/transact (g/set-property source :value 99))
        (g/update-system-from-evaluation-context! first-evaluation-context)
        (doseq [node-id [parent dependent]]
          (is (in/shell-node? (g/node-by-id (g/now) node-id))))
        (is (nil? (g/node-by-id (g/now) old-child)))
        (let [new-evaluation-context (g/make-evaluation-context)
              new-child (g/node-value dependent :child new-evaluation-context)]
          (is (not= old-child new-child))
          (is (= 99 (g/node-value new-child :result new-evaluation-context)))
          (is (= old-child (g/node-value dependent :child old-evaluation-context)))
          (is (= 7 (g/node-value old-child :result old-evaluation-context)))
          (is (= {parent 2 dependent 2} (frequencies @calls)))
          (g/update-system-from-evaluation-context! old-evaluation-context)
          (g/update-system-from-evaluation-context! new-evaluation-context)
          (is (nil? (g/node-by-id (g/now) old-child)))
          (is (= new-child (g/node-value dependent :child)))
          (is (= 99 (g/node-value new-child :result))))))))

;; Concurrent demands after a prerequisite edit must share one new version,
;; even when all evaluation-contexts first encounter an obsolete version.
(deftest simultaneous-evaluation-contexts-rematerialize-once-test
  (with-clean-system
    (let [source (g/make-node! ShellTestNode :value 7)
          shell (first (g/take-node-ids 1))
          calls (atom 0)
          evaluation-context-count 8
          ready (CountDownLatch. evaluation-context-count)
          start (promise)
          entered (promise)
          release (promise)]
      (g/transact
        (g/add-node
          (g/construct-shell ShellWithChild {:_node-id shell}
            (fn materialize-parent [self evaluation-context]
              (g/materialize-prerequisites! self #{source} evaluation-context)
              (when (= 2 (swap! calls inc))
                (deliver entered true)
                (when (= ::timeout (deref release 10000 ::timeout))
                  (throw (ex-info "Timed out finishing the new materialization." {}))))
              {:tx-data (let [child (first (g/take-node-ids 1))]
                          [(g/add-node (g/construct ShellTestNode :_node-id child
                                         :value (g/node-value source :result evaluation-context)))
                           (g/set-property self :child child)])}))))
      (let [old-evaluation-context (g/make-evaluation-context)
            old-child (g/node-value shell :child old-evaluation-context)]
        (g/transact (g/set-property source :value 99))
        (let [evaluation-contexts (mapv (fn [_] (g/make-evaluation-context)) (range evaluation-context-count))
              results (mapv (fn [evaluation-context]
                              (future
                                (.countDown ready)
                                (when (= ::timeout (deref start 10000 ::timeout))
                                  (throw (ex-info "Timed out starting new materializations." {})))
                                (g/node-value shell :child evaluation-context)))
                            evaluation-contexts)]
          (try
            (is (.await ready 10 TimeUnit/SECONDS))
            (deliver start true)
            (is (= true (deref entered 10000 ::timeout)))
            (deliver release true)
            (let [children (mapv #(deref % 10000 ::timeout) results)
                  child (first children)]
              (is (g/node-id? child))
              (is (not= old-child child))
              (is (coll/every? #(= child %) children))
              (doseq [evaluation-context evaluation-contexts]
                (g/update-system-from-evaluation-context! evaluation-context))
              (g/update-system-from-evaluation-context! old-evaluation-context)
              (is (= child (g/node-value shell :child)))
              (is (= 99 (g/node-value child :result)))
              (is (= 2 @calls)))
            (finally
              (deliver start true)
              (deliver release true)
              (doseq [result results]
                (future-cancel result)))))))))
