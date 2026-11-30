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

(ns internal.txsteps.add-node-test
  (:require [clojure.set :as set]
            [clojure.test :refer [deftest is testing]]
            [dynamo.graph :as g]
            [editor.graph-util :as gu]
            [internal.graph :as ig]
            [internal.graph.types :as gt]
            [internal.node :as in]
            [internal.txsteps.helpers :as helpers]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.fn :as fn]))

(set! *warn-on-reflection* true)

(g/defnode ReturnsTxResultWithNodesAddedTestNode)

(deftest adds-nodes-to-graph-test
  (test-support/with-clean-system
    (let [added-node-ids (vec (g/take-node-ids 20))]

      (testing "Before transact."
        (doseq [node-id added-node-ids]
          (is (nil? (g/node-by-id node-id)))))

      (testing "Transact."
        (g/transact
          (mapv #(g/add-node (g/construct ReturnsTxResultWithNodesAddedTestNode :_node-id %))
                added-node-ids))
        (doseq [node-id added-node-ids]
          (let [node (g/node-by-id node-id)]
            (is (g/node-instance*? ReturnsTxResultWithNodesAddedTestNode node))
            (is (= node-id (some-> node gt/node-id)))))))))

(deftest returns-tx-result-with-nodes-added-test
  (test-support/with-clean-system
    (let [added-node-ids (vec (g/take-node-ids 20))]
      (testing "Returns tx-result with added node-ids in construction order."
        (is (= added-node-ids
               (g/tx-nodes-added
                 (g/transact
                   (map #(g/add-node (g/construct ReturnsTxResultWithNodesAddedTestNode :_node-id %))
                        added-node-ids)))))))))

;; Adding a node between existing nodes must invalidate its existing consumer
;; without traversing the fresh node, even when its existing source changes.
;; Cached results from older evaluations must not be incorporated afterwards.
(deftest fresh-node-between-existing-nodes-invalidation-test
  (doseq [source-updated [false true]]
    (test-support/with-clean-system
      (let [[source-node-id target-node-id]
            (g/tx-nodes-added
              (g/transact
                [(g/make-node helpers/ConnectionSourceNode :property :before)
                 (g/make-node helpers/ConnectionTargetNode)]))

            old-evaluation-context (g/make-evaluation-context)]
        (is (nil? (g/node-value target-node-id :regular-output old-evaluation-context)))
        (is (nil? (g/node-value target-node-id :regular-output)))
        (let [tx-result
              (g/transact
                (g/make-nodes [intermediate-node-id helpers/ConnectionTargetNode]
                  (g/connect source-node-id :property-output intermediate-node-id :regular-input)
                  (g/connect intermediate-node-id :regular-output target-node-id :regular-input)
                  (when source-updated
                    (g/set-property source-node-id :property :after))))

              [intermediate-node-id] (g/tx-nodes-added tx-result)
              outputs-modified (set (:outputs-modified tx-result))]
          (is (= source-updated (contains? outputs-modified (g/endpoint source-node-id :property-output))))
          (is (contains? outputs-modified (g/endpoint target-node-id :regular-output)))
          (is (coll/not-any? #(= intermediate-node-id (gt/endpoint-node-id %)) outputs-modified))
          (g/update-system-from-evaluation-context! old-evaluation-context)
          (is (= (if source-updated :after :before) (g/node-value target-node-id :regular-output)))
          (is (coll/any? #(= (g/endpoint intermediate-node-id :regular-output) %)
                         (ig/dependencies (g/now) [(g/endpoint source-node-id :property-output)]))))))))

;; Adding an override to an existing tree can change an existing consumer's
;; inherited input without an explicit connection. Invalidate its cached value
;; and reject stale results from evaluation contexts created before the change.
(deftest adding-override-to-existing-tree-invalidates-inherited-consumers-test
  (doseq [registered-tree [true false]]
    (testing (if registered-tree "Registered override tree." "Tree without an override record.")
      (test-support/with-clean-system
        (let [[source-node-id target-node-id]
              (g/tx-nodes-added
                (g/transact
                  (g/make-nodes [source-node-id [helpers/ConnectionSourceNode :property :original]
                                 target-node-id helpers/ConnectionTargetNode]
                    (g/connect source-node-id :property-output target-node-id :regular-input))))

              [target-override-node-id]
              (g/tx-nodes-added
                (g/transact
                  (if registered-tree
                    (g/override target-node-id)
                    (g/add-node
                      (in/make-override-node 1000 (first (g/take-node-ids 1))
                                             helpers/ConnectionTargetNode target-node-id {})))))

              old-evaluation-context (g/make-evaluation-context)]
          (is (= :original (g/node-value target-override-node-id :regular-output)))
          (is (= :original (g/node-value target-override-node-id :regular-output old-evaluation-context)))
          (let [tx-result
                (g/transact
                  (g/add-node
                    (in/make-override-node (g/override-id target-override-node-id)
                                           (first (g/take-node-ids 1))
                                           helpers/ConnectionSourceNode source-node-id {:property :overridden})))]
            (is (coll/any? #(= (g/endpoint target-override-node-id :regular-output) %) (:outputs-modified tx-result)))
            (g/update-system-from-evaluation-context! old-evaluation-context)
            (g/with-evaluation-context [uncached-evaluation-context (in/custom-evaluation-context {:basis (g/now)})]
              (is (= :overridden
                     (g/node-value target-override-node-id :regular-output)
                     (g/node-value target-override-node-id :regular-output uncached-evaluation-context))))))))))

;; Even a new override tree can restore a dormant explicit connection to an
;; existing consumer. Skipping inherited arcs must still invalidate that input.
(deftest redo-new-override-tree-invalidates-dormant-explicit-consumers-test
  (test-support/with-clean-system
    (let [[source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              [(g/make-node helpers/ConnectionSourceNode :property :source-value)
               (g/make-node helpers/ConnectionTargetNode)]))

          [source-override-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source-override}
              (g/override source-node-id)))]
      (g/transact
        {:undoable false}
        (g/connect source-override-node-id :property-output target-node-id :regular-input))
      (is (= :source-value (g/node-value target-node-id :regular-output)))
      (g/undo! ::add-source-override)
      (is (nil? (g/node-value target-node-id :regular-output)))
      (g/redo! ::add-source-override)
      (is (= :source-value (g/node-value target-node-id :regular-output))))))

;; A tree's later additions can survive undoing its creation. Redo must resolve
;; inherited arcs to these existing consumers instead of reusing the shortcut
;; that was safe when the tree was first created.
(deftest redo-override-tree-invalidates-surviving-inherited-consumers-test
  (test-support/with-clean-system
    (let [[source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [source-node-id [helpers/ConnectionSourceNode :property :original]
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :regular-input))))

          [source-override-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source-override}
              (g/override source-node-id
                {:properties-by-node-id {source-node-id {:property :overridden}}})))

          [target-override-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/add-node
                (in/make-override-node (g/override-id source-override-node-id)
                                       (first (g/take-node-ids 1))
                                       helpers/ConnectionTargetNode target-node-id {}))))]
      (is (= :overridden (g/node-value target-override-node-id :regular-output)))
      (g/undo! ::add-source-override)
      (is (g/node-by-id target-override-node-id))
      (let [old-evaluation-context (g/make-evaluation-context)]
        (is (= :original (g/node-value target-override-node-id :regular-output old-evaluation-context)))
        (is (= :original (g/node-value target-override-node-id :regular-output)))
        (g/redo! ::add-source-override)
        (g/update-system-from-evaluation-context! old-evaluation-context)
        (g/with-evaluation-context [uncached-evaluation-context (in/custom-evaluation-context {:basis (g/now)})]
          (is (= :overridden
                 (g/node-value target-override-node-id :regular-output)
                 (g/node-value target-override-node-id :regular-output uncached-evaluation-context))))))))

