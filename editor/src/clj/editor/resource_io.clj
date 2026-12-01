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

(ns editor.resource-io
  (:require [clojure.java.io :as io]
            [dynamo.graph :as g]
            [editor.localization :as localization]
            [editor.resource :as resource]
            [internal.node :as in]
            [service.log :as log]
            [util.coll :as coll]
            [util.debug-util :as du]
            [util.path :as path]
            [util.text-util :as text-util])
  (:import [clojure.lang ArityException]
           [java.io FileNotFoundException]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn file-not-found-error [node-id label severity resource]
  (let [symlink-target-pathname (when (resource/symlink? resource)
                                  (some-> resource path/symlink-target path/absolute str))
        path (resource/proj-path resource)
        message (if symlink-target-pathname
                  (localization/message "error.resource-is-a-broken-symlink" {"resource" path "path" symlink-target-pathname})
                  (localization/message "error.resource-not-found" {"resource" path}))
        user-data (cond-> {:type :file-not-found
                           :resource resource}
                    symlink-target-pathname (assoc :symlink-target-pathname symlink-target-pathname))]
    (g/->error node-id label severity nil message user-data)))

(defn file-not-found-error? [error]
  (= :file-not-found (-> error :user-data :type)))

(defn invalid-content-error [node-id label severity resource exception]
  (g/->error node-id label severity nil
             (if-let [message (ex-message exception)]
               (localization/message "error.resource-not-loaded-with-error"
                                     {"resource" (resource/proj-path resource)
                                      "error" message})
               (localization/message "error.resource-not-loaded"
                                     {"resource" (resource/proj-path resource)}))
             {:type :invalid-content :resource resource :exception exception}))

(defn resource-load-error [node-id resource exception]
  (if-not (instance? ArityException exception)
    (invalid-content-error node-id nil :fatal resource exception)
    ;; Only callback arity errors get extension-update advice. Other illegal
    ;; arguments can come from malformed content in built-in resource types.
    (g/->error
      node-id nil :fatal nil
      (localization/message
        "error.resource-not-loaded-update-extension"
        {"resource" (resource/proj-path resource)})
      {:type :invalid-content
       :resource resource
       :exception exception})))

(defmacro with-error-translation
  "Perform body, translate io exceptions to g/errors"
  [resource node-id label & body]
  `(try
     ~@body
     (catch FileNotFoundException _e#
       (file-not-found-error ~node-id ~label :fatal ~resource))
     (catch Exception e#
       (invalid-content-error ~node-id ~label :fatal ~resource e#))))

(defn guarded-source-value [node-id resource source-value]
  (if (resource/exists? resource)
    source-value
    (file-not-found-error node-id :source-value :fatal resource)))

(defn read-source-value+sha256-hex
  "Returns the registered reader's source value and disk digest.

  Returns nil for binary placeholders and resources without a reader."
  [read-opts resource resource-type]
  (when-let [read-fn (:read-fn resource-type)]
    (when (or (not (resource/placeholder-resource-type? resource-type))
              (not (text-util/binary? resource)))
      (resource/read-source-value+sha256-hex resource #(read-fn read-opts resource %)))))

(defn resource-load-dependencies
  "Finds the resources referenced by a source-value or save-value.

  Returns :prerequisite-proj-paths and, when dependency-purview is
  :all-dependencies, :dependency-proj-paths. Load errors are in :read-error."
  [dependency-purview read-opts node-id resource resource-type source-value]
  (let [resource-metrics (:resource-metrics read-opts)

        dependency-proj-paths
        (when (and (= :all-dependencies dependency-purview)
                   (or (some? source-value)
                       (nil? (:read-fn resource-type))))
          (when-let [dependencies-fn (:dependencies-fn resource-type)]
            (try
              (du/measuring resource-metrics (resource/proj-path resource) :find-new-reload-dependencies
                (coll/not-empty (vec (dependencies-fn read-opts resource source-value))))
              (catch ArityException exception
                (log/warn :msg (format "Unable to determine dependencies for resource '%s'"
                                       (resource/proj-path resource))
                          :exception exception)
                (resource-load-error node-id resource exception))
              (catch Exception exception
                (log/warn :msg (format "Unable to determine dependencies for resource '%s', assuming none."
                                       (resource/proj-path resource))
                          :exception exception)
                nil))))

        prerequisite-result
        (when (some? source-value)
          (when-let [prerequisites-fn (:prerequisites-fn resource-type)]
            (try
              (du/measuring resource-metrics (resource/proj-path resource) :find-new-reload-dependencies
                (coll/not-empty (vec (prerequisites-fn read-opts resource source-value))))
              (catch Exception exception
                (resource-load-error node-id resource exception)))))]
    (cond
      (g/error-value? dependency-proj-paths)
      {:read-error dependency-proj-paths}

      (g/error-value? prerequisite-result)
      {:read-error prerequisite-result}

      :else
      (cond-> {}
        dependency-proj-paths (assoc :dependency-proj-paths dependency-proj-paths)
        prerequisite-result (assoc :prerequisite-proj-paths prerequisite-result)))))

(defn read-source-value!
  "Returns an unmaterialized resource node's cached source-value, or reads it
  and initializes source-value and disk-sha256 on the ShellNode. Read failures
  return an ErrorValue without caching it."
  [read-opts node-id resource evaluation-context]
  {:pre [(g/node-id? node-id)
         (resource/resource? resource)]}
  (with-error-translation resource node-id :source-value
    (let [{:keys [basis-ref]} evaluation-context
          source-value (g/raw-property-value @basis-ref node-id :source-value)]
      (if-some [cached-value (guarded-source-value node-id resource source-value)]
        cached-value
        (let [resource-type
              (resource/lookup-resource-type resource (:editable->type-ext->resource-type read-opts))]
          (when-let [[source-value disk-sha256] (read-source-value+sha256-hex read-opts resource resource-type)]
            (g/initialize-shell-properties! node-id {:source-value source-value :disk-sha256 disk-sha256} evaluation-context)
            source-value))))))

(defn evaluate-or-read-save-value!
  "Returns the node's current save-value if it is materialized, or reads its
  source-value without materializing it."
  [read-opts node-id resource {:keys [basis-ref] :as evaluation-context}]
  (if (in/shell-node? (g/node-by-id @basis-ref node-id))
    (read-source-value! read-opts node-id resource evaluation-context)
    (g/node-value node-id :save-value evaluation-context)))

(defn with-translated-error-thrown!
  "Takes a value returned from the with-error-translation macro and throws a
  suitable exception if it is an ErrorValue translated from an exception.
  Otherwise, returns the value."
  [value]
  (or (when (file-not-found-error? value)
        (let [resource (-> value :user-data :resource)
              file (io/as-file resource)
              path (.getPath file)]
          (throw (FileNotFoundException. path))))
      (when (g/error-fatal? value)
        (when-some [exception (-> value :user-data :exception)]
          (throw exception)))
      value))
