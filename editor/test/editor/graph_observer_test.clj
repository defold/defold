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
            [support.test-support :refer [with-clean-system]])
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
  (output failing-view-value g/Any (g/constantly ::fail)))

(defn- with-observed-node [test-node!]
  (with-clean-system
    @(fx/on-fx-thread
       (let [node-id (g/make-node! ObservedNode)
             disposers (atom [])

             subscribe!
             (fn subscribe! [label on-invalidated]
               (let [dispose!
                     (graph-observer/subscribe! (g/endpoint node-id label) on-invalidated)]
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
            notifications (atom 0)
            dispose! (subscribe! :source #(swap! notifications inc))
            snapshot (g/clone-system)]
        (binding [g/*the-system* other-system]
          (graph-observer/refresh!)
          (is (zero? @notifications)))
        (reset! g/*the-system* snapshot)
        (graph-observer/refresh!)
        (is (= 1 @notifications))
        (binding [g/*the-system* other-system]
          (dispose!))
        (g/set-property! node-id :source 2)
        (graph-observer/refresh!)
        (is (= 1 @notifications))))))

;; Coalesce invalidations without evaluating or comparing endpoint values.
(deftest notifies-on-invalidation-until-disposed
  (with-observed-node
    (fn check-invalidation [node-id subscribe!]
      (let [notifications (atom 0)
            unsubscribe! (subscribe! :observed #(swap! notifications inc))]
        (is (zero? @notifications))
        (graph-observer/refresh!)
        (is (= 1 @notifications))
        (g/set-property! node-id :unrelated 1)
        (graph-observer/refresh!)
        (is (= 1 @notifications))
        ;; The output is still zero, but its input changed.
        (g/set-property! node-id :source 1)
        (graph-observer/refresh!)
        (is (= 2 @notifications))
        (g/set-property! node-id :source 2)
        (g/set-property! node-id :source 4)
        (is (= 2 @notifications))
        (graph-observer/refresh!)
        (is (= 3 @notifications))
        (unsubscribe!)
        (g/set-property! node-id :source 6)
        (graph-observer/refresh!)
        (is (= 3 @notifications))))))

;; Transactions and nested refreshes cannot extend the current batch.
(deftest defers-invalidations-during-delivery
  (with-observed-node
    (fn check-batch [node-id subscribe!]
      (let [notifications (atom [])]
        (subscribe! :unrelated #(swap! notifications conj :unrelated))
        (graph-observer/refresh!)
        (reset! notifications [])
        (subscribe! :source
                    (fn invalidate-other []
                      (swap! notifications conj :source)
                      (g/set-property! node-id :unrelated 2)
                      (graph-observer/refresh!)))
        (graph-observer/refresh!)
        (is (= [:source] @notifications))
        (graph-observer/refresh!)
        (is (= [:source :unrelated] @notifications))))))

;; A failing callback cannot block other subscriptions or later refreshes.
(deftest isolates-subscription-errors
  (with-observed-node
    (fn check-error-isolation [node-id subscribe!]
      (let [notifications (atom 0)
            attempts (atom 0)]
        (subscribe! :source
                    (fn fail-once []
                      (when (= 1 (swap! attempts inc))
                        (throw (ex-info "delivery failed" {})))))
        (subscribe! :source #(swap! notifications inc))
        (log/without-logging
          (graph-observer/refresh!))
        (is (= 1 @notifications @attempts))
        (g/set-property! node-id :source 1)
        (graph-observer/refresh!)
        (is (= 2 @notifications @attempts))))))

;; Disposal cancels a callback even after the batch was taken.
(deftest skips-delivery-after-disposal
  (with-observed-node
    (fn check-disposal [_ subscribe!]
      (let [disposers (atom {})
            notifications (atom 0)]
        (doseq [[id other-id] [[:a :b] [:b :a]]]
          (swap! disposers assoc id
                 (subscribe! :source
                             (fn dispose-other []
                               ((get @disposers other-id))
                               (swap! notifications inc)))))
        (graph-observer/refresh!)
        (is (= 1 @notifications))))))

;; A subscription registered by a callback must survive until the next refresh.
(deftest registration-during-delivery-is-not-lost
  (with-observed-node
    (fn check-registration [_ subscribe!]
      (let [notifications (atom 0)]
        (subscribe! :source
                    (fn subscribe-during-delivery []
                      (subscribe! :unrelated #(swap! notifications inc))))
        (graph-observer/refresh!)
        (is (zero? @notifications))
        (graph-observer/refresh!)
        (is (= 1 @notifications))))))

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

;; An advance must see graph changes before the next observer refresh.
(deftest reads-graph-values-during-advance
  (with-observed-node
    (fn check-advance [node-id _]
      (let [reads (atom 0)

            desc
            {:fx/type ui/ext-with-evaluation-context
             :desc {:fx/type fxui/ext-graph-value
                    :endpoint (g/endpoint node-id :tracked)
                    :desc {:fx/type ui/ext-value}}}]
        (g/set-property! node-id :on-read #(swap! reads inc))
        (let [component (fx/create-component desc)]
          (is (= 0 (fx/instance component)))
          (g/set-property! node-id :source 1)
          (let [advanced (fx/advance-component component desc)]
            (try
              (is (= 1 (fx/instance advanced)))
              (g/set-property! node-id :source 2)
              (let [reads-before @reads]
                (graph-observer/refresh!)
                (is (= reads-before @reads)
                    "Only rendering should read the endpoint."))
              (finally
                (fx/delete-component advanced)))))))))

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
