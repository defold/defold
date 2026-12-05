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
  (if (or (resource/exists? resource)
          (and (file-not-found-error? source-value)
               (= resource (get-in source-value [:user-data :resource]))))
    source-value
    (file-not-found-error node-id :source-value :fatal resource)))

(defn read-source-value+disk-sha256
  "Returns the registered reader's source value and disk digest.

  Returns a pair on success, an ErrorValue on failure, or nil when the resource
  has no reader. Both values are nil for binary placeholders."
  [read-opts node-id resource resource-type]
  (if-let [read-fn (:read-fn resource-type)]
    (try
      (du/measuring (:resource-metrics read-opts) (resource/proj-path resource) :read-source-value
        (if (and (resource/placeholder-resource-type? resource-type)
                 (text-util/binary? resource))
          (coll/pair nil nil)
          (let [[source-value _disk-sha256 :as read-result]
                (resource/read-source-value+sha256-hex resource #(read-fn read-opts resource %))]
            (if (g/error-value? source-value)
              source-value
              read-result))))
      (catch FileNotFoundException _
        (file-not-found-error node-id nil :fatal resource))
      (catch Exception exception
        (log/warn :msg (format "Unable to read resource '%s'" (resource/proj-path resource)) :exception exception)
        (resource-load-error node-id resource exception)))
    ;; Since we won't read the file at this time, we can't rely on the
    ;; FileNotFoundException being thrown by the read attempt. Instead, we
    ;; explicitly check that the file exists, which will follow symlinks.
    (when (and (resource/stateful-resource-type? resource-type)
               (resource/symlink? resource)
               (not (resource/exists? resource)))
      (file-not-found-error node-id nil :fatal resource))))

(defn dependency-proj-paths [read-opts node-id resource resource-type source-value]
  (when (or (some? source-value)
            (nil? (:read-fn resource-type)))
    (when-let [dependencies-fn (:dependencies-fn resource-type)]
      (try
        (du/measuring (:resource-metrics read-opts) (resource/proj-path resource) :find-new-reload-dependencies
          (coll/not-empty (vec (dependencies-fn read-opts resource source-value))))
        (catch ArityException exception
          (log/warn :msg (format "Unable to determine dependencies for resource '%s'" (resource/proj-path resource))
                    :exception exception)
          (resource-load-error node-id resource exception))
        (catch Exception exception
          (log/warn :msg (format "Unable to determine dependencies for resource '%s', assuming none." (resource/proj-path resource))
                    :exception exception)
          nil)))))

(defn prerequisite-proj-paths [read-opts node-id resource resource-type source-value]
  (when (some? source-value)
    (when-let [prerequisites-fn (:prerequisites-fn resource-type)]
      (try
        (du/measuring (:resource-metrics read-opts) (resource/proj-path resource) :find-new-reload-dependencies
          (coll/not-empty (vec (prerequisites-fn read-opts resource source-value))))
        (catch Exception exception
          (resource-load-error node-id resource exception))))))

(defn dependency-results->dependency-info [dependencies prerequisites]
  (cond
    (g/error-value? dependencies)
    {:dependency-error dependencies}

    (g/error-value? prerequisites)
    {:dependency-error prerequisites}

    :else
    (cond-> {}
      dependencies (assoc :dependency-proj-paths dependencies)
      prerequisites (assoc :prerequisite-proj-paths prerequisites))))

(defn resource-load-dependencies
  "Finds the resources referenced by a source-value or save-value.

  Returns :prerequisite-proj-paths and :dependency-proj-paths when present.
  Discovery failures are returned in :dependency-error."
  [read-opts node-id resource resource-type source-value]
  (dependency-results->dependency-info
    (dependency-proj-paths read-opts node-id resource resource-type source-value)
    (prerequisite-proj-paths read-opts node-id resource resource-type source-value)))

(defn evaluate-or-read-save-value!
  "Returns the node's current save-value if it is materialized, or reads its
  source-value without materializing it."
  [node-id {:keys [basis-ref] :as evaluation-context}]
  (if-not (g/shell-node? (g/node-by-id @basis-ref node-id))
    (g/node-value node-id :save-value evaluation-context)
    ;; A dry run traces graph dependencies and can return nil for an uncached
    ;; output. Callers need the decoded file contents here, so read the shell
    ;; with the live caches and record its disk state for later materialization.
    (g/node-value node-id :source-value (g/live-run-evaluation-context evaluation-context))))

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