;; An override can outlive its original when creation is undone separately.
;; Undo and redo invalidate cached inherited inputs and reject older
;; evaluations.
(deftest redo-original-creation-invalidates-surviving-override-inputs-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-node helpers/ConnectionSourceNode :property :source-value)))

          [target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-original}
              (g/make-nodes [target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :regular-input))))

          [override-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/override target-node-id)))]
      (let [old-evaluation-context (g/make-evaluation-context)]
        (is (= :source-value
               (g/node-value override-node-id :regular-output old-evaluation-context)
               (g/node-value override-node-id :regular-output)))
        (g/undo! ::add-original)
        (g/update-system-from-evaluation-context! old-evaluation-context))
      (is (g/node-by-id override-node-id))
      (let [old-evaluation-context (g/make-evaluation-context)]
        (is (nil? (g/node-value override-node-id :regular-output old-evaluation-context)))
        (is (nil? (g/node-value override-node-id :regular-output)))
        (g/redo! ::add-original)
        (g/update-system-from-evaluation-context! old-evaluation-context)
        (is (= :source-value (g/node-value override-node-id :regular-output)))))))

(deftest adds-multiple-nodes-with-single-change-test
  (test-support/with-clean-system
    (let [added-node-ids (vec (g/take-node-ids 20))
          added-nodes (mapv #(g/construct ReturnsTxResultWithNodesAddedTestNode :_node-id %)
                            added-node-ids)
          tx-result (g/transact (g/add-nodes added-nodes))]
      (is (= added-node-ids (g/tx-nodes-added tx-result)))
      (is (= 1 (count (:undoable-changes tx-result))))

      (g/undo! :undo/global)
      (doseq [node-id added-node-ids]
        (is (nil? (g/node-by-id node-id))))

      (g/redo! :undo/global)
      (doseq [node-id added-node-ids]
        (is (g/node-instance*? ReturnsTxResultWithNodesAddedTestNode (g/node-by-id node-id)))))))

