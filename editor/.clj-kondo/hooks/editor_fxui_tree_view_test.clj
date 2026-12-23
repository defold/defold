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

(ns hooks.editor-fxui-tree-view-test
  (:require [hooks.integration-test-util :as test-util]))

(defn with-search [{:keys [node]}]
  (let [[_ root search & body] (:children node)]
    {:node (test-util/let-node
             (test-util/implicit-binding-nodes '{tree nil} body)
             [(test-util/body-with-preserved-nodes [root search] body)])}))

(defn with-matched-tree [{:keys [node]}]
  (let [[_ root search query & body] (:children node)]
    {:node (test-util/let-node
             (test-util/implicit-binding-nodes '{tree nil field nil} body)
             [(test-util/body-with-preserved-nodes [root search query] body)])}))
