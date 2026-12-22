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

(ns editor.editor-extensions
  (:require [cljfx.api :as fx]
            [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.set :as set]
            [clojure.stacktrace :as stacktrace]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.async :as ea]
            [editor.code.data :as data]
            [editor.code.script-annotations :as script-annotations]
            [editor.console :as console]
            [editor.defold-project :as project]
            [editor.editor-extensions.actions :as actions]
            [editor.editor-extensions.coerce :as coerce]
            [editor.editor-extensions.commands :as commands]
            [editor.editor-extensions.error-handling :as error-handling]
            [editor.editor-extensions.graph :as graph]
            [editor.editor-extensions.http-server :as ext.http-server]
            [editor.editor-extensions.image :as ext.image]
            [editor.editor-extensions.localization :as ext.localization]
            [editor.editor-extensions.panes :as ext.panes]
            [editor.editor-extensions.prefs-functions :as prefs-functions]
            [editor.editor-extensions.runtime :as rt]
            [editor.editor-extensions.tile-map :as tile-map]
            [editor.editor-extensions.ui-components :as ui-components]
            [editor.editor-extensions.zip :as zip]
            [editor.editor-extensions.zlib :as zlib]
            [editor.error-reporting :as error-reporting]
            [editor.fs :as fs]
            [editor.future :as future]
            [editor.graph-util :as gu]
            [editor.handler :as handler]
            [editor.library :as library]
            [editor.localization :as localization]
            [editor.os :as os]
            [editor.prefs :as prefs]
            [editor.process :as process]
            [editor.resource :as resource]
            [editor.system :as system]
            [editor.ui :as ui]
            [editor.util :as util]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [util.coll :as coll]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.http-client :as http]
            [util.http-server :as http-server]
            [util.path :as path])
  (:import [clojure.lang IDeref Murmur3]
           [com.dynamo.bob Platform]
           [com.dynamo.bob.bundle BundleHelper]
           [com.dynamo.bob.util Library$Result]
           [java.io InputStream PrintStream PushbackReader]
           [java.net URI]
           [java.nio.file FileAlreadyExistsException Files NotDirectoryException Path]
           [java.util HashSet]
           [java.util.concurrent ExecutionException]
           [org.apache.commons.io FilenameUtils]
           [org.luaj.vm2 LuaError LuaFunction LuaString LuaTable LuaValue Prototype]))

(set! *warn-on-reflection* true)

(defn ext-state
  "Returns an extension state, a map with the following keys:
    :reload-resources!     0-arg function used to reload resources
    :display-output!       2-arg function used to display extension-related
                           output to the user, where args are:
                             type    output type, :err or :out
                             msg     string message, may be multiline
    :project-prototypes    vector of project-owned editor script Prototypes
    :library-prototypes    vector of library-provided editor script Prototypes
    :project-reload-signature
                           hash of project editor script paths and lines when
                           the runtime was last reloaded
    :library-reload-signature
                           hash of library editor script paths and lines when
                           the runtime was last reloaded
    :rt                    editor script runtime
    :all                   map of module function keyword to a vector of tuples:
                             path      proj-path of an editor script
                             lua-fn    LuaFunction identified by the keyword
    :hooks                 exists only when '/hooks.editor_script' exists, a map
                           from module function keyword to LuaFunction"
  [project evaluation-context]
  (-> project
      (g/node-value :editor-extensions evaluation-context)
      (g/user-data :state)))

(defn- execute-all-top-level-functions
  "Returns reducible that executes all specified top-level editor script fns

  Args:
    state         editor extensions state
    fn-keyword    keyword identifying the editor script function
    opts          Clojure data structure that will be coerced to Lua

  Returns a vector of path+ret tuples, removing all results that threw
  exception, where:
    path    a proj-path of the editor script, string
    ret     a Lua data structure returned from function in that file"
  [state fn-keyword opts evaluation-context]
  (let [{:keys [rt all]} state
        lua-opts (rt/->lua opts)
        label (name fn-keyword)]
    (eduction
      (keep (fn [[path lua-fn]]
              (when-let [lua-ret (error-handling/try-with-extension-exceptions
                                   :rt rt
                                   :label (str label " in " path)
                                   :catch nil
                                   (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} lua-fn lua-opts))]
                (when-not (rt/coerces-to? rt coerce/null lua-ret)
                  [path lua-ret]))))
      (get all fn-keyword))))

(defn- unwrap-error-values [arr]
  (mapv #(cond-> % (g/error? %) :value) arr))

(g/defnk produce-project-reload-signature [project-reload-signatures]
  (Murmur3/hashUnordered project-reload-signatures))

(g/defnk produce-library-reload-signature [library-reload-signatures]
  (Murmur3/hashUnordered library-reload-signatures))

(g/defnode EditorExtensions
  (input project-prototypes g/Any :array :substitute unwrap-error-values)
  (input library-prototypes g/Any :array :substitute unwrap-error-values)
  (input project-reload-signatures g/Int :array :substitute gu/array-subst-remove-errors)
  (input library-reload-signatures g/Int :array :substitute gu/array-subst-remove-errors)
  (output project-prototypes g/Any (gu/passthrough project-prototypes))
  (output library-prototypes g/Any (gu/passthrough library-prototypes))
  (output project-reload-signature g/Int :cached produce-project-reload-signature)
  (output library-reload-signature g/Int :cached produce-library-reload-signature))

(defn make []
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (g/make-node EditorExtensions)))))

;; region script API

(defn- make-ext-get-fn [project localization]
  (rt/lua-fn ext-get [{:keys [rt evaluation-context]} lua-node-id-or-path lua-property]
    (let [unresolved-editor-lookup (rt/->clj rt graph/unresolved-editor-lookup-coercer lua-node-id-or-path)
          property (rt/->clj rt coerce/string lua-property)
          editor-lookup (graph/resolve-unresolved-editor-lookup unresolved-editor-lookup project evaluation-context)
          getter (graph/ext-value-getter editor-lookup property project evaluation-context)]
      (if getter
        (let [result (getter)]
          (if (g/error-value? result)
            (throw (LuaError. (str "Can't get \"" property "\" property: " (localization (g/error-message result)))))
            result))
        (throw (LuaError. (str (if (resource/resource? editor-lookup)
                                 (resource/proj-path editor-lookup)
                                 (name (graph/node-id->type-keyword (graph/editor-lookup->node-id editor-lookup) evaluation-context)))
                               " has no \""
                               property
                               "\" property")))))))

(defn- make-ext-can-get-fn [project]
  (rt/lua-fn ext-can-get [{:keys [rt evaluation-context]} lua-node-id-or-path lua-property]
    (let [unresolved-editor-lookup (rt/->clj rt graph/unresolved-editor-lookup-coercer lua-node-id-or-path)
          property (rt/->clj rt coerce/string lua-property)
          editor-lookup (graph/resolve-unresolved-editor-lookup unresolved-editor-lookup project evaluation-context)]
      (some? (graph/ext-value-getter editor-lookup property project evaluation-context)))))