(deftest registers-override-node-relationships-test
  (test-support/with-clean-system
    (let [override-id 1000
          [original-node-id override-node-id] (vec (g/take-node-ids 2))
          original-node (g/construct helpers/OverrideTestNode :_node-id original-node-id)
          override-node (in/make-override-node override-id override-node-id helpers/OverrideTestNode original-node-id {})]
      (g/transact
        (g/add-nodes [original-node override-node]))
      (is (= [override-node-id] (g/overrides original-node-id)))

      (g/undo! :undo/global)
      (is (nil? (g/node-by-id original-node-id)))
      (is (nil? (g/overrides original-node-id)))

      (g/redo! :undo/global)
      (is (= [override-node-id] (g/overrides original-node-id))))))

(g/defnode PropertyHasDefaultValueTestNode
  (property property-with-default g/Any (default :default-property-value)))

(deftest property-has-default-value-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node (g/construct PropertyHasDefaultValueTestNode :_node-id node-id)))
      (is (= :default-property-value (g/node-value node-id :property-with-default))))))

(g/defnode InvokesPropertySettersTestBaseNode
  (inherits helpers/EffectLogNode)
  (property inherited-effecting-property-1 g/Any
            (default :inherited-effecting-property-1-default)
            (set (helpers/effect-log-setter :inherited-effecting-property-1)))
  (property inherited-effecting-property-2 g/Any
            (default :inherited-effecting-property-2-default)
            (set (helpers/effect-log-setter :inherited-effecting-property-2)))
  (property inherited-effecting-property-3 g/Any
            (default :inherited-effecting-property-3-default)
            (set (helpers/effect-log-setter :inherited-effecting-property-3)))
  (property inherited-effecting-property-4 g/Any
            (default :inherited-effecting-property-4-default)
            (set (helpers/effect-log-setter :inherited-effecting-property-4)))
  (property inherited-effecting-property-5 g/Any
            (default :inherited-effecting-property-5-default)
            (set (helpers/effect-log-setter :inherited-effecting-property-5))))

(g/defnode InvokesPropertySettersTestNode
  (inherits InvokesPropertySettersTestBaseNode)
  (property effecting-property-1 g/Any
            (default :effecting-property-1-default)
            (set (helpers/effect-log-setter :effecting-property-1)))
  (property effecting-property-2 g/Any
            (default :effecting-property-2-default)
            (set (helpers/effect-log-setter :effecting-property-2)))
  (property effecting-property-3 g/Any
            (default :effecting-property-3-default)
            (set (helpers/effect-log-setter :effecting-property-3)))
  (property effecting-property-4 g/Any
            (default :effecting-property-4-default)
            (set (helpers/effect-log-setter :effecting-property-4)))
  (property effecting-property-5 g/Any
            (default :effecting-property-5-default)
            (set (helpers/effect-log-setter :effecting-property-5)))
  (property inherited-effecting-property-1 g/Any
            (default :inherited-effecting-property-1-overridden-default))
  (property inherited-effecting-property-2 g/Any
            (default :inherited-effecting-property-2-overridden-default)))

(deftest invokes-property-setters-with-default-values-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node (g/construct InvokesPropertySettersTestNode
                      :_node-id node-id)))
      (is (= [{:prop-kw :effecting-property-1
               :old-value nil
               :new-value :effecting-property-1-default}
              {:prop-kw :effecting-property-2
               :old-value nil
               :new-value :effecting-property-2-default}
              {:prop-kw :effecting-property-3
               :old-value nil
               :new-value :effecting-property-3-default}
              {:prop-kw :effecting-property-4
               :old-value nil
               :new-value :effecting-property-4-default}
              {:prop-kw :effecting-property-5
               :old-value nil
               :new-value :effecting-property-5-default}
              {:prop-kw :inherited-effecting-property-1
               :old-value nil
               :new-value :inherited-effecting-property-1-overridden-default}
              {:prop-kw :inherited-effecting-property-2
               :old-value nil
               :new-value :inherited-effecting-property-2-overridden-default}
              {:prop-kw :inherited-effecting-property-3
               :old-value nil
               :new-value :inherited-effecting-property-3-default}
              {:prop-kw :inherited-effecting-property-4
               :old-value nil
               :new-value :inherited-effecting-property-4-default}
              {:prop-kw :inherited-effecting-property-5
               :old-value nil
               :new-value :inherited-effecting-property-5-default}]
             (helpers/effect-log node-id))
          "Property setters run in declaration order across inherited node types."))))

