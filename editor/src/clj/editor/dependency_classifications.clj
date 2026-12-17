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

(ns editor.dependency-classifications
  (:require [clojure.string :as string]
            [util.coll :as coll]
            [util.eduction :as e]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(def all
  "The set of all dependency classifications."
  #{:dependency
    :editor-dependency
    :editor-prerequisite})

(defn classification?
  "Returns true if the supplied value is a classification that can be applied to
  a proj-path in a dependency-classifications map."
  [value]
  (contains? all value))

(defn classifications-set?
  "Returns true if value is a set of valid dependency classifications."
  [value]
  (and (set? value)
       (coll/every? classification? value)))

(defn dependency-classifications?
  "Returns true for a map from proj-paths to non-empty classification sets."
  [value]
  (and (map? value)
       (coll/every?
         (fn [[proj-path classifications-set]]
           ;; Lookups require project-rooted keys. Preserve broken references
           ;; such as "/objects/" so loading can diagnose missing prerequisites.
           (and (string? proj-path)
                (string/starts-with? proj-path "/")
                (classifications-set? classifications-set)
                (coll/not-empty classifications-set)))
         value)))

(defn scan
  "Calls a resource type's :dependencies-fn and validates its result.

  Validate each result before merging, since a merge can hide a nil result
  or an empty classification set."
  [read-opts dependencies-fn owner-resource source-value]
  (let [result (dependencies-fn read-opts owner-resource source-value)]
    (if (dependency-classifications? result)
      result
      (throw (IllegalArgumentException.
               "Expected :dependencies-fn to return a map from proj-paths starting with '/' to non-empty sets of dependency classification keywords.")))))

(defn add
  "Adds the supplied classification to each proj-path in proj-paths.

  Returns the updated map with all existing classifications preserved."
  [dependency-classifications classification proj-paths]
  (coll/reduce-> proj-paths dependency-classifications
    (fn [result proj-path]
      (update result proj-path coll/conj-set classification))))

(defn select
  "Returns a reducible of proj-paths matching any selected classification.

  Pass dependency-classifications/all to select every path or #{} for none.
  Consume the result with into or reduce with an initial value."
  [dependency-classifications selected-classifications]
  {:pre [(classifications-set? selected-classifications)]}
  (cond
    (or (coll/empty? dependency-classifications)
        (coll/empty? selected-classifications))
    e/empty-eduction

    (= all selected-classifications)
    (coll/keys dependency-classifications)

    :else
    (coll/into-> dependency-classifications :eduction
      (keep (fn [[proj-path classifications-set]]
              (when (coll/some selected-classifications classifications-set)
                proj-path))))))