(defn- make-ext-properties-fn [project]
  (rt/lua-fn ext-properties [{:keys [rt evaluation-context]} lua-node-id-or-path]
    (let [unresolved-editor-lookup (rt/->clj rt graph/unresolved-editor-lookup-coercer lua-node-id-or-path)
          editor-lookup (graph/resolve-unresolved-editor-lookup unresolved-editor-lookup project evaluation-context)]
      (graph/ext-readable-properties editor-lookup project evaluation-context))))

(defn- make-ext-can-set-fn [project]
  (rt/lua-fn ext-can-set [{:keys [rt evaluation-context]} lua-node-id-or-path lua-property]
    (let [unresolved-editor-lookup (rt/->clj rt graph/unresolved-editor-lookup-coercer lua-node-id-or-path)
          property (rt/->clj rt coerce/string lua-property)
          editor-lookup (graph/resolve-unresolved-editor-lookup unresolved-editor-lookup project evaluation-context)]
      (and (not (resource/resource? editor-lookup))
           (some? (graph/ext-lua-value-setter (graph/editor-lookup->node-id editor-lookup) property rt project evaluation-context))))))

(def ^:private created-resources-coercer
  (coerce/vector-of
    (coerce/one-of
      graph/resource-path-coercer
      (coerce/hash-map :req {1 graph/resource-path-coercer}
                       :opt {2 coerce/string}
                       :extra-keys false))
    :min-count 1))

(defn- make-ext-create-resources-fn [project reload-resources!]
  (rt/suspendable-lua-fn ext-create-resources [{:keys [rt evaluation-context]} lua-created-resources]
    (let [created-resource-infos (mapv (fn [proj-path-or-opts-map]
                                         (if (string? proj-path-or-opts-map)
                                           {1 proj-path-or-opts-map}
                                           proj-path-or-opts-map))
                                       (rt/->clj rt created-resources-coercer lua-created-resources))
          workspace (project/workspace project evaluation-context)
          basis @(:basis-ref evaluation-context)
          project-dir (workspace/project-directory basis workspace)
          resource-types (resource/resource-types-by-type-ext basis workspace :editable)
          type-ext->template (fn/memoize
                               (fn type-ext->template [ext]
                                 (or (workspace/template basis workspace (get resource-types ext)) "")))]
      (-> (future/io
            (let [root-path (path/real project-dir)
                  path+contents (mapv (fn [{proj-path 1 content 2}]
                                        (let [file-path (path/normalized (str root-path proj-path))]
                                          (when-not (.startsWith file-path root-path)
                                            (throw (LuaError. (str "Can't create " proj-path ": outside of project directory"))))
                                          (when (path/exists? file-path)
                                            (if (path/directory? file-path)
                                              (throw (LuaError. (str "Directory already exists in place of file: " proj-path)))
                                              (throw (LuaError. (str "Resource already exists: " proj-path)))))
                                          (let [content (or content
                                                            (let [file-name (str (.getFileName file-path))
                                                                  base-name (FilenameUtils/removeExtension file-name)
                                                                  type-ext (string/lower-case (FilenameUtils/getExtension file-name))]
                                                              (workspace/replace-template-name (type-ext->template type-ext) base-name)))]
                                            (coll/pair file-path content))))
                                      created-resource-infos)]
              (->> path+contents
                   (e/map key)
                   (frequencies)
                   (run! (fn [[path frequency]]
                           (when (< 1 frequency)
                             (throw (LuaError. (str "Resource repeated more than once: /" (string/replace (str (.relativize root-path path)) \\ \/))))))))
              (run! (fn [[file-path content]]
                      (path/create-parent-directories! file-path)
                      (spit file-path content))
                    path+contents)))
          (future/then (fn [_] (reload-resources!)))
          (future/then
            (fn [_]
              (ea/let-ec [{:keys [basis-ref]} evaluation-context

                          invalid-proj-paths
                          (coll/into-> created-resource-infos []
                            (keep (fn [{proj-path 1}]
                                    (when-let [node-id (project/get-resource-node project proj-path evaluation-context)]
                                      (g/materialize-node! node-id evaluation-context)
                                      (when (g/defective? @basis-ref node-id)
                                        proj-path)))))]

                (rt/and-refresh-execution-context
                  (when-let [invalid-proj-paths (coll/not-empty invalid-proj-paths)]
                    (LuaError. (str "Created resources are invalid: " (coll/join-to-string ", " invalid-proj-paths))))))))))))

(defn- make-ext-create-directory-fn [project reload-resources!]
  (rt/suspendable-lua-fn ext-create-directory [{:keys [rt evaluation-context]} lua-proj-path]
    (let [^String proj-path (rt/->clj rt graph/resource-path-coercer lua-proj-path)
          {:keys [basis-ref]} evaluation-context
          workspace (project/workspace project evaluation-context)
          root-path (-> (workspace/project-directory @basis-ref workspace)
                        (path/real))
          dir-path (-> (str root-path proj-path)
                       (path/normalized))]
      (if (.startsWith dir-path root-path)
        (try
          (path/create-directories! dir-path)
          (future/then (reload-resources!) rt/and-refresh-execution-context)
          (catch FileAlreadyExistsException e
            (throw (LuaError. (str "File already exists: " (.getMessage e)))))
          (catch Exception e
            (throw (LuaError. ^String (or (.getMessage e) (.getSimpleName (class e)))))))
        (throw (LuaError. (str "Can't create " dir-path ": outside of project directory")))))))