(deftest invokes-property-setters-with-specified-values-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node (g/construct InvokesPropertySettersTestNode
                      :_node-id node-id
                      :effecting-property-5 :effecting-property-5-value
                      :effecting-property-4 :effecting-property-4-value
                      :effecting-property-3 :effecting-property-3-value
                      :effecting-property-2 :effecting-property-2-value
                      :effecting-property-1 :effecting-property-1-value
                      :inherited-effecting-property-5 :inherited-effecting-property-5-value
                      :inherited-effecting-property-4 :inherited-effecting-property-4-value
                      :inherited-effecting-property-3 :inherited-effecting-property-3-value
                      :inherited-effecting-property-2 :inherited-effecting-property-2-value
                      :inherited-effecting-property-1 :inherited-effecting-property-1-value)))
      (is (= [{:prop-kw :effecting-property-1
               :old-value nil
               :new-value :effecting-property-1-value}
              {:prop-kw :effecting-property-2
               :old-value nil
               :new-value :effecting-property-2-value}
              {:prop-kw :effecting-property-3
               :old-value nil
               :new-value :effecting-property-3-value}
              {:prop-kw :effecting-property-4
               :old-value nil
               :new-value :effecting-property-4-value}
              {:prop-kw :effecting-property-5
               :old-value nil
               :new-value :effecting-property-5-value}
              {:prop-kw :inherited-effecting-property-1
               :old-value nil
               :new-value :inherited-effecting-property-1-value}
              {:prop-kw :inherited-effecting-property-2
               :old-value nil
               :new-value :inherited-effecting-property-2-value}
              {:prop-kw :inherited-effecting-property-3
               :old-value nil
               :new-value :inherited-effecting-property-3-value}
              {:prop-kw :inherited-effecting-property-4
               :old-value nil
               :new-value :inherited-effecting-property-4-value}
              {:prop-kw :inherited-effecting-property-5
               :old-value nil
               :new-value :inherited-effecting-property-5-value}]
             (helpers/effect-log node-id))
          "Property setters run in declaration order across inherited node types."))))

(deftest does-not-invoke-property-setters-with-nil-default-values-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))]
      (g/transact
        (g/add-node (g/construct helpers/PropertyTestNode
                      :_node-id node-id)))

      (testing "Ensure the property has a nil default value so the test itself is correct."
        (let [[_prop-kw default-value :as property-setter-info]
              (coll/first-where
                (fn [[prop-kw _default-value]]
                  (= :effecting-property prop-kw))
                (in/ordered-property-setter-infos (g/node-type* node-id)))]

          (is (some? property-setter-info))
          (is (nil? default-value))))

      ;; Note: I'm not entirely sure about this, but it has been like this for a
      ;; long time. I think this may be an attempt t an optimization rather than
      ;; desirable behavior. We might want to change this behavior so that
      ;; setters are invoked with the default value for unassigned properties if
      ;; it turns out to cause problems.
      (testing "Effects from setter not applied after construction."
        (is (= []
               (g/node-value node-id :effect-log-property)
               (g/node-value node-id :effect-log-output)))
        (is (= nil
               (gt/assigned-properties (g/node-by-id node-id) (g/now)))))

      (testing "Effects from setter applied after setting the value."
        (g/transact
          (g/set-property node-id :effecting-property nil))
        (is (= [{:prop-kw :effecting-property
                 :old-value nil
                 :new-value nil}]
               (g/node-value node-id :effect-log-property)
               (g/node-value node-id :effect-log-output)))
        (is (= {:effecting-property nil
                :effect-log-property [{:prop-kw :effecting-property
                                       :old-value nil
                                       :new-value nil}]}
               (gt/assigned-properties (g/node-by-id node-id) (g/now)))))

      (testing "Undo."
        (g/undo! :undo/global)
        (is (= []
               (g/node-value node-id :effect-log-property)
               (g/node-value node-id :effect-log-output)))
        (is (= nil
               (gt/assigned-properties (g/node-by-id node-id) (g/now)))))

      (testing "Redo."
        (g/redo! :undo/global)
        (is (= [{:prop-kw :effecting-property
                 :old-value nil
                 :new-value nil}]
               (g/node-value node-id :effect-log-property)
               (g/node-value node-id :effect-log-output)))
        (is (= {:effecting-property nil
                :effect-log-property [{:prop-kw :effecting-property
                                       :old-value nil
                                       :new-value nil}]}
               (gt/assigned-properties (g/node-by-id node-id) (g/now))))))))

