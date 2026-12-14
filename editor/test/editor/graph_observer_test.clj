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

(ns editor.graph-observer-test
  (:require [cljfx.api :as fx]
            [cljfx.fx.text-field :as fx.text-field]
            [clojure.test :refer [deftest is]]
            [dynamo.graph :as g]
            [editor.fxui :as fxui]
            [editor.graph-observer :as graph-observer]
            [editor.ui :as ui]
            [service.log :as log]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll])
  (:import [javafx.scene.control TextField]))

(defn- describe-field [{:keys [field-value]}]
  (when (= ::fail field-value)
    (throw (ex-info "advance failed" {})))
  {:fx/type fx.text-field/lifecycle
   :prompt-text (str field-value)})

(g/defnode ObservedNode
  (property source g/Int (default 0))
  (property unrelated g/Int (default 0))
  (property on-read g/Any)
  (output tracked g/Int (g/fnk [source on-read]
                          (on-read)
                          source))
  (output observed g/Int :cached (g/fnk [source] (quot source 2)))
  (output failing g/Int (g/fnk [source]
                          (if (= 2 source)
                            (throw (ex-info "read failed" {}))
                            source)))
  (output failing-view-value g/Any (g/constantly ::fail)))

(defn- with-observed-node [test-node!]
  (with-clean-system
    @(fx/on-fx-thread
       (let [node-id (g/make-node! ObservedNode)
             disposers (atom [])

             subscribe!
             (fn subscribe! [label on-value]
               (let [dispose!
                     (graph-observer/subscribe! (g/endpoint node-id label) on-value)]
                 (swap! disposers conj dispose!)
                 dispose!))]
         (try
           (test-node! node-id subscribe!)
           (finally
             (run! (fn dispose-subscription! [dispose!] (dispose!)) @disposers)
             (g/transact {:undoable false} (g/delete-node node-id))))))))