(defn- make-ext-delete-directory-fn [project reload-resources!]
  (rt/suspendable-lua-fn ext-delete-directory [{:keys [rt evaluation-context]} lua-proj-path]
    (let [{:keys [basis-ref]} evaluation-context
          proj-path (rt/->clj rt graph/resource-path-coercer lua-proj-path)
          workspace (project/workspace project evaluation-context)
          root-path (-> (workspace/project-directory @basis-ref workspace)
                        (path/real))
          dir-path (-> (str root-path proj-path)
                       (path/normalized))
          protected-paths (mapv #(.resolve root-path ^String %)
                                [".git"
                                 ".internal"])]
      (cond
        (not (.startsWith dir-path root-path))
        (throw (LuaError. (str "Can't delete " dir-path ": outside of project directory")))

        (= (.getNameCount dir-path) (.getNameCount root-path))
        (throw (LuaError. "Can't delete the project directory itself"))

        (coll/any? #(.startsWith dir-path ^Path %) protected-paths)
        (throw (LuaError. (str "Can't delete " dir-path ": protected by editor")))

        :else
        (try
          (when (fs/delete-path-directory! dir-path)
            (future/then (reload-resources!) rt/and-refresh-execution-context))
          (catch NotDirectoryException e
            (throw (LuaError. (str "Not a directory: " (.getMessage e)))))
          (catch Exception e
            (throw (LuaError. (str (.getMessage e))))))))))

(defn- make-ext-external-file-attributes-fn [^Path project-path]
  (rt/suspendable-lua-fn ext-external-file-attributes [{:keys [rt]} lua-path]
    (let [^String path-str (rt/->clj rt coerce/string lua-path)
          path (.normalize (.resolve project-path path-str))]
      (future/io
        (if (path/exists? path)
          (let [attrs (path/attributes path)]
            {:path (str (path/real path))
             :exists true
             :is_file (.isRegularFile attrs)
             :is_directory (.isDirectory attrs)})
          {:path (str path)
           :exists false
           :is_file false
           :is_directory false})))))

(defn- make-ext-resource-attributes-fn [project]
  (rt/lua-fn ext-resource-attributes [{:keys [rt evaluation-context]} lua-resource-path]
    (let [{:keys [basis-ref]} evaluation-context
          proj-path (rt/->clj rt graph/resource-path-coercer lua-resource-path)
          workspace (project/workspace project evaluation-context)]
      (if-let [resource (workspace/find-resource @basis-ref workspace proj-path)]
        (let [source-type (resource/source-type resource)]
          {:exists true
           :is_file (= :file source-type)
           :is_directory (= :folder source-type)})
        {:exists false
         :is_file false
         :is_directory false}))))

(def ^:private resource-children-args-coercer
  (coerce/regex :resource-path graph/resource-path-coercer))

(defn- make-ext-resource-children-fn [project]
  (rt/varargs-lua-fn ext-resource-children [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [resource-path]} (rt/->clj rt resource-children-args-coercer varargs)
          {:keys [basis-ref]} evaluation-context
          workspace (project/workspace project evaluation-context)
          resource (workspace/find-resource @basis-ref workspace resource-path)]
      (when-not resource
        (throw (LuaError. (str resource-path " not found"))))
      (mapv resource/proj-path (resource/children resource)))))

(def ^:private empty-lua-string
  (rt/->lua ""))

(def execute-last-arg-coercer
  (coerce/one-of
    coerce/string
    (coerce/hash-map :opt {:reload_resources coerce/boolean
                           :out (coerce/enum :capture :discard :pipe)
                           :err (coerce/enum :stdout :discard :pipe)})))