(g/defnode UndoRedoTestNode
  (inherits helpers/EffectLogNode)

  (property basic-property g/Any)
  (output basic-output g/Any :cached
          (gu/passthrough basic-property))

  (property defaulted-basic-property g/Any
            (default :defaulted-basic-property-default))
  (output defaulted-basic-output g/Any :cached
          (gu/passthrough defaulted-basic-property))

  (property effecting-property g/Any
            (set (helpers/effect-log-setter :effecting-property)))
  (output effecting-output g/Any :cached
          (gu/passthrough effecting-property))

  (property defaulted-effecting-property g/Any
            (default :defaulted-effecting-property-default)
            (set (helpers/effect-log-setter :defaulted-effecting-property)))
  (output defaulted-effecting-output g/Any :cached
          (gu/passthrough defaulted-effecting-property)))

(deftest generates-single-undo-step-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))]

      (testing "Before transact."
        (is (= 0 (g/undo-stack-count :undo/global))))

      (testing "Transact."
        (g/transact
          (g/add-node (g/construct UndoRedoTestNode
                        :_node-id node-id
                        :basic-property :basic-property-value
                        :effecting-property :effecting-property-value)))
        (is (= 1 (g/undo-stack-count :undo/global)))))))

(deftest undo-redo-test
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))

          ensure-node-absent-from-graph!
          (fn ensure-node-absent-from-graph! []
            (is (nil? (g/node-by-id node-id)))
            (is (thrown? IllegalArgumentException (g/node-value node-id :_node-id))))

          ensure-node-present-in-graph!
          (fn ensure-node-present-in-graph! []
            (is (some? (g/node-by-id node-id)))
            (is (= :basic-property-value
                   (g/node-value node-id :basic-property)
                   (g/node-value node-id :basic-output)))
            (is (= :defaulted-basic-property-default
                   (g/node-value node-id :defaulted-basic-property)
                   (g/node-value node-id :defaulted-basic-output)))
            (is (= :effecting-property-value
                   (g/node-value node-id :effecting-property)
                   (g/node-value node-id :effecting-output)))
            (is (= :defaulted-effecting-property-default
                   (g/node-value node-id :defaulted-effecting-property)
                   (g/node-value node-id :defaulted-effecting-output)))
            (is (= [{:prop-kw :effecting-property
                     :old-value nil
                     :new-value :effecting-property-value}
                    {:prop-kw :defaulted-effecting-property
                     :old-value nil
                     :new-value :defaulted-effecting-property-default}]
                   (helpers/effect-log node-id))))]

      (testing "Before transact."
        (ensure-node-absent-from-graph!))

      (testing "Transact."
        (g/transact
          (g/add-node (g/construct UndoRedoTestNode
                        :_node-id node-id
                        :basic-property :basic-property-value
                        :effecting-property :effecting-property-value)))
        (ensure-node-present-in-graph!))

      (testing "Node absent after undo."
        (g/undo! :undo/global)
        (ensure-node-absent-from-graph!))

      (testing "Node present after redo."
        (g/redo! :undo/global)
        (ensure-node-present-in-graph!)))))

(deftest undo-add-node-with-non-undoable-outgoing-connection-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-nodes [_source-node-id [helpers/ConnectionSourceNode :property :source-value]])))

          [target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :regular-input))))

          ensure-source-exists!
          (fn ensure-source-exists! []
            (let [basis (g/now)]
              (is (g/node-by-id basis source-node-id))
              (is (g/node-by-id basis target-node-id))
              (is (= :source-value (g/node-value target-node-id :regular-output)))))

          ensure-source-does-not-exist!
          (fn ensure-source-does-not-exist! []
            (let [basis (g/now)]
              (is (nil? (g/node-by-id basis source-node-id)))
              (is (g/node-by-id basis target-node-id))
              (is (= nil (g/node-value target-node-id :regular-output)))))]

      (testing "Before undo."
        (ensure-source-exists!))

      (testing "Undo."
        (g/undo! ::add-source)
        (ensure-source-does-not-exist!))

      (testing "Redo."
        (g/redo! ::add-source)
        (ensure-source-exists!)))))

;; Independent undo histories can leave dormant connections to absent targets.
;; Undoing an override source must skip those targets instead of querying nil.
(deftest undo-override-source-creation-with-absent-target-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-node helpers/ConnectionSourceNode :property :source-value)))

          [target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-target}
              (g/make-node helpers/ConnectionTargetNode)))

          _ (g/transact
              {:undoable false}
              (g/connect source-node-id :property-output target-node-id :regular-input))

          [override-source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-override-source}
              (g/override source-node-id)))]
      (is (= :source-value (g/node-value target-node-id :regular-output)))

      (g/undo! ::add-target)
      (is (nil? (g/node-by-id target-node-id)))
      (is (g/node-by-id override-source-node-id))

      (g/undo! ::add-override-source)
      (is (nil? (g/node-by-id override-source-node-id)))
      (is (g/node-by-id source-node-id))

      (g/redo! ::add-override-source)
      (is (g/node-by-id override-source-node-id))
      (is (nil? (g/node-by-id target-node-id)))

      (g/redo! ::add-target)
      (is (= :source-value (g/node-value target-node-id :regular-output))))))