;; Clones isolate later subscriptions. Disposers must work after rollback.
(deftest subscriptions-belong-to-their-system
  (with-observed-node
    (fn check-ownership [node-id subscribe!]
      (let [other-system (atom (g/clone-system))
            deliveries (atom [])
            dispose! (subscribe! :source #(swap! deliveries conj %))
            snapshot (g/clone-system)]
        (binding [g/*the-system* other-system]
          (graph-observer/refresh!)
          (is (coll/empty? @deliveries)))
        (reset! g/*the-system* snapshot)
        (graph-observer/refresh!)
        (is (= [0] @deliveries))
        (binding [g/*the-system* other-system]
          (dispose!))
        (g/set-property! node-id :source 2)
        (graph-observer/refresh!)
        (is (= [0] @deliveries))))))

;; Delivery is deferred and coalesced, and equal values are not delivered again.
(deftest delivers-changed-values-until-disposed
  (with-observed-node
    (fn check-delivery [node-id subscribe!]
      (let [deliveries (atom [])
            unsubscribe! (subscribe! :observed #(swap! deliveries conj %))]
        (is (coll/empty? @deliveries))
        (graph-observer/refresh!)
        (g/set-property! node-id :unrelated 1)
        (graph-observer/refresh!)
        (g/set-property! node-id :source 1)
        (graph-observer/refresh!)
        (is (= [0] @deliveries))
        (g/set-property! node-id :source 2)
        (g/set-property! node-id :source 4)
        (is (= [0] @deliveries))
        (graph-observer/refresh!)
        (is (= [0 2] @deliveries))
        (unsubscribe!)
        (g/set-property! node-id :source 6)
        (graph-observer/refresh!)
        (is (= [0 2] @deliveries))))))

;; Callback transactions and nested drains cannot affect the current batch.
(deftest reads-a-single-snapshot-before-delivery
  (with-observed-node
    (fn check-batch [node-id subscribe!]
      (let [deliveries (atom {})]
        (doseq [[label other-label] [[:source :unrelated] [:unrelated :source]]]
          (subscribe!
            label
            (fn record-and-update-other [value]
              (swap! deliveries update label (fnil conj []) value)
              (when (= 1 value)
                (g/set-property! node-id other-label 2)
                (graph-observer/refresh!)))))
        (graph-observer/refresh!)
        (g/transact [(g/set-property node-id :source 1)
                     (g/set-property node-id :unrelated 1)])
        (graph-observer/refresh!)
        (is (= {:source [0 1] :unrelated [0 1]} @deliveries))
        (graph-observer/refresh!)
        (is (= {:source [0 1 2] :unrelated [0 1 2]} @deliveries))))))

;; Failed reads and deliveries do not block transactions or other subscribers.
(deftest isolates-subscription-errors
  (with-observed-node
    (fn check-error-isolation [node-id subscribe!]
      (let [deliveries (atom [])
            failing-read-deliveries (atom [])
            consumer-value (atom nil)]
        (subscribe! :failing #(swap! failing-read-deliveries conj %))
        (subscribe!
          :observed
          (fn failing-delivery [value]
            (reset! consumer-value value)
            (when (= 1 value)
              (throw (ex-info "delivery failed" {})))))
        (subscribe! :observed #(swap! deliveries conj %))
        (graph-observer/refresh!)
        (g/set-property! node-id :source 2)
        (is (= 1 (g/node-value node-id :observed)))
        (is (= 0 @consumer-value))
        (log/without-logging
          (graph-observer/refresh!))
        (is (= [0 1] @deliveries))
        (is (= [0] @failing-read-deliveries))
        (is (= 1 @consumer-value))
        (g/set-property! node-id :source 0)
        (graph-observer/refresh!)
        (is (= [0 1 0] @deliveries))
        (is (= [0] @failing-read-deliveries))
        (is (= 0 @consumer-value))))))

;; Disposing a subscription also cancels its already-read delivery in a batch.
(deftest skips-delivery-after-disposal
  (with-observed-node
    (fn check-disposal [node-id subscribe!]
      (let [disposers (atom {})
            deliveries (atom [])]
        (doseq [[id other-id] [[:a :b] [:b :a]]]
          (swap! disposers assoc id
                 (subscribe!
                   :source
                   (fn dispose-other [value]
                     (when (pos? value)
                       ((get @disposers other-id))
                       (swap! deliveries conj id))))))
        (graph-observer/refresh!)
        (g/set-property! node-id :source 1)
        (graph-observer/refresh!)
        (is (= 1 (count @deliveries)))))))

;; Registration during evaluation keeps its initial read pending for next drain.
(deftest registration-during-read-is-not-lost
  (with-observed-node
    (fn check-concurrent-registration [node-id subscribe!]
      (let [reading (promise)
            registered (promise)
            deliveries (atom [])]
        (g/set-property! node-id :on-read
          (fn signal-read []
            (deliver reading true)
            (deref registered 5000 nil)))
        (let [registration
              (future
                (when (deref reading 5000 nil)
                  (let [unsubscribe!
                        (subscribe! :unrelated #(swap! deliveries conj %))]
                    (deliver registered true)
                    unsubscribe!)))]
          (subscribe! :tracked (constantly nil))
          (graph-observer/refresh!)
          (is (true? (deref registered 0 nil)))
          (is (coll/empty? @deliveries))
          (graph-observer/refresh!)
          (is (= [0] @deliveries))
          (when-let [unsubscribe! (deref registration 5000 nil)]
            (unsubscribe!)))))))

;; Nested UI scopes share a snapshot; queued work cannot reuse a failed scope.
(deftest shares-and-expires-lifecycle-snapshots
  (binding [g/*the-system* (atom g/fake-system)]
    (let [node-id (g/make-node! ObservedNode)
          queued-read (atom nil)

          read-description
          (fn read-description [_]
            {:fx/type ui/ext-value
             :value (g/node-value node-id :source (ui/lifecycle-evaluation-context))})

          fail-description
          (fn fail-description [_]
            (let [outer-context (ui/lifecycle-evaluation-context)

                  component
                  (fx/create-component
                    {:fx/type ui/ext-with-evaluation-context
                     :desc {:fx/type (fn read-nested-context [_]
                                       {:fx/type ui/ext-value
                                        :value (ui/lifecycle-evaluation-context)})}})]
              (try
                (is (identical? outer-context (fx/instance component)))
                (finally
                  (fx/delete-component component))))
            (reset! queued-read
                    (bound-fn []
                      (fx/create-component
                        {:fx/type ui/ext-with-evaluation-context
                         :desc {:fx/type read-description}})))
            (throw (ex-info "failed lifecycle" {})))]
      (is (thrown? Exception
                   (fx/create-component
                     {:fx/type ui/ext-with-evaluation-context
                      :desc {:fx/type fail-description}})))
      (g/set-property! node-id :source 7)
      (let [component (@queued-read)]
        (try
          (is (= 7 (fx/instance component)))
          (finally
            (fx/delete-component component)))))))

;; Switching endpoints updates immediately without replacing the control.
(deftest switching-endpoints-preserves-the-child
  (with-clean-system
    (let [reads (atom 0)

          node-id
          (first (g/tx-nodes-added
                   (g/transact {:undoable false}
                     (g/make-node ObservedNode
                       :source 10
                       :unrelated 20
                       :on-read #(swap! reads inc)))))

          describe-observer
          (fn describe-observer [label]
            {:fx/type ui/ext-with-evaluation-context
             :desc {:fx/type fxui/ext-graph-value
                    :endpoint (g/endpoint node-id label)
                    :key :field-value
                    :desc {:fx/type describe-field}}})]
      (try
        (let [first-desc (describe-observer :tracked)
              next-desc (describe-observer :unrelated)
              component (atom nil)]
          (try
            @(fx/on-fx-thread
               (reset! component (fx/create-component first-desc))
               (is (= "10" (.getPromptText ^TextField (fx/instance @component))))
               (graph-observer/refresh!))
            (let [^TextField field @(fx/on-fx-thread (fx/instance @component))]
              @(fx/on-fx-thread
                 (is (= "10" (.getPromptText field)))
                 (.setText field "local edit")
                 (is (thrown? Exception
                              (fx/advance-component @component
                                                    (describe-observer :failing-view-value))))
                 (g/transact {:undoable false} (g/set-property node-id :source 11))
                 (graph-observer/refresh!))
              @(fx/on-fx-thread
                 (is (= "11" (.getPromptText field)))
                 (swap! component fx/advance-component next-desc)
                 (is (identical? field (fx/instance @component)))
                 (is (= "20" (.getPromptText field)))
                 (graph-observer/refresh!))
              (let [reads-before @reads]
                @(fx/on-fx-thread
                   (is (= "20" (.getPromptText field)))
                   (g/transact {:undoable false} (g/set-property node-id :source 30))
                   (graph-observer/refresh!))
                (is (= reads-before @reads)))
              @(fx/on-fx-thread
                 (g/transact {:undoable false} (g/set-property node-id :unrelated 40))
                 (graph-observer/refresh!))
              @(fx/on-fx-thread
                 (is (= "40" (.getPromptText field)))
                 (is (= "local edit" (.getText field)))))
            (finally
              @(fx/on-fx-thread
                 (when-let [mounted @component]
                   (fx/delete-component mounted))))))
        (finally
          (g/transact {:undoable false} (g/delete-node node-id)))))))