(defn- make-ext-execute-fn [^Path project-path reload-resources!]
  (rt/suspendable-lua-fn ext-execute [{:keys [rt]} & lua-args]
    (when (coll/empty? lua-args)
      (throw (LuaError. "No arguments provided to editor.execute()")))
    (let [last-arg (rt/->clj rt execute-last-arg-coercer (last lua-args))
          butlast-args (mapv #(rt/->clj rt coerce/string %) (butlast lua-args))
          options-provided (map? last-arg)
          cmd+args (if options-provided butlast-args (conj butlast-args last-arg))
          options (if options-provided last-arg {})
          err (:err options :pipe)
          out (:out options :pipe)
          reload (:reload_resources options true)
          ^Process p (apply process/start!
                            {:dir (.toFile project-path)
                             :out (if (= out :capture) :pipe out)
                             :err err}
                            cmd+args)
          maybe-output-future (when (= :capture out)
                                (future/io
                                  (or (process/capture! (process/out p))
                                      empty-lua-string)))
          out-future (when (= :pipe out)
                       (actions/input-stream->console (process/out p) (rt/stdout rt)))
          err-future (when (= :pipe err)
                       (actions/input-stream->console (process/err p) (rt/stderr rt)))]
      (-> (.onExit p)
          (cond-> out-future (future/then (fn [_] out-future))
            err-future (future/then (fn [_] err-future)))
          (future/then
            (fn [_]
              (let [exit-code (.exitValue p)]
                (when-not (zero? exit-code)
                  (throw (LuaError. (format "Command \"%s\" exited with code %s"
                                            (coll/join-to-string " " cmd+args)
                                            exit-code)))))))
          (cond-> maybe-output-future
            (future/then (fn [_] maybe-output-future))

            reload
            (future/then
              (fn [result]
                (future/then
                  (reload-resources!)
                  (fn [_] (rt/and-refresh-execution-context result))))))))))

(def bob-options-coercer
  (let [scalar-coercer (coerce/one-of coerce/string coerce/boolean coerce/integer)]
    (coerce/map-of
      (coerce/wrap-transform coerce/string string/replace \_ \-)
      (coerce/one-of scalar-coercer (coerce/vector-of scalar-coercer)))))

(def bob-options-or-command-coercer
  (coerce/one-of coerce/string bob-options-coercer))

(defn- make-ext-bob-fn [invoke-bob!]
  (rt/suspendable-lua-fn bob [{:keys [rt]} & lua-args]
    (let [[options commands] (if (coll/empty? lua-args)
                               [{} []]
                               (let [options-or-command (rt/->clj rt bob-options-or-command-coercer (first lua-args))
                                     first-arg-is-command (string? options-or-command)
                                     options (if first-arg-is-command {} options-or-command)
                                     commands (into (if first-arg-is-command [options-or-command] [])
                                                    (map #(rt/->clj rt coerce/string %))
                                                    (rest lua-args))]
                                 [options commands]))]
      (invoke-bob! options commands))))

(defn- ensure-file-path-in-project-directory
  ^Path [^Path project-path ^String file-name]
  (let [normalized-path (.normalize (.resolve project-path file-name))]
    (if (.startsWith normalized-path project-path)
      normalized-path
      (throw (LuaError. (str "Can't access " file-name ": outside of project directory"))))))

(defn- make-ext-remove-file-fn [project-path reload-resources!]
  (rt/suspendable-lua-fn ext-remove-file [{:keys [rt]} lua-file-name]
    (let [file-name (rt/->clj rt coerce/string lua-file-name)
          file-path (ensure-file-path-in-project-directory project-path file-name)]
      (when-not (path/exists? file-path)
        (throw (LuaError. (str "No such file or directory: " file-name))))
      (Files/delete file-path)
      (future/then (reload-resources!) rt/and-refresh-execution-context))))

(def transaction-steps-coercer
  (coerce/vector-of
    (coerce/wrap-with-pred coerce/userdata #(= :transaction-step (:type (meta %))) "is not a transaction step")
    :min-count 1))

(def ^:private ext-transact
  (rt/suspendable-lua-fn ext-transact [{:keys [rt]} lua-txs]
    (let [txs (rt/->clj rt transaction-steps-coercer lua-txs)
          f (future/make)
          transact (bound-fn* g/transact)]
      (fx/on-fx-thread
        (try
          (transact txs)
          (when-let [scene (ui/main-scene)]
            (ui/user-data! scene ::ui/refresh-requested? true))
          (future/complete! f (rt/and-refresh-execution-context nil))
          (catch Throwable ex (future/fail! f ex))))
      f)))

(defn- make-ext-tx-set-fn [project]
  (rt/lua-fn ext-tx-set [{:keys [rt evaluation-context]} lua-node-id-or-path lua-property lua-value]
    (let [unresolved-editor-lookup (rt/->clj rt graph/unresolved-editor-lookup-coercer lua-node-id-or-path)
          node-id (graph/non-defective-unresolved-editor-lookup->node-id unresolved-editor-lookup project evaluation-context)
          property (rt/->clj rt coerce/string lua-property)
          setter (graph/ext-lua-value-setter node-id property rt project evaluation-context)]
      ;; Dynamic property resolution can discover a defective resource.
      (graph/non-defective-unresolved-editor-lookup->node-id unresolved-editor-lookup project evaluation-context)
      (if setter
        (do
          (graph/editable-unresolved-editor-lookup->node-id unresolved-editor-lookup project evaluation-context)
          (-> (setter lua-value)
              (with-meta {:type :transaction-step})
              (rt/wrap-userdata "editor.tx.set(...)")))
        (throw (LuaError. (format "Can't set property \"%s\" of %s"
                                  property
                                  (name (graph/node-id->type-keyword node-id evaluation-context)))))))))

(defn- make-ext-save-fn [save!]
  (rt/suspendable-lua-fn ext-save [_]
    (future/then (save!) rt/and-refresh-execution-context)))

(defn- make-ext-fetch-libraries-fn [fetch-libraries! localization-state]
  (rt/suspendable-lua-fn ext-fetch-libraries [_]
    (future/then
      (fetch-libraries!)
      (fn [[lib-results reload-succeeded]]
        (rt/and-refresh-execution-context
          (if-not reload-succeeded
            (LuaError. "Reload failed")
            (let [error-messages (coll/into-> lib-results []
                                   (filter Library$Result/.problem)
                                   (map library/result-message))]
              (when (coll/not-empty error-messages)
                (LuaError. ^String (localization-state (localization/join "\n" error-messages)))))))))))

(def ^:private open-resource-args-coercer
  (coerce/regex :resource-path graph/resource-path-coercer
                :rest :? [:view (coerce/enum :code :text :scene :html :form)
                          :args :? coerce/untouched]))

(defn- make-open-resource-fn [workspace open-resource!]
  (rt/suspendable-varargs-lua-fn open-resource [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [resource-path]
           {:keys [view args]} :rest} (rt/->clj rt open-resource-args-coercer varargs)
          resource (workspace/find-resource @(:basis-ref evaluation-context) workspace resource-path)]
      (if-not (and resource (resource/exists? resource) (resource/openable? resource))
        (throw (LuaError. (format "Resource '%s' could not be opened" resource-path)))
        (if-not view
          (open-resource! resource {})
          (let [view-type (or (coll/first-where #(= view (:id %)) (workspace/resource-view-types resource))
                              (throw (LuaError. (format "Resource '%s' does not support the '%s' view" resource-path (name view)))))
                view-opts (if-not args
                            {}
                            (if-let [args-coercer (:open-resource-args-coercer view-type)]
                              (rt/->clj rt args-coercer args)
                              (throw (LuaError. (format "The '%s' view does not accept open-resource args" (name view))))))]
            (open-resource! resource (assoc view-opts :selected-view-type view-type))))))))

(def ext-browse-fn
  (rt/suspendable-lua-fn browse [{:keys [rt]} lua-string]
    (let [s (rt/->clj rt coerce/string lua-string)]
      (future/io
        (try
          (.browse ui/desktop (URI. s))
          (catch Throwable e
            (throw (LuaError. ^String (ex-message e)))))))))

(def ext-open-external-file-fn
  (rt/suspendable-lua-fn open-external-file [{:keys [rt]} lua-string]
    (let [file-name (rt/->clj rt coerce/string lua-string)]
      (future/io
        (try
          (.open ui/desktop (io/file file-name))
          (catch Throwable e
            (throw (LuaError. ^String (ex-message e)))))))))

;; region json

(def json-decode-options-coercer
  (coerce/hash-map :opt {:all coerce/boolean}))

(def ext-json-decode
  (letfn [(decode [^LuaString lua-string opts]
            (with-open [r (-> lua-string .toInputStream io/reader (PushbackReader. 64))]
              (if (:all opts)
                (let [eof-value r]
                  (loop [acc (transient [])]
                    (let [ret (json/read r :eof-error? false :eof-value eof-value)]
                      (if (identical? ret eof-value)
                        (persistent! acc)
                        (recur (conj! acc ret))))))
                (json/read r))))]
    (rt/lua-fn ext-json-decode
      ([_ lua-string]
       (decode lua-string nil))
      ([{:keys [rt]} lua-string lua-options]
       (decode lua-string (rt/->clj rt json-decode-options-coercer lua-options))))))

(def ext-json-encode
  (rt/lua-fn ext-json-decode
    ([{:keys [rt]} lua-value]
     (json/write-str (rt/->clj rt ext.http-server/json-value-coercer lua-value)))))

;; endregion

(def ext-project-binary-name
  (rt/lua-fn ext-project-binary-name [{:keys [rt]} lua-string]
    (BundleHelper/projectNameToBinaryName (rt/->clj rt coerce/string lua-string))))

(def ext-pprint
  (let [write-indent! (fn write-indent! [^PrintStream out ^long indent]
                        (loop [i 0]
                          (when-not (= i indent)
                            (.print out "  ")
                            (recur (inc i)))))]
    (rt/lua-fn ext-pprint [{:keys [rt]} & lua-values]
      (let [out (rt/stdout rt)]
        (run! (fn pprint
                ([v]
                 (pprint v 0 (HashSet.))
                 (.println out))
                ([^LuaValue v ^long indent ^HashSet seen]
                 (condp instance? v
                   LuaTable (if (.add seen v)
                              (let [array-length (.rawlen v)
                                    empty (and (zero? array-length)
                                               (.isnil (.arg1 (.next v LuaValue/NIL))))]
                                (if empty
                                  ;; for empty tables, print identity after closing brace
                                  (doto out
                                    (.print "{} --[[0x")
                                    (.print (Integer/toHexString (.hashCode v)))
                                    (.print "]]"))
                                  (do (.print out "{ --[[0x")
                                      (.print out (Integer/toHexString (.hashCode v)))
                                      (.println out "]]")
                                      (let [indent (inc indent)]
                                        ;; write array part
                                        (when (pos? array-length)
                                          (loop [i 1]
                                            (when-not (< array-length i)
                                              (write-indent! out indent)
                                              (pprint (.get v i) indent seen)
                                              (when-not (= i array-length)
                                                (.println out ","))
                                              (recur (inc i)))))
                                        ;; write hash part
                                        (loop [prev-k LuaValue/NIL
                                               prefix-with-comma (pos? array-length)]
                                          (let [kv-varargs (.next v prev-k)
                                                k (.arg1 kv-varargs)]
                                            (when-not (.isnil k)
                                              ;; skip array keys
                                              (if (and (.isint k) (<= (.toint k) array-length))
                                                (recur k prefix-with-comma)
                                                (do
                                                  (when prefix-with-comma
                                                    (.println out ","))
                                                  (write-indent! out indent)
                                                  (if (and (.isstring k)
                                                           (re-matches #"^[a-zA-Z_][a-zA-Z0-9_]*$" (str k)))
                                                    (.print out (str k))
                                                    (do
                                                      (.print out "[")
                                                      (pprint k indent seen)
                                                      (.print out "]")))
                                                  (.print out " = ")
                                                  (pprint (.arg kv-varargs 2) indent seen)
                                                  ;; wrap `true` in boolean so that the loop compiles, otherwise it complains
                                                  ;; about java.lang.Boolean not matching primitive boolean ¯\_(ツ)_/¯
                                                  (recur k #_{:clj-kondo/ignore [:redundant-primitive-coercion]} (boolean true))))))))
                                      (.println out)
                                      (write-indent! out indent)
                                      (.print out "}"))))
                              ;; write previously seen table
                              (doto out
                                (.print "<table: 0x")
                                (.print (Integer/toHexString (.hashCode v)))
                                (.print ">")))
                   LuaFunction (doto out
                                 (.print "<")
                                 (.print (str v))
                                 (.print ">"))
                   LuaString (.print out (pr-str (str v)))
                   (.print out (str v)))))
              lua-values)))))

;; region http

(def http-request-options-coercer
  (coerce/one-of
    (coerce/wrap-with-pred
      (coerce/hash-map
        :opt {:method coerce/string
              :headers (coerce/map-of coerce/string coerce/string)
              :body coerce/string
              :as (coerce/enum :string :json)
              :path coerce/string}
        :extra-keys false)
      #(not (and (contains? % :as) (contains? % :path)))
      "specifies mutually exclusive 'as' and 'path' options")
    coerce/null))

(defn- make-ext-http-request-fn [^Path project-path reload-resources!]
  (rt/suspendable-lua-fn ext-http-request
    ([ctx lua-url]
     (ext-http-request ctx lua-url nil))
    ([{:keys [rt]} lua-url maybe-lua-options]
     (let [options (some->> maybe-lua-options (rt/->clj rt http-request-options-coercer))
           json (= :json (:as options))
           path (:path options)]
       (future/io
         (try
           (let [response @(http/request
                             (rt/->clj rt coerce/string lua-url)
                             (-> options (dissoc :path) (cond-> (or json path) (assoc :as :input-stream))))]
             (cond
               json
               (assoc response :body (with-open [reader (io/reader (:body response))]
                                       (json/read reader)))

               path
               (with-open [^InputStream body (:body response)]
                 (if-not (<= 200 (:status response) 299)
                   (dissoc response :body)
                   (let [destination (path/resolve-normalized project-path path)
                         stored-path (path/atomic-replace!
                                       destination
                                       (fn write-response-body [temp-path]
                                         (with-open [output (io/output-stream temp-path)]
                                           (io/copy body output))))
                         response (-> response
                                      (dissoc :body)
                                      (assoc :path (str stored-path)))]
                     (if (path/starts-with? destination project-path)
                       (do
                         @(reload-resources!)
                         (rt/and-refresh-execution-context response))
                       response))))

               :else
               response))
           (catch Throwable e
             (let [e (if (instance? ExecutionException e) (ex-cause e) e)]
               (throw (LuaError. (str (or (ex-message e) (.getSimpleName (class e))))))))))))))

;; endregion

;; endregion

;; region language servers

(defn- built-in-lua-language-servers [project-root annotations-sync-hash]
  (let [unpack-path (system/defold-unpack-path)
        lua-annotations-path (str (path/of unpack-path "shared" "lua-annotations"))
        launcher {:command [(str unpack-path "/" (.getPair (Platform/getHostPlatform)) "/bin/lsp/lua/bin/lua-language-server" (when (os/is-win32?) ".exe"))
                            ;; Enable text document diagnostics:
                            "--preview=true"]}
        shared-configuration {:Lua {:runtime {:pathStrict true}
                                    :completion {:workspaceWord false :callSnippet "Replace"}
                                    :hover {:expandAlias false}
                                    :diagnostics {:enable true
                                                  :workspaceDelay -1
                                                  :workspaceEvent "None"
                                                  :groupFileStatus {:duplicate "Any"
                                                                    :redefined "Any"
                                                                    :type-check "Any"
                                                                    :unused "Any"}
                                                  :disable ["trailing-space"]
                                                  :unusedLocalExclude ["self"]}
                                    :workspace {:checkThirdParty "Disable" :library [lua-annotations-path]}
                                    :window {:progressBar true :statusBar false}}
                              :files {:exclude
                                      {"**/.git" true
                                       "**/.hg" true
                                       "**/.svn" true
                                       "**/.DS_Store" true
                                       "**/CVS" true
                                       "**/Thumbs.db" true}}}]
    #{{:languages #{"lua"}
       :extensions #{"lua" "script" "gui_script" "render_script"}
       :configuration (coll/deep-merge
                        shared-configuration
                        {:Lua
                         {:runtime {:version "Lua 5.1"
                                    :plugin (str (path/of unpack-path "shared" "lua-language-server" "plugin.lua"))}
                          :diagnostics
                          {:globals ["init" "final" "update" "late_update" "fixed_update" "on_message" "on_input" "on_reload"]}
                          :workspace
                          {:library [lua-annotations-path (str (path/of project-root ".internal" "lua-annotations"))]}}
                         :files {:exclude {"**/*.editor_script" true}}})
       :watched-files [{:pattern "**/.luacheckrc"}]
       ;; We want to restart the language server every time annotations from
       ;; dependencies change because lua language server does not watch
       ;; `workspace.library` folder. Changing the map triggers the server restart
       ::sync-hash (if (g/error-value? annotations-sync-hash) 0 annotations-sync-hash)
       :launcher launcher}
      {:languages #{"lua"}
       :extensions #{"editor_script"}
       :configuration (coll/deep-merge
                        shared-configuration
                        {:Lua {:runtime {:version "Lua 5.2"}}
                         :files {:exclude
                                 {"**/*.lua" true
                                  "**/*.script" true
                                  "**/*.gui_script" true
                                  "**/*.render_script" true}}})
       :watched-files [{:pattern "**/.luacheckrc"}]
       :launcher launcher}}))

(def language-servers-coercer
  (coerce/vector-of
    (coerce/hash-map
      :req {:languages (coerce/vector-of coerce/string :distinct true :min-count 1)
            :command (coerce/vector-of coerce/string :min-count 1)}
      :opt {:extensions (coerce/wrap-transform (coerce/vector-of coerce/string :distinct true :min-count 1) set)
            :watched_files (coerce/vector-of (coerce/hash-map :req {:pattern coerce/string}) :min-count 1)})))

(defn- ext-language-servers [state evaluation-context]
  (let [{:keys [rt]} state]
    (into
      #{}
      (comp
        (mapcat
          (fn [[path lua-language-servers]]
            (error-handling/try-with-extension-exceptions
              :rt rt
              :label (str "Reloading language servers in " path)
              :catch []
              (rt/->clj rt language-servers-coercer lua-language-servers))))
        (map (fn [language-server]
               (-> language-server
                   (set/rename-keys {:watched_files :watched-files})
                   (update :languages set)
                   (dissoc :command)
                   (assoc :launcher (select-keys language-server [:command]))))))
      (execute-all-top-level-functions state :get_language_servers {} evaluation-context))))

(defn- reload-language-servers! [project prefs script-annotations ext-language-servers]
  (future
    ;; Annotation sync can write many Lua files. Evaluate it in the background.
    (error-reporting/catch-all!
      (ea/let-ec [sync-hash (script-annotations/sync-hash script-annotations evaluation-context)
                  workspace (project/workspace project evaluation-context)
                  project-root (g/raw-property-value @(:basis-ref evaluation-context) workspace :root)
                  server-definitions {:extension-language-servers ext-language-servers
                                      :lua-language-servers (built-in-lua-language-servers project-root sync-hash)}]
        ;; The merge precedes this update in the UI queue, so completing the
        ;; future also signals that its materializations reached the system.
        (ui/run-now
          (project/update-language-servers! project prefs server-definitions))))))

;; endregion

;; region reload

(def ^:private bundle-editor-script-name "bundle.editor_script")

(def commands-coercer
  (coerce/vector-of commands/command-coercer))

(defn- command-handlers [project state evaluation-context]
  (let [{:keys [rt]} state]
    (->> (execute-all-top-level-functions state :get_commands {} evaluation-context)
         (e/keep
           (fn [[path lua-ret]]
             (error-handling/try-with-extension-exceptions
               :rt rt
               :label (str "Reloading commands in " path)
               :catch nil
               (coll/pair path (rt/->clj rt commands-coercer lua-ret)))))
         (e/mapcat
           (fn [[path commands]]
             (e/keep
               (fn [command]
                 (error-handling/try-with-extension-exceptions
                   :rt rt
                   :label (str (:label command) " in " path)
                   :catch nil
                   (commands/command->dynamic-handler command path project state)))
               commands)))
         vec)))

(defn- extension-panes [project workspace localization {:keys [rt] :as state} evaluation-context]
  (coll/into-> (execute-all-top-level-functions state :get_panes {} evaluation-context) []
    (mapcat (fn [[path ret]]
              (error-handling/try-with-extension-exceptions
                :rt rt :label (str "Reloading panes in " path) :catch []
                (mapv #(vary-meta (ext.panes/compile-pane project workspace localization rt path %)
                                  assoc :proj-path path)
                      (rt/->clj rt ext.panes/definitions-coercer ret)))))))

(defn- reload-panes! [{:keys [rt set-panes!]} definitions]
  (run!
    (fn [[id panes]]
      (.println
        (rt/stderr rt)
        (str "Omitting conflicting editor pane " id " defined in "
             (->> panes
                  (keep (comp :proj-path meta))
                  distinct
                  sort
                  (util/join-words ", " " and "))
             (when (coll/any? #(not (:proj-path (meta %))) panes)
               " (conflict with the editor's built-in panes)"))))
    (coll/sort-by key (set-panes! definitions))))

(defn- reload-commands! [command-handlers]
  (handler/register! ::commands :handlers command-handlers))

(defn- prefs-schema [state evaluation-context]
  (let [{:keys [rt]} state
        report-omitted-schema! (fn report-omitted-schema! [path reason]
                                 (.println (rt/stderr rt) (str "Omitting prefs schema definition for path '" (coll/join-to-string "." (e/map name path)) "': " reason)))
        omit-on-conflict (fn omit-on-conflict [a b path]
                           (if (= a b)
                             a
                             (do (report-omitted-schema! path "conflicts with another editor script schema")
                                 nil)))]
    (->> (execute-all-top-level-functions state :get_prefs_schema nil evaluation-context)
         (e/keep
           (fn [[proj-path lua-ret]]
             (error-handling/try-with-extension-exceptions
               :rt rt
               :label (str "Reloading prefs schema in " proj-path)
               :catch nil
               (prefs/subtract-schemas
                 (fn [_ _ path]
                   (report-omitted-schema! path (str "'" proj-path "' defines a schema that conflicts with the editor schema")))
                 (prefs-functions/lua-schema-definition->schema rt lua-ret)
                 prefs/default-schema))))
         (reduce
           (fn [a b]
             (if a
               (prefs/merge-schemas omit-on-conflict a b)
               b))
           nil))))

(defn- reload-prefs! [project-path prefs-schema]
  (when prefs-schema
    (prefs/register-project-schema! project-path prefs-schema)))

(defn- dynamic-routes [state evaluation-context]
  (let [{:keys [rt]} state]
    (->> (execute-all-top-level-functions state :get_http_server_routes nil evaluation-context)
         (e/mapcat
           (fn [[proj-path lua-ret]]
             (error-handling/try-with-extension-exceptions
               :rt rt
               :label (str "Reloading server routes in " proj-path)
               :catch nil
               (e/map
                 #(assoc % :proj-path proj-path)
                 (rt/->clj rt ext.http-server/routes-coercer lua-ret)))))
         (group-by (juxt :path :method))
         (reduce-kv
           (fn [acc [path method :as path+method] routes]
             (if (= 1 (count routes))
               (let [{:keys [handler proj-path]} (routes 0)]
                 (assoc-in acc path+method (vary-meta handler assoc :proj-path proj-path)))
               (do
                 (-> rt
                     rt/stderr
                     (.println
                       (str "Omitting conflicting routes for '" method " " path "' defined in "
                            (->> routes
                                 (map :proj-path)
                                 (distinct)
                                 sort
                                 (util/join-words ", " " and ")))))
                 acc)))
           {}))))

(defn- reload-server-routes! [state dynamic-routes]
  (let [{:keys [rt web-server]} state
        handler (http-server/handler web-server)]
    (try
      (web-server/set-dynamic-routes! handler dynamic-routes)
      (catch Exception e
        (let [{:keys [type data]} (ex-data e)]
          (if (= :path-conflicts type)
            (web-server/set-dynamic-routes!
              handler
              ;; Use the path conflict data to notify the user about the conflict and
              ;; exclude the conflicting routes from the dynamic routes set
              (->> data
                   (e/mapcat
                     (fn [[[a-path a-method->handler] conflicting-routes]]
                       (let [a-proj-paths (->> a-method->handler
                                               (e/keep #(:proj-path (meta (val %))))
                                               set)
                             a-is-dynamic (not (coll/empty? a-proj-paths))]
                         (e/mapcat
                           (fn [[b-path b-method->handler]]
                             (let [b-proj-paths (->> b-method->handler
                                                     (e/keep #(:proj-path (meta (val %))))
                                                     set)
                                   b-is-dynamic (not (coll/empty? b-proj-paths))
                                   excluded-paths (cond
                                                    (and a-is-dynamic b-is-dynamic) [a-path b-path]
                                                    a-is-dynamic [a-path]
                                                    b-is-dynamic [b-path]
                                                    :else (throw (ex-info "Didn't expect 2 built-in routes to conflict" {:a a-path :b b-path})))]
                               (.println
                                 (rt/stderr rt)
                                 (str "Omitting conflicting routes for "
                                      (util/join-words ", " " and " (map #(str "'" % "'") excluded-paths))
                                      " defined in "
                                      (util/join-words ", " " and " (sort (into a-proj-paths b-proj-paths)))
                                      (when-not (= a-is-dynamic b-is-dynamic)
                                        " (conflict with the editor's built-in routes)")))
                               excluded-paths))
                           conflicting-routes))))
                   (reduce dissoc dynamic-routes)))
            (throw e)))))))

(defn- add-all-entry [m path module]
  (reduce-kv
    (fn [acc k v]
      (update acc k (fnil conj []) [path v]))
    m
    module))

(def hooks-file-path "/hooks.editor_script")

(def module-coercer
  (coerce/hash-map :opt {:get_commands coerce/function
                         :get_panes coerce/function
                         :get_language_servers coerce/function
                         :get_prefs_schema coerce/function
                         :get_http_server_routes coerce/function
                         :on_build_started coerce/function
                         :on_build_finished coerce/function
                         :on_bundle_started coerce/function
                         :on_bundle_finished coerce/function
                         :on_target_launched coerce/function
                         :on_target_terminated coerce/function}))

(defn- read-bundle-editor-script []
  (rt/read (io/resource bundle-editor-script-name) bundle-editor-script-name))

(def ^:private bundle-editor-script-prototype
  ;; reloadable in dev
  (if (system/defold-dev?)
    (reify IDeref (deref [_] (read-bundle-editor-script)))
    (reduced (read-bundle-editor-script))))

(defn- re-create-ext-state [initial-state evaluation-context]
  (let [{:keys [rt]} initial-state]
    (->> (e/concat
           [@bundle-editor-script-prototype]
           (:library-prototypes initial-state)
           (:project-prototypes initial-state))
         (e/keep
           (fn [x]
             (cond
               (instance? LuaError x)
               (let [reason (some->> (ex-message x) (str ": "))]
                 (.println (rt/stderr rt) (str "Compilation failed" reason)))

               (instance? Prototype x)
               (let [proto-path (.tojstring (.-source ^Prototype x))]
                 (error-handling/try-with-extension-exceptions
                   :rt rt
                   :label (str "Loading " proto-path)
                   :catch nil
                   (let [opts {:evaluation-context evaluation-context}
                         result (rt/invoke-immediate-1 rt opts (rt/bind rt x))]
                     (when-let [module (rt/->clj rt module-coercer result)]
                       (coll/pair proto-path module)))))

               (nil? x)
               nil

               :else
               (throw (ex-info (str "Unexpected prototype value: " x)
                               {:prototype x})))))
         ;; Sort after loading to preserve script initialization order.
         (coll/sort-by
           key
           (util/comparator-chain
             ;; Built-in first
             (util/comparator-on #(not= bundle-editor-script-name %))
             util/natural-order
             compare))
         (reduce
           (fn [state [path module]]
             (-> state
                 (update :all add-all-entry path module)
                 (cond-> (= hooks-file-path path)
                   (assoc :hooks module))))
           initial-state))))

(defn line-writer [f]
  (let [sb (StringBuilder.)]
    (PrintWriter-on
      (fn flush-lines [^String s]
        (.append sb s)
        (loop [start 0]
          (let [end (.indexOf sb "\n" start)]
            (if (neg? end)
              (.delete sb 0 start)
              (let [line-end (if (and (< start end)
                                      (= \return (.charAt sb (dec end))))
                               (dec end)
                               end)]
                (f (.substring sb start line-end))
                (recur (inc end)))))))
      nil)))

(defn- find-resource [project {:keys [evaluation-context]} proj-path]
  (when-let [node (project/get-resource-node project proj-path evaluation-context)]
    (data/lines-input-stream (g/node-value node :lines evaluation-context))))

(defn- resolve-file [^Path project-path _ ^String file-name]
  (str (ensure-file-path-in-project-directory project-path file-name)))

(defn- read-prelude-lua []
  (rt/read (io/resource "prelude.lua") "prelude.lua"))

(def ^:private prelude-prototype
  (if (system/defold-dev?)
    (reify IDeref (deref [_] (read-prelude-lua)))
    (reduced (read-prelude-lua))))

;; endregion

;; region public API

(defn reload-needed?
  "Return true if reloading editor scripts would change the runtime"
  [project evaluation-context]
  (let [extensions (g/node-value project :editor-extensions evaluation-context)
        state (g/user-data extensions :state)]
    (or (not= (:project-reload-signature state)
              (g/node-value extensions :project-reload-signature evaluation-context))
        (not= (:library-reload-signature state)
              (g/node-value extensions :library-reload-signature evaluation-context)))))

(defn reload!
  "Reload the extensions. Returns a future that completes after annotation sync,
  its graph merge, and the language-server update. Do not await it on the UI thread.

  Args:
    project    the project node id
    kind       which scripts to reload, either :all, :library or :project

  Required kv-args:
    :web-server           http server associated with the project
    :prefs                editor prefs
    :localization         the editor localization instance
    :set-panes!           1-arg function taking all compiled extension pane
                          definitions as a vector of maps with :id, :location,
                          :title, and :content. Replaces the registered
                          extension panes with the nonconflicting definitions
                          and returns a map from rejected IDs to their
                          conflicting definitions for error reporting
    :reload-resources!    0-arg function that asynchronously reloads the editor
                          resources, returns a CompletableFuture (that might
                          complete exceptionally if reload fails)
    :display-output!      2-arg function used for displaying output in the
                          console, the args are:
                            type    output type, :out or :err
                            msg     a string to output, might be multiline
    :save!                0-arg function that asynchronously saves any unsaved
                          changes, returns CompletableFuture (that might
                          complete exceptionally if reload fails)
    :open-resource!       2-arg function that asynchronously opens the supplied
                          resource with an options map, either in an editor tab
                          or in another app, returns
                          CompletableFuture (that might complete exceptionally
                          if resource could not be opened)
    :fetch-libraries!     0-arg function that asynchronously fetches libraries,
                          returns a CompletableFuture that completes with tuple
                          [library-results reload-succeeded]
    :invoke-bob!          2-arg function that asynchronously invokes bob and
                          returns a CompletableFuture (which may complete
                          exceptionally if bob invocation fails). The args:
                            options               bob options, a map from string
                                                  to bob option value, see
                                                  editor.pipeline.bob/invoke!
                            commands              bob commands, vector of
                                                  strings"
  [project kind & {:keys [web-server prefs localization set-panes! reload-resources! display-output! save! open-resource! fetch-libraries! invoke-bob!] :as opts}]
  {:pre [web-server prefs localization set-panes! reload-resources! display-output! save! open-resource! fetch-libraries! invoke-bob!]}
  (g/let-ec [{:keys [basis-ref]} evaluation-context
             script-annotations (project/script-annotations project evaluation-context)
             extensions (g/node-value project :editor-extensions evaluation-context)
             old-state (ext-state project evaluation-context)
             reload-project (or (= :all kind) (= :project kind))
             reload-library (or (= :all kind) (= :library kind))
             workspace (project/workspace project evaluation-context)
             project-path (.toPath (workspace/project-directory @basis-ref workspace))
             rt (rt/make
                  :find-resource (partial find-resource project)
                  :resolve-file (partial resolve-file project-path)
                  :close-written (rt/suspendable-lua-fn [_]
                                   (future/then (reload-resources!) rt/and-refresh-execution-context))
                  :out (line-writer #(display-output! :out %))
                  :err (line-writer #(display-output! :err %))
                  :env {"editor" {"bundle" {"project_binary_name" ext-project-binary-name} ;; undocumented, hidden API!
                                  "get" (make-ext-get-fn project localization)
                                  "can_add" (graph/make-ext-can-add-fn project)
                                  "can_get" (make-ext-can-get-fn project)
                                  "can_reorder" (graph/make-ext-can-reorder-fn project)
                                  "can_reset" (graph/make-ext-can-reset-fn project)
                                  "can_set" (make-ext-can-set-fn project)
                                  "properties" (make-ext-properties-fn project)
                                  "command" commands/ext-command-fn
                                  "pane" ext.panes/ext-pane
                                  "create_directory" (make-ext-create-directory-fn project reload-resources!)
                                  "create_resources" (make-ext-create-resources-fn project reload-resources!)
                                  "delete_directory" (make-ext-delete-directory-fn project reload-resources!)
                                  "resource_attributes" (make-ext-resource-attributes-fn project)
                                  "resource_children" (make-ext-resource-children-fn project)
                                  "external_file_attributes" (make-ext-external-file-attributes-fn project-path)
                                  "execute" (make-ext-execute-fn project-path reload-resources!)
                                  "bob" (make-ext-bob-fn invoke-bob!)
                                  "browse" ext-browse-fn
                                  "open_external_file" ext-open-external-file-fn
                                  "platform" (.getPair (Platform/getHostPlatform))
                                  "prefs" (prefs-functions/env prefs)
                                  "save" (make-ext-save-fn save!)
                                  "fetch_libraries" (make-ext-fetch-libraries-fn fetch-libraries! localization)
                                  "transact" ext-transact
                                  "tx" {"set" (make-ext-tx-set-fn project)
                                        "add" (graph/make-ext-add-fn project)
                                        "clear" (graph/make-ext-clear-fn project)
                                        "remove" (graph/make-ext-remove-fn project)
                                        "reorder" (graph/make-ext-reorder-fn project)
                                        "reset" (graph/make-ext-reset-fn project)}
                                  "ui" (assoc
                                         (ui-components/env workspace project project-path localization)
                                         "open_resource" (make-open-resource-fn workspace open-resource!))
                                  "version" (system/defold-version)
                                  "engine_sha1" (system/defold-engine-sha1)
                                  "editor_sha1" (system/defold-editor-sha1)}
                        "http" {"request" (make-ext-http-request-fn project-path reload-resources!)
                                "server" (ext.http-server/env workspace project-path web-server)}
                        "image" (ext.image/env project-path)
                        "json" {"decode" ext-json-decode
                                "encode" ext-json-encode}
                        "io" {"tmpfile" nil}
                        "localization" (ext.localization/env localization)
                        "os" {"execute" nil
                              "exit" nil
                              "remove" (make-ext-remove-file-fn project-path reload-resources!)
                              "rename" nil
                              "setlocale" nil
                              "tmpname" nil}
                        "pprint" ext-pprint
                        "tilemap" tile-map/env
                        "zip" (zip/env project-path reload-resources!)
                        "zlib" zlib/env})
             _ (rt/invoke-immediate rt {:evaluation-context evaluation-context} (rt/bind rt @prelude-prototype))
             new-state (re-create-ext-state
                         (assoc opts
                           :rt rt
                           :project-reload-signature (if reload-project
                                                       (g/node-value extensions :project-reload-signature evaluation-context)
                                                       (:project-reload-signature old-state))
                           :library-reload-signature (if reload-library
                                                       (g/node-value extensions :library-reload-signature evaluation-context)
                                                       (:library-reload-signature old-state))
                           :library-prototypes (if reload-library
                                                 (g/node-value extensions :library-prototypes evaluation-context)
                                                 (:library-prototypes old-state []))
                           :project-prototypes (if reload-project
                                                 (g/node-value extensions :project-prototypes evaluation-context)
                                                 (:project-prototypes old-state [])))
                         evaluation-context)
             prefs-schema (prefs-schema new-state evaluation-context)
             ext-language-servers (ext-language-servers new-state evaluation-context)
             command-handlers (command-handlers project new-state evaluation-context)

             pane-definitions
             (extension-panes project workspace localization new-state evaluation-context)

             dynamic-routes (dynamic-routes new-state evaluation-context)]
    (g/user-data-swap! extensions :state (constantly new-state))
    (reload-prefs! project-path prefs-schema)
    (reload-commands! command-handlers)
    (reload-panes! new-state pane-definitions)
    (reload-server-routes! new-state dynamic-routes)
    (reload-language-servers! project prefs script-annotations ext-language-servers)))

(defn- hook-exception->error [^Throwable ex project hook-keyword evaluation-context]
  (let [^Throwable root (stacktrace/root-cause ex)
        message (ex-message root)
        [_ file line :as match] (re-find console/line-sub-regions-pattern message)]
    (g/map->error
      (cond-> {:_node-id (or (when match (project/get-resource-node project file evaluation-context))
                             (project/get-resource-node project hooks-file-path evaluation-context))
               :message (str (name hook-keyword) " in " hooks-file-path " failed: " message)
               :severity :fatal}

        line
        (assoc-in [:user-data :cursor-range]
                  (data/line-number->CursorRange (Integer/parseInt line)))))))

(defn execute-hook!
  "Execute hook defined in this project

  Returns a CompletableFuture that will finish when the hook processing is
  finished. If the hook execution fails, the error will be reported to the user
  and the future will be completed as per exception policy.

  Args:
    project         the project node id
    hook-keyword    keyword like :on_build_started
    opts            an object that will be serialized and passed to the Lua
                    hook function. WARNING: all node ids should be wrapped with
                    vm/wrap-user-data since Lua numbers lack necessary precision

  Optional kv-args:
    :exception-policy    what to do if the hook eventually fails, can be either:
                           :as-error    transform exception to error value
                                        suitable for the graph
                           :ignore      return nil
                         When not provided, the exception will be re-thrown"
  [project hook-keyword opts & {:keys [exception-policy]}]
  (ea/let-ec [{:keys [rt hooks] :as state} (ext-state project evaluation-context)]
    (if-let [lua-fn (get hooks hook-keyword)]
      (-> (rt/invoke-suspending-1 rt lua-fn (rt/->lua opts))
          (future/then
            (fn [lua-result]
              (when-not (rt/coerces-to? rt coerce/null lua-result)
                (actions/perform! lua-result project state))))
          (future/catch
            (fn [ex]
              (error-handling/display-script-error! rt (str "hook " (name hook-keyword)) ex)
              (case exception-policy
                :as-error (ea/with-auto-evaluation-context evaluation-context
                            (hook-exception->error ex project hook-keyword evaluation-context))
                :ignore nil
                (throw ex)))))
      (future/completed nil))))

;; endregion