(deftest undo-add-node-with-non-undoable-outgoing-array-connection-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-nodes [_source-node-id [helpers/ConnectionSourceNode :property :source-value]])))

          [_persistent-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [persistent-source-node-id [helpers/ConnectionSourceNode :property :persistent-source-value]
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :array-input)
                (g/connect persistent-source-node-id :property-output target-node-id :array-input))))]

      (testing "Before undo."
        (is (= [:source-value :persistent-source-value]
               (g/node-value target-node-id :array-output))))

      (testing "Undo."
        (g/undo! ::add-source)
        (is (= [:persistent-source-value]
               (g/node-value target-node-id :array-output))))

      (testing "Redo."
        (g/redo! ::add-source)
        (is (= [:source-value :persistent-source-value]
               (g/node-value target-node-id :array-output)))))))

(deftest dangling-connections-are-hidden-from-basis-arc-queries-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-node helpers/ConnectionSourceNode)))

          [persistent-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [persistent-source-node-id helpers/ConnectionSourceNode
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :regular-input)
                (g/connect source-node-id :property-output target-node-id :array-input)
                (g/connect persistent-source-node-id :property-output target-node-id :array-input))))]

      (g/undo! ::add-source)

      (let [basis (g/now)]
        (testing "Entries remain in arc-tables."
          (is (= [(gt/->Arc source-node-id :property-output target-node-id :regular-input)
                  (gt/->Arc source-node-id :property-output target-node-id :array-input)]
                 (helpers/source-arc-table-arcs basis source-node-id :property-output)))
          (is (= [(gt/->Arc source-node-id :property-output target-node-id :regular-input)]
                 (helpers/target-arc-table-arcs basis target-node-id :regular-input)))
          (is (= [(gt/->Arc source-node-id :property-output target-node-id :array-input)
                  (gt/->Arc persistent-source-node-id :property-output target-node-id :array-input)]
                 (helpers/target-arc-table-arcs basis target-node-id :array-input))))

        (testing "Dangling connections are excluded from query results."
          (is (coll/empty? (g/inputs basis target-node-id :regular-input)))
          (is (coll/empty? (g/outputs basis source-node-id :property-output)))
          (is (coll/empty? (g/outputs basis source-node-id)))
          (is (= [(gt/->Arc persistent-source-node-id :property-output target-node-id :array-input)]
                 (g/inputs basis target-node-id :array-input)))
          (is (= [(gt/->Arc persistent-source-node-id :property-output target-node-id :array-input)]
                 (g/outputs basis persistent-source-node-id :property-output)))
          (is (= [(gt/->Arc persistent-source-node-id :property-output target-node-id :array-input)]
                 (g/inputs basis target-node-id)
                 (g/outputs basis persistent-source-node-id)))
          (is (not (g/connected? basis
                                 source-node-id :property-output
                                 target-node-id :regular-input)))
          (is (not (g/connected? basis
                                 source-node-id :property-output
                                 target-node-id :array-input)))
          (is (g/connected? basis
                            persistent-source-node-id :property-output
                            target-node-id :array-input)))))))

(deftest dangling-connections-are-ignored-by-graph-traversal-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-node helpers/ConnectionSourceNode)))

          [persistent-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [persistent-source-node-id helpers/ConnectionSourceNode
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :array-input)
                (g/connect persistent-source-node-id :property-output target-node-id :array-input))))

          predecessor-node-ids
          (fn predecessor-node-ids [basis]
            (set (g/pre-traverse basis [target-node-id]
                   (fn [basis node-id]
                     (mapv gt/source-id (g/inputs basis node-id))))))

          copy-info
          (fn copy-info [basis root-node-ids]
            (let [opts {:traverse? fn/constantly-true}
                  fragment (g/copy basis root-node-ids opts)
                  serial-id->node-id (set/map-invert (:node-id->serial-id fragment))]
              {:node-ids (coll/into-> (:nodes fragment) #{}
                           (map (comp serial-id->node-id :serial-id)))
               :arcs (coll/into-> (:arcs fragment) []
                       (map (fn [[source-id source-label target-id target-label]]
                              [(serial-id->node-id source-id) source-label (serial-id->node-id target-id) target-label])))}))

          ensure-traversed!
          (fn ensure-traversed! []
            (let [basis (g/now)]
              (is (= #{target-node-id source-node-id persistent-source-node-id}
                     (predecessor-node-ids basis)))
              (is (= {:node-ids #{target-node-id source-node-id persistent-source-node-id}
                      :arcs [[source-node-id :property-output target-node-id :array-input]
                             [persistent-source-node-id :property-output target-node-id :array-input]]}
                     (copy-info basis [target-node-id])))))

          ensure-not-traversed!
          (fn ensure-not-traversed! []
            (let [basis (g/now)]
              (is (= #{target-node-id persistent-source-node-id}
                     (predecessor-node-ids basis)))
              (is (= {:node-ids #{target-node-id persistent-source-node-id}
                      :arcs [[persistent-source-node-id :property-output target-node-id :array-input]]}
                     (copy-info basis [target-node-id])))))]

      (testing "Traverses connection between existing nodes before undo."
        (ensure-traversed!))

      (testing "Does not traverse dangling connection to non-existing node after undo."
        (g/undo! ::add-source)
        (ensure-not-traversed!))

      (testing "Traverses connection between existing nodes after redo."
        (g/redo! ::add-source)
        (ensure-traversed!)))))

