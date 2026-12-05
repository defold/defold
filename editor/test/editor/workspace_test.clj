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

(ns editor.workspace-test
  (:require [clojure.test :refer [deftest is]]
            [dynamo.graph :as g]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.test-support :refer [with-clean-system]]
            [util.fn :as fn]))

;; Explicit and inferred stateless types must reject each callback that can
;; establish disk state. Resource-sync relies on invalidation alone for them.
(deftest stateless-resource-type-registration-test
  (with-clean-system
    (let [workspace
          (workspace/make-workspace "test/resources/empty_project" {} {} test-util/localization)]
      (doseq [registration
              [{:ext "implicit"}
               {:ext "explicit" :stateless? true :load-fn fn/constantly-nil}]

              callback [:read-fn :write-fn]]
        (test-util/check-thrown-with-data!
          #(= callback (:callback %))
          (workspace/register-resource-type workspace (assoc registration callback fn/constantly-nil)))))))

;; Replacing read options picks up resource types registered since the first
;; lookup in the transaction and makes them available to subsequent readers.
(deftest read-opts-tx-cache-policy-test
  (with-clean-system
    (let [workspace (test-util/setup-workspace! "test/resources/empty_project")

          resource-node-type
          (fn resource-node-type [evaluation-context tx-cache-policy]
            (get-in (workspace/evaluation-context-read-opts! workspace evaluation-context tx-cache-policy)
                    [:editable->type-ext->resource-type true "registered" :node-type]))]
      (g/transact
        [(g/callback-ec
           (fn before-registration [evaluation-context]
             (is (nil? (resource-node-type evaluation-context :tx-cache/reuse)))))
         (workspace/register-resource-type workspace
           :ext "registered"
           :node-type resource-node/ResourceNode)
         (g/callback-ec
           (fn after-registration [evaluation-context]
             (is (nil? (resource-node-type evaluation-context :tx-cache/reuse)))
             (is (= resource-node/ResourceNode
                    (resource-node-type evaluation-context :tx-cache/replace)))
             (is (= resource-node/ResourceNode
                    (resource-node-type evaluation-context :tx-cache/reuse)))))]))))
