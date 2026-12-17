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

(ns editor.graph-observer
  (:require [dynamo.graph :as g]
            [editor.error-reporting :as error-reporting]
            [util.coll :as coll]))

(defn subscribe!
  "Observes endpoint invalidations and returns a disposer.

  Register and dispose from any thread. The app-view timer calls on-invalidated
  with no arguments on the JavaFX thread on the first refresh and after each
  batch of invalidations. A callback already picked up may still run after
  disposal from another thread."
  [endpoint on-invalidated]
  (let [system-ref g/*the-system*
        subscription-id (Object.)
        subscription {:endpoint endpoint :on-invalidated on-invalidated}]
    (swap! (:observer @system-ref)
           (fn register-subscription [state]
             (-> state
                 (assoc-in [:subscriptions subscription-id] subscription)
                 (update :pending conj subscription-id))))
    (fn unsubscribe! []
      (swap! (:observer @system-ref)
             (fn remove-subscription [state]
               (let [subscriptions
                     (dissoc (:subscriptions state) subscription-id)]
                 (cond-> (-> state
                             (assoc :subscriptions subscriptions)
                             (update :pending disj subscription-id))
                   (coll/empty? subscriptions) (assoc :invalidate-counters nil)))))
      nil)))

(defn- drain! []
  (let [observer (:observer @g/*the-system*)
        {:keys [subscriptions pending invalidate-counters draining]} @observer
        current-counters (g/invalidate-counters)]
    (when (and (not draining)
               (coll/not-empty subscriptions)
               (or (coll/not-empty pending)
                   (not (identical? invalidate-counters current-counters))))
      ;; Take the batch before notifying. New subscriptions and transactions
      ;; made by callbacks belong to the next refresh.
      (let [[{:keys [subscriptions pending invalidate-counters]}]
            (swap-vals! observer assoc
                        :draining true
                        :pending #{}
                        :invalidate-counters current-counters)]
        (try
          (let [invalidated?
                (g/endpoint-invalidated-pred invalidate-counters current-counters)]
            (doseq [[id {:keys [endpoint on-invalidated]}] subscriptions
                    :when (or (contains? pending id) (invalidated? endpoint))
                    :when (contains? (:subscriptions @observer) id)]
              (error-reporting/catch-all!
                (on-invalidated))))
          (finally
            (swap! observer assoc :draining false)))))))

(defn refresh!
  "Delivers pending invalidations on the JavaFX thread. Ignores nested calls."
  []
  (error-reporting/catch-all!
    (drain!)))
