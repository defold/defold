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
  (:require [clojure.set :as set]
            [dynamo.graph :as g]
            [editor.error-reporting :as error-reporting]
            [util.coll :as coll])
  (:import [javafx.application Platform]))

(defonce ^:private fx-observer
  (atom {:subscriptions {}
         :pending #{}
         :invalidate-counters nil
         :draining false}))

(def ^:private unread (Object.))

(defn- read-value [endpoint evaluation-context]
  (try
    {:value (g/maybe-node-value (g/endpoint-node-id endpoint)
                                (g/endpoint-label endpoint)
                                evaluation-context)}
    (catch Throwable error
      {:error error})))

(defn subscribe!
  "Observes one endpoint in the default graph and returns a disposer.

  Register and dispose from any thread. The app-view timer delivers the initial
  value and updates on the JavaFX thread, outside graph evaluation. A delivery
  already picked up may still run after disposal from another thread."
  [endpoint on-value]
  {:pre [(identical? g/*the-system* (.getRawRoot #'g/*the-system*))]}
  (let [subscription-id (Object.)

        subscription
        {:endpoint endpoint
         :delivered-value unread
         :on-value on-value}]
    (swap! fx-observer
           (fn register-subscription [state]
             (-> state
                 (assoc-in [:subscriptions subscription-id] subscription)
                 (update :pending conj subscription-id))))
    (fn unsubscribe! []
      (swap! fx-observer
             (fn remove-subscription [state]
               (let [subscriptions
                     (dissoc (:subscriptions state) subscription-id)]
                 (cond-> (-> state
                             (assoc :subscriptions subscriptions)
                             (update :pending disj subscription-id))
                   (coll/empty? subscriptions) (assoc :invalidate-counters nil)))))
      nil)))

(defn- read-required? [pending invalidated? [id {:keys [endpoint]}]]
  (or (contains? pending id)
      (invalidated? endpoint)))

(defn- read-batch [subscriptions pending invalidate-counters]
  (g/with-auto-evaluation-context evaluation-context
    (let [evaluated-counters
          (g/evaluation-context-invalidate-counters evaluation-context)

          invalidated?
          (g/endpoint-invalidated-pred invalidate-counters evaluated-counters)]
      [(coll/into-> subscriptions []
         (filter (partial read-required? pending invalidated?))
         (map (fn [[id {:keys [endpoint]}]]
                (coll/pair id (read-value endpoint evaluation-context)))))
       evaluated-counters])))

(defn- deliver-value! [delivered-values [id {:keys [value error]}]]
  (if-let [{:keys [delivered-value on-value]} (get-in @fx-observer [:subscriptions id])]
    (if error
      (do
        (error-reporting/report-exception! error)
        delivered-values)
      (try
        (if (= delivered-value value)
          delivered-values
          (do
            (on-value value)
            (assoc delivered-values id value)))
        (catch Throwable error
          (error-reporting/report-exception! error)
          (assoc delivered-values id unread))))
    delivered-values))

(defn- complete-drain! [pending invalidate-counters delivered-values]
  (swap! fx-observer
         (fn complete-drain [{:keys [subscriptions] :as state}]
           ;; Callbacks can dispose subscriptions before the batch commits.
           (let [subscriptions
                 (reduce-kv
                   (fn remember-delivery [subscriptions id value]
                     (if-let [subscription (get subscriptions id)]
                       (assoc subscriptions id (assoc subscription :delivered-value value))
                       subscriptions))
                   subscriptions
                   delivered-values)]
             (-> state
                 (update :pending set/difference pending)
                 (assoc :subscriptions subscriptions
                        :invalidate-counters (when (coll/not-empty subscriptions)
                                               invalidate-counters)
                        :draining false))))))

(defn- drain!
  "Re-evaluates invalidated subscriptions against one snapshot.

  Delivers results after the evaluation context is closed. Changes made by
  callbacks are picked up by the next drain. Runs on the JavaFX thread and
  ignores nested drains."
  []
  (let [{:keys [subscriptions pending invalidate-counters draining]}
        @fx-observer]
    (when (and (not draining) (coll/not-empty subscriptions))
      (let [current-counters (g/invalidate-counters)
            has-pending (coll/not-empty pending)]
        (when (or has-pending
                  (not (identical? invalidate-counters current-counters)))
          (if-not (or has-pending
                      (let [invalidated?
                            (g/endpoint-invalidated-pred invalidate-counters current-counters)]
                        (coll/any? (partial read-required? pending invalidated?)
                                   subscriptions)))
            (complete-drain! pending current-counters {})
            (do
              (swap! fx-observer assoc :draining true)
              (try
                (let [[results evaluated-counters]
                      (read-batch subscriptions pending invalidate-counters)

                      delivered-values
                      (reduce deliver-value! {} results)]
                  (complete-drain! pending evaluated-counters delivered-values))
                (catch Throwable error
                  (swap! fx-observer assoc :draining false)
                  (throw error)))))))))
  nil)

(defn drain-ui!
  "Delivers changes to mounted UI subscriptions on the JavaFX thread."
  []
  {:pre [(Platform/isFxApplicationThread)
         (identical? g/*the-system* (.getRawRoot #'g/*the-system*))]}
  (error-reporting/catch-all!
    (drain!)))