(deftest dangling-cascade-delete-connections-are-ignored-by-predecessor-calculation-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-node helpers/ConnectionSourceNode)))

          [persistent-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [persistent-source-node-id helpers/ConnectionSourceNode
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :array-cascade-delete-input)
                (g/connect persistent-source-node-id :property-output target-node-id :array-cascade-delete-input))))

          ensure-predecessors!
          (fn ensure-predecessors! [expected-node-ids]
            (let [basis (g/now)]
              (is (= expected-node-ids
                     (set (ig/cascade-delete-sources basis target-node-id))))
              (is (= expected-node-ids
                     (set (g/override-predecessors fn/constantly-true basis target-node-id))))))]

      (testing "Added node is among the predecessors before undo."
        (ensure-predecessors! #{source-node-id persistent-source-node-id}))

      (testing "Added node is not among the predecessors after undo."
        (g/undo! ::add-source)
        (ensure-predecessors! #{persistent-source-node-id}))

      (testing "Added node is among the predecessors after redo."
        (g/redo! ::add-source)
        (ensure-predecessors! #{source-node-id persistent-source-node-id})))))

(deftest undo-add-node-updates-dangling-connection-successors-and-dependencies-test
  (test-support/with-clean-system
    (let [[source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-source}
              (g/make-node helpers/ConnectionSourceNode)))

          [persistent-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [persistent-source-node-id helpers/ConnectionSourceNode
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect source-node-id :property-output target-node-id :array-input)
                (g/connect persistent-source-node-id :property-output target-node-id :array-input))))

          ensure-effective!
          (fn ensure-effective! []
            (let [basis (g/now)]
              (is (= #{(g/endpoint target-node-id :array-output)}
                     (set (ig/successors basis source-node-id :property-output))
                     (set (ig/successors basis persistent-source-node-id :property-output))))
              (is (= #{(g/endpoint source-node-id :property-output)
                       (g/endpoint target-node-id :array-output)}
                     (set (ig/dependencies basis [(g/endpoint source-node-id :property-output)]))))
              (is (= #{(g/endpoint persistent-source-node-id :property-output)
                       (g/endpoint target-node-id :array-output)}
                     (set (ig/dependencies basis [(g/endpoint persistent-source-node-id :property-output)]))))))

          ensure-dormant!
          (fn ensure-dormant! []
            (let [basis (g/now)]
              (is (= #{}
                     (set (ig/successors basis source-node-id :property-output))))
              (is (= #{(g/endpoint target-node-id :array-output)}
                     (set (ig/successors basis persistent-source-node-id :property-output))))
              (is (= #{(g/endpoint source-node-id :property-output)}
                     (set (ig/dependencies basis [(g/endpoint source-node-id :property-output)]))))
              (is (= #{(g/endpoint persistent-source-node-id :property-output)
                       (g/endpoint target-node-id :array-output)}
                     (set (ig/dependencies basis [(g/endpoint persistent-source-node-id :property-output)]))))))]

      (testing "Before undo."
        (ensure-effective!))

      (testing "Undo."
        (g/undo! ::add-source)
        (ensure-dormant!))

      (testing "Redo."
        (g/redo! ::add-source)
        (ensure-effective!)))))

