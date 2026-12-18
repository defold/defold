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

(ns editor.potential-dependencies
  (:require [dynamo.graph :as g]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.resource :as resource]
            [util.coll :as coll]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn exts?
  "Returns true for a set of file extensions and resource-kind keywords."
  [value]
  (and (set? value)
       (coll/every? #(or (string? %) (keyword? %))
                    value)))

(defn potential-dependencies?
  "Returns true for a map from classifications to sets of potential targets."
  [value]
  (and (map? value)
       (coll/every? (fn [[classification exts]]
                      (and (dependency-classifications/classification? classification)
                           (exts? exts)))
                    value)))

(defn- resolve-exts [resource-kind->exts exts]
  (coll/reduce-> exts #{}
    (fn [result ext]
      (if (string? ext)
        (conj result ext)
        (if-let [extensions (resource-kind->exts ext)]
          (into result extensions)
          (throw (IllegalArgumentException. (str "Unknown resource kind " ext))))))))

(defn- component-exts-by-kind [resource-types]
  (coll/reduce-> resource-types
    {:component-with-reference-hook #{}
     :embeddable-component #{}
     :non-overridable-component #{}
     :overridable-component #{}}
    (filter #(contains? (:tags %) :component))
    (fn [by-kind {:keys [ext tags] :as resource-type}]
      (let [kind (if (resource/overridable-resource-type? resource-type)
                   :overridable-component
                   :non-overridable-component)]
        (cond-> (update by-kind kind conj ext)
          (get-in resource-type [:tag-opts :component :alter-referenced-component-fn])
          (update :component-with-reference-hook conj ext)

          (not (contains? tags :non-embeddable))
          (update :embeddable-component conj ext))))))

(defn resolve-by-ext
  "Expands resource kinds and includes the dependencies of embedded resources.

  A project can contain both editable and non-editable instances of a type.
  Include the declarations of both when filtering candidates for a scan."
  [resource-types resource-types-non-editable resource-kind-extensions]
  (let [types
        (coll/into-> [resource-types resource-types-non-editable] []
          (mapcat coll/vals))

        resource-kind->exts
        (coll/merge resource-kind-extensions
                    (component-exts-by-kind types))

        resolve-kind-exts #(resolve-exts resource-kind->exts %)
        merge-dependencies #(coll/merge-with into %1 %2)

        direct-by-ext
        (coll/reduce-> types {}
          (fn [result {:keys [ext potential-dependencies]}]
            (let [resolved
                  (coll/map-vals resolve-kind-exts (or potential-dependencies {}))]
              (update result ext merge-dependencies resolved))))

        embedded-exts-by-ext
        (coll/reduce-> types {}
          (filter :embedded-resource-types)
          (fn [result {:keys [ext embedded-resource-types]}]
            (update result ext coll/into-set (resolve-kind-exts embedded-resource-types))))]

    ;; An embedded component can contribute references to a game object
    ;; embedded in a collection. Include each nested type once.
    (coll/reduce-kv-> embedded-exts-by-ext direct-by-ext
      (fn [result ext embedded-exts]
        (let [embedded-dependencies
              (coll/reduce-> (g/pre-traverse embedded-exts-by-ext embedded-exts get) {}
                (keep direct-by-ext)
                merge-dependencies)]
          (update result ext merge-dependencies embedded-dependencies))))))

(defn referencer-exts
  "Returns the exts that can directly refer to the targets."
  [potential-dependencies-by-ext selected-classifications target-exts]
  (coll/reduce-kv-> potential-dependencies-by-ext #{}
    (fn [result ext potential-dependencies]
      (if (coll/any?
            (fn [classification]
              (when-let [exts (potential-dependencies classification)]
                (coll/any? exts target-exts)))
            selected-classifications)
        (conj result ext)
        result))))

(defn transitive-referencer-exts
  "Returns the exts that can directly or transitively refer to the targets."
  [potential-dependencies-by-ext selected-classifications target-exts]
  (let [referencer-exts-by-ext
        (coll/reduce-kv-> potential-dependencies-by-ext {}
          (fn [result ext potential-dependencies]
            (coll/reduce-> selected-classifications result
              (mapcat potential-dependencies)
              (fn [result target-ext]
                (update result target-ext coll/conj-set ext)))))

        direct-referencer-exts
        (coll/into-> target-exts #{}
          (mapcat referencer-exts-by-ext))]
    (set (g/pre-traverse referencer-exts-by-ext direct-referencer-exts get))))