(deftest undo-shadowing-source-creation-restores-inherited-connection-successors-test
  (test-support/with-clean-system
    (let [[initial-source-node-id target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [initial-source-node-id [helpers/ConnectionSourceNode :property :initial-source-value]
                             target-node-id helpers/ConnectionTargetNode]
                (g/connect initial-source-node-id :property-output target-node-id :regular-input))))

          [override-target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/override target-node-id)))

          [shadowing-source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-shadowing-source}
              (g/make-node helpers/ConnectionSourceNode :property :shadowing-source-value)))

          _
          (g/transact
            {:undoable false}
            (g/connect shadowing-source-node-id :property-output override-target-node-id :regular-input))

          ensure-shadowed!
          (fn ensure-shadowed! []
            (let [basis (g/now)]
              (is (= :shadowing-source-value
                     (g/node-value override-target-node-id :regular-output)))
              (is (= [(gt/->Arc shadowing-source-node-id :property-output override-target-node-id :regular-input)]
                     (g/inputs basis override-target-node-id :regular-input)))
              (is (= #{(g/endpoint target-node-id :regular-output)}
                     (set (ig/successors basis initial-source-node-id :property-output))))
              (is (= #{(g/endpoint override-target-node-id :regular-output)}
                     (set (ig/successors basis shadowing-source-node-id :property-output))))))

          ensure-not-shadowed!
          (fn ensure-not-shadowed! []
            (let [basis (g/now)]
              (is (nil? (g/node-by-id basis shadowing-source-node-id)))
              (is (= :initial-source-value
                     (g/node-value override-target-node-id :regular-output)))
              (is (= [(gt/->Arc initial-source-node-id :property-output override-target-node-id :regular-input)]
                     (g/inputs basis override-target-node-id :regular-input)))
              (is (= #{(g/endpoint target-node-id :regular-output)
                       (g/endpoint override-target-node-id :regular-output)}
                     (set (ig/successors basis initial-source-node-id :property-output))))
              (is (= #{}
                     (set (ig/successors basis shadowing-source-node-id :property-output))))))]

      (testing "Before undo."
        (ensure-shadowed!))

      (testing "Undo."
        (g/undo! ::add-shadowing-source)
        (ensure-not-shadowed!))

      (testing "Redo."
        (g/redo! ::add-shadowing-source)
        (ensure-shadowed!)))))

(deftest undo-original-source-creation-with-surviving-override-test
  (test-support/with-clean-system
    (let [[target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-node helpers/ConnectionTargetNode)))

          [override-target-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/override target-node-id)))

          [source-node-id]
          (g/tx-nodes-added
            (g/transact
              {:undo-key ::add-original-source}
              (g/make-node helpers/ConnectionSourceNode :property :source-value)))

          _
          (g/transact
            {:undoable false}
            (g/connect source-node-id :property-output target-node-id :regular-cascade-delete-input))

          [override-source-node-id]
          (g/overrides source-node-id)

          source-arc
          (gt/->Arc source-node-id :property-output target-node-id :regular-cascade-delete-input)

          override-arc
          (gt/->Arc override-source-node-id :property-output override-target-node-id :regular-cascade-delete-input)

          override-successor-endpoint
          (g/endpoint override-target-node-id :regular-cascade-delete-output)

          ensure-effective!
          (fn ensure-effective! []
            (let [basis (g/now)]
              (is (g/node-by-id basis source-node-id))
              (is (g/node-by-id basis override-source-node-id))
              (is (= [override-source-node-id]
                     (g/overrides basis source-node-id)))
              (is (= :source-value
                     (g/node-value target-node-id :regular-cascade-delete-output)
                     (g/node-value override-target-node-id :regular-cascade-delete-output)))
              (is (= [(gt/->Arc source-node-id :property-output target-node-id :regular-cascade-delete-input)]
                     (g/inputs basis target-node-id :regular-cascade-delete-input)))
              (is (= [(gt/->Arc override-source-node-id :property-output override-target-node-id :regular-cascade-delete-input)]
                     (g/inputs basis override-target-node-id :regular-cascade-delete-input)))
              (is (= [override-arc]
                     (g/outputs basis override-source-node-id)))
              (is (= #{override-successor-endpoint}
                     (set (ig/successors basis override-source-node-id :property-output))))
              (is (= #{override-source-node-id}
                     (set (g/override-predecessors fn/constantly-true basis override-target-node-id))))))

          ensure-dormant!
          (fn ensure-dormant! []
            (let [basis (g/now)]
              (is (nil? (g/node-by-id basis source-node-id)))
              (is (g/node-by-id basis override-source-node-id))
              (is (= nil
                     (g/node-value target-node-id :regular-cascade-delete-output)
                     (g/node-value override-target-node-id :regular-cascade-delete-output)))
              (is (coll/empty? (g/inputs basis target-node-id :regular-cascade-delete-input)))
              (is (coll/empty? (g/inputs basis override-target-node-id :regular-cascade-delete-input)))
              (is (coll/empty? (g/outputs basis override-source-node-id)))
              (is (coll/empty? (g/override-predecessors fn/constantly-true basis override-target-node-id)))
              (is (= #{}
                     (set (ig/successors basis override-source-node-id :property-output))))
              (is (= [source-arc]
                     (helpers/source-arc-table-arcs basis source-node-id :property-output)
                     (helpers/target-arc-table-arcs basis target-node-id :regular-cascade-delete-input)))))]

      (testing "Before undo."
        (ensure-effective!))

      (testing "Undo."
        (g/undo! ::add-original-source)
        (ensure-dormant!))

      (testing "Redo."
        (g/redo! ::add-original-source)
        (ensure-effective!)))))
