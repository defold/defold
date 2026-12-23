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

(ns editor.workspace
  "Define the concept of a project, and its Project node type. This namespace bridges between Eclipse's workbench and
ordinary paths."
  (:require [clojure.edn :as edn]
            [clojure.java.io :as io]
            [clojure.set :as set]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.code.preprocessors :as code.preprocessors]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.dialogs :as dialogs]
            [editor.fs :as fs]
            [editor.graph-util :as gu]
            [editor.library :as library]
            [editor.localization :as localization]
            [editor.notifications :as notifications]
            [editor.potential-dependencies :as potential-dependencies]
            [editor.prefs :as prefs]
            [editor.progress :as progress]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-watch :as resource-watch]
            [editor.ui :as ui]
            [editor.util :as util]
            [internal.java :as java]
            [service.log :as log]
            [util.coll :as coll :refer [pair]]
            [util.fn :as fn]
            [util.path :as path]
            [util.text-util :as text-util])
  (:import [clojure.lang DynamicClassLoader]
           [com.dynamo.bob Platform]
           [com.dynamo.bob.archive.packages PackageArtifacts]
           [com.dynamo.bob.util Library$Problem$DefoldMinVersion Library$Problem$FailedHTTPRequest Library$Problem$FetchFailed Library$Problem$HttpConnectTimeout Library$Problem$InstallFailed Library$Problem$InvalidArchive Library$Problem$Missing Library$Result]
           [editor.resource FileResource]
           [java.io File FileNotFoundException PushbackReader]
           [org.apache.commons.io FilenameUtils]))

(set! *warn-on-reflection* true)

(def build-dir "/build/default/")
(def build-html5-dir "/build/default_html5/")
(def plugins-dir "/build/plugins/")

;; SDK api
(def load-class! java/load-class!)

(defn project-directory
  "Returns a File representing the canonical path of the project directory."
  (^File [workspace]
   (resource/project-directory (g/unsafe-basis) workspace))
  (^File [basis workspace]
   (resource/project-directory basis workspace)))

(defn code-preprocessors
  ([workspace]
   (g/with-auto-evaluation-context evaluation-context
     (code-preprocessors workspace evaluation-context)))
  ([workspace evaluation-context]
   (g/node-value workspace :code-preprocessors evaluation-context)))

(defn notifications
  ([workspace]
   (g/with-auto-evaluation-context evaluation-context
     (notifications workspace evaluation-context)))
  ([workspace evaluation-context]
   (g/node-value workspace :notifications evaluation-context)))

(defn localization [workspace evaluation-context]
  (g/node-value workspace :localization evaluation-context))

(defn- skip-first-char [path]
  (subs path 1))

(defn build-path
  (^File [workspace]
   (io/file (project-directory workspace) (skip-first-char build-dir)))
  (^File [workspace build-resource-path]
   (io/file (build-path workspace) (skip-first-char build-resource-path))))

(defn build-html5-path
  (^File [workspace]
   (io/file (project-directory workspace) (skip-first-char build-html5-dir))))

(defn plugin-path
  (^File [workspace]
   (io/file (project-directory workspace) (skip-first-char plugins-dir)))
  (^File [workspace path]
   (io/file (project-directory workspace) (str (skip-first-char plugins-dir) (skip-first-char path)))))

(defn as-proj-path
  (^String [workspace file-or-path]
   (as-proj-path (g/now) workspace file-or-path))
  (^String [basis workspace file-or-path]
   (let [file (io/as-file file-or-path)
         project-directory (project-directory basis workspace)]
     (when (fs/below-directory? file project-directory)
       (resource/file->proj-path project-directory file)))))

(defrecord BuildResource [resource prefix]
  resource/Resource
  (children [_] nil)
  (ext [this] (:build-ext (resource/resource-type this) "unknown"))
  (lookup-resource-type [_ editable->type-ext->resource-type] (resource/lookup-resource-type resource editable->type-ext->resource-type))
  (source-type [_] (resource/source-type resource))
  (read-only? [_] false)
  (symlink? [_] false)
  (path [this] (let [ext (resource/ext this)
                     ext (if (not-empty ext) (str "." ext) "")]
                 (if-let [path (resource/path resource)]
                   (str (FilenameUtils/removeExtension path) ext)
                   (let [suffix (format "%x" (resource/resource-hash this))]
                     (str prefix "_generated_" suffix ext)))))
  (abs-path [this] (.getAbsolutePath (io/file (build-path (resource/workspace this)) (resource/path this))))
  (proj-path [this] (str "/" (resource/path this)))
  (resource-name [_] (resource/resource-name resource))
  (workspace [_] (resource/workspace resource))
  (resource-hash [_] (resource/resource-hash resource))
  (openable? [_] false)
  (editable? [_] false)
  (loaded? [_] false)

  io/IOFactory
  (make-input-stream [this opts] (io/make-input-stream (File. (resource/abs-path this)) opts))
  (make-reader [this opts] (io/make-reader (io/make-input-stream this opts) opts))
  (make-output-stream [this opts] (let [file (File. (resource/abs-path this))] (io/make-output-stream file opts)))
  (make-writer [this opts] (io/make-writer (io/make-output-stream this opts) opts))

  io/Coercions
  (as-file [this] (File. (resource/abs-path this)))

  path/Coercions
  (as-path [this] (path/as-path (resource/abs-path this))))

(defmethod print-method BuildResource [build-resource ^java.io.Writer w]
  ;; Avoid evaluating resource-type, since it requires a live system. As a
  ;; result, the file extension will be taken from the source-resource, and our
  ;; :build-ext will be ignored.
  (let [source-resource (:resource build-resource)]
    (->> (or (resource/proj-path source-resource)
             (let [prefix (or (:prefix build-resource) "")
                   suffix (format "%x" (resource/resource-hash source-resource))
                   source-ext (resource/ext source-resource)]
               (format "/%s_generated_%s.%s" prefix suffix source-ext)))
         (pr-str)
         (format "{:BuildResource %s}")
         (.write w))))

(def build-resource? (partial instance? BuildResource))

(defn source-resource? [value]
  (and (resource/resource? value)
       (not (build-resource? value))))

(defn make-build-resource
  ([source-resource]
   (make-build-resource source-resource nil))
  ([source-resource prefix]
   {:pre [(source-resource? source-resource)]}
   (BuildResource. source-resource prefix)))

(defn counterpart-build-resource
  "Given a BuildResource, returns its editable or non-editable counterpart if
  applicable. We use this during build target fusion to ensure embedded
  resources from editable resources are fused with the equivalent embedded
  resources from non-editable resources. Returns nil if the BuildResource has no
  counterpart applicable to build target fusion."
  [build-resource]
  {:pre [(build-resource? build-resource)]}
  (let [source-resource (:resource build-resource)]
    (assert (source-resource? source-resource))
    (when (resource/memory-resource? source-resource)
      (assoc build-resource
        :resource (resource/counterpart-memory-resource source-resource)))))

(defn sort-resource-tree [{:keys [children] :as tree}]
  (let [sorted-children (->> children
                             (map sort-resource-tree)
                             (sort
                               (util/comparator-chain
                                 (util/comparator-on resource/file-resource?)
                                 (util/comparator-on #({:folder 0 :file 1} (resource/source-type %)))
                                 (util/comparator-on util/natural-order resource/resource-name)))
                             vec)]
    (assoc tree :children sorted-children)))

(defn canonical-view-type-id [view-type-id]
  (case view-type-id
    :cljfx-form-view :form
    view-type-id))

(defn get-view-type
  ([workspace id]
   (g/with-auto-evaluation-context evaluation-context
     (get-view-type workspace id evaluation-context)))
  ([workspace id evaluation-context]
   (get (g/node-value workspace :view-types evaluation-context) id)))

(defn resource-view-types
  "Returns the effective registered view types advertised by the resource."
  [resource]
  (let [view-types (:view-types (resource/resource-type resource))]
    (cond->> view-types
      (and (coll/any? #(= :code (:id %)) view-types)
           (text-util/binary? resource))
      (filterv #(not= :code (:id %))))))

(defn- editor-openable-view-type? [view-type]
  (case view-type
    (:default :text) false
    true))

(defn- make-editable-resource-type-merge-fn [prioritized-editable]
  {:pre [(boolean? prioritized-editable)]}
  (fn editable-resource-type-merge-fn [old-resource-type new-resource-type]
    (let [old-editable (:editable old-resource-type)
          new-editable (:editable new-resource-type)]
      (assert (boolean? old-editable))
      (assert (boolean? new-editable))
      (if (or (= old-editable new-editable)
              (= prioritized-editable new-editable))
        new-resource-type
        old-resource-type))))

(defn- make-editable-resource-type-map-update-fn [prioritized-editable]
  (let [editable-resource-type-merge-fn (make-editable-resource-type-merge-fn prioritized-editable)]
    (fn editable-resource-type-map-update-fn [resource-type-map updated-resource-types-by-ext]
      (merge-with editable-resource-type-merge-fn resource-type-map updated-resource-types-by-ext))))

(def ^:private editable-resource-type-map-update-fn (make-editable-resource-type-map-update-fn true))
(def ^:private non-editable-resource-type-map-update-fn (make-editable-resource-type-map-update-fn false))

(defn register-resource-type
  "Register new resource type to be handled by the editor

  Required kv-args:
    :ext    file extension associated with the resource type, either a string
            or a coll of strings

  Optional kv-args:
    :node-type          a loaded resource node type
    :textual?           whether the resource is textual, default false. This
                        flag affects search in files availability for the
                        resource type and lf/crlf handling on save
    :language           language identifier string used for textual resources
                        that can be opened as code, used for LSP interactions,
                        see https://code.visualstudio.com/docs/languages/identifiers#_known-language-identifiers
                        for common values; defaults to \"plaintext\"
    :build-ext          file extension of a built resource, defaults to :ext's
                        value with appended \"c\"
    :dependencies-fn    a function of read-opts, owner-resource and source-value
                        returning a map of proj-paths to classification sets.
                        Resolve relative references against owner-resource
                        using :resolve-proj-path-fn from read-opts.
                        :dependency marks a game dependency.
                        :editor-dependency requests materialization when
                        preparing a scene tab. Use both classifications
                        when the game and editor share a dependency.
                        Both order resources already selected for reloading.
                        :editor-prerequisite requires the referenced node to
                        load first, even if it would otherwise remain a shell.
                        Each proj-path must have at least one of these
                        classifications. See make-read-opts.
    :potential-dependencies
                        a map from dependency classifications to sets of
                        possible target extensions. Use lowercase strings
                        without dots or resource kinds such as :atlas.
                        :overridable-component and :non-overridable-component
                        select types tagged :component with and without
                        :overridable-properties, respectively.
                        :component-with-reference-hook selects components with
                        an :alter-referenced-component-fn. An omitted
                        classification has no targets. Referencer scans skip
                        resource types that cannot reach the requested exts.
    :embedded-resource-types
                        a set of extensions or resource kinds whose scanners
                        contribute references from embedded content.
                        :embeddable-component selects components without the
                        :non-embeddable tag.
    :editor-dependencies a vector of proj-paths to add as :editor-dependency
                        alongside the results of :dependencies-fn. Their exts
                        are automatically added to :potential-dependencies.
    :connect-fn         a function from project, new node id and resource to
                        connection transaction steps, invoked when the resource
                        shell is added to the project and before any resource
                        load-fns run
    :load-fn            a function from load-opts and node-load-info to
                        transaction steps, invoked on loading the resource. The
                        load-opts map is shared across a load batch and contains
                        various helpers useful during loading. See the
                        project/make-load-opts function for details. For details
                        on node-load-info, see the project/read-node-load-info
                        function.
    :read-fn            a fn from read-opts, owner-resource and a readable to a
                        source-value. The readable can be a resource, stream or
                        reader. Embedded values retain their containing resource
                        as owner; ownerless templates use nil. Protobuf readers
                        also apply the registered :sanitize-fn. Readers and
                        sanitizers must use the read-opts snapshot instead of
                        querying the graph. See make-read-opts for details.
    :write-fn           a fn from a data representation of the resource
                        (a save-value) to string
    :migration-info-fn  called during save preparation with the resource's
                        source-value and proposed save-value. Returns nil if
                        no cross-resource migration is needed. Otherwise it
                        returns a migration-info map. By default, all direct
                        referencers that classify this resource as an
                        :editor-prerequisite participate in the migration.
                        The map may include a localized :description for the
                        failure report and a :referencer-needs-migration?
                        predicate to select which referencers participate.
                        The predicate receives read-opts, referencer-resource,
                        referencer-source-value and the referenced proj-path.
    :export-name-fn     a fn from a resource to a filename to use when exporting
                        an embedded resource for copy or drag-and-drop; defaults
                        to resource/resource-name.
    :search-fn          a multi-arity fn used to search the resource for a
                        matching substring. The first arity should accept a
                        search string and return a value that can be used by the
                        second arity to perform the search (typically a regex
                        Pattern). The second arity takes the current save-value
                        (or the read source-value) and the first arity's result.
                        It returns match-infos. Each should have a :match-type
                        and details about the match unique to that :match-type.
                        This can be used to select the matching sub-region when
                        the match is opened in an editor view.
                        On a shell, search reads and caches :source-value and
                        :disk-sha256 without loading the node. On a materialized
                        node, search falls back to the retained :source-value
                        when :save-value produces an error.
    :icon               classpath path to an icon image or project resource path
                        string; default \"icons/32/Icons_29-AT-Unknown.png\"
    :icon-class         either :design, :script or :property, controls the
                        resource icon color in UI
    :category           category to group like resources together for display,
                        either a string or a MessagePattern instance
    :view-types         vector of alternative views that can be used for
                        resources of the resource type, e.g. :code, :scene,
                        :form, :text, :html or :default.
    :view-opts          a map from a view-type keyword to options map that will
                        be merged with other opts used when opening a view
    :tags               a set of keywords that can be used for customizing the
                        behavior of the resource throughout the project
    :tag-opts           a map from tag keyword from :tags to additional options
                        map the configures the behavior of the resource with the
                        tag
    :template           classpath or project resource path to a template file
                        for a new resource file creation; defaults to
                        \"templates/template.{ext}\"
    :test-info          a map of type-specific information about the registered
                        resource type that is utilized by the automated tests.
                        Must include a :type field that classifies the method of
                        registration for the tests.
    :label              label for a resource type when shown in the editor,
                        either a string or a MessagePattern instance
    :stateless?         whether or not the node stores any state that needs to
                        be reloaded if the resource is modified externally. When
                        true, we can simply invalidate its outputs without
                        replacing the node in the graph. Stateless types must
                        omit both :read-fn and :write-fn. Defaults to true if
                        there is no :load-fn.
    :allow-unloaded-use Allow references to .defunload:ed resources of this type
                        from loaded resources. Basically, this is a declaration
                        that the associated :node-type is well-behaved when
                        referenced despite its :load-fn never have been invoked.
                        This involves producing valid build-targets, scene data,
                        or whatever might be required by the referencing nodes.
    :auto-connect-save-data?    whether changes to the resource are saved
                                to disc (this can also be enabled in load-fn)
                                when there is a :write-fn, default true"
  [workspace & {:keys [textual? language editable ext build-ext node-type connect-fn load-fn dependencies-fn potential-dependencies embedded-resource-types editor-dependencies search-fn read-fn write-fn migration-info-fn export-name-fn icon icon-class category view-types view-opts tags tag-opts template test-info label stateless? allow-unloaded-use auto-connect-save-data?]
                :or {potential-dependencies {}}}]
  {:pre [(or (nil? icon-class) (resource/icon-class->style-class icon-class))
         (potential-dependencies/potential-dependencies? potential-dependencies)
         (or (nil? migration-info-fn) (ifn? migration-info-fn))
         (or (nil? embedded-resource-types)
             (potential-dependencies/exts? embedded-resource-types))
         (or (nil? editor-dependencies)
             (and (vector? editor-dependencies)
                  (coll/every? resource/proj-path? editor-dependencies)))]}
  (let [potential-dependencies
        (coll/reduce-> editor-dependencies potential-dependencies
          (map resource/filename->type-ext)
          (fn [result ext]
            (update result :editor-dependency coll/conj-set ext)))

        dependencies-fn
        (if (coll/empty? editor-dependencies)
          dependencies-fn
          (let [editor-classifications
                (dependency-classifications/add {} :editor-dependency editor-dependencies)]
            (if-not dependencies-fn
              (constantly editor-classifications)
              (fn with-editor-dependencies [read-opts owner-resource source-value]
                (let [dependency-classifications
                      (dependency-classifications/scan read-opts dependencies-fn owner-resource source-value)]
                  (coll/merge-with into dependency-classifications editor-classifications))))))

        view-types (mapv canonical-view-type-id view-types)
        editable (if (nil? editable) true (boolean editable))
        textual (true? textual?)
        resource-type {:textual? textual
                       :language (when textual (or language "plaintext"))
                       :editable editable
                       :editor-openable (some? (coll/some editor-openable-view-type? view-types))
                       :node-type node-type
                       :connect-fn connect-fn
                       :load-fn load-fn
                       :dependencies-fn dependencies-fn
                       :potential-dependencies potential-dependencies
                       :embedded-resource-types embedded-resource-types
                       :write-fn write-fn
                       :migration-info-fn migration-info-fn
                       :read-fn read-fn
                       :export-name-fn (or export-name-fn resource/resource-name)
                       :search-fn search-fn
                       :icon icon
                       :icon-class icon-class
                       :category category
                       :view-types (mapv (partial get-view-type workspace) view-types)
                       :view-opts view-opts
                       :tags tags
                       :tag-opts tag-opts
                       :template template
                       :test-info test-info
                       :label label
                       :stateless? (if (nil? stateless?) (nil? load-fn) stateless?)
                       :allow-unloaded-use (boolean allow-unloaded-use)
                       :auto-connect-save-data? (and editable
                                                     (some? write-fn)
                                                     (not (false? auto-connect-save-data?)))}
        resource-types-by-ext (if (string? ext)
                                (let [ext (string/lower-case ext)]
                                  {ext (assoc resource-type :ext ext :build-ext (or build-ext (str ext "c")))})
                                (into {}
                                      (map (fn [ext]
                                             (let [ext (string/lower-case ext)]
                                               (pair ext (assoc resource-type :ext ext :build-ext (or build-ext (str ext "c")))))))
                                      ext))]
    (when (:stateless? resource-type)
      (doseq [callback [:read-fn :write-fn]
              :when (some? (resource-type callback))]
        (throw (ex-info (format "Stateless resource type %s cannot declare %s." (pr-str ext) callback)
                        {:ext ext :callback callback}))))
    (g/non-undoable
      (g/update-property workspace :resource-types editable-resource-type-map-update-fn resource-types-by-ext)
      (g/update-property workspace :resource-types-non-editable non-editable-resource-type-map-update-fn resource-types-by-ext))))

(defn get-resource-type-map
  ([workspace]
   (resource/resource-types-by-type-ext (g/unsafe-basis) workspace :editable))
  ([workspace editability]
   (resource/resource-types-by-type-ext (g/unsafe-basis) workspace editability)))

(defn get-resource-type
  ([workspace ext]
   (get (get-resource-type-map workspace) ext))
  ([workspace editability ext]
   (get (get-resource-type-map workspace editability) ext)))

(defn make-memory-resource [workspace editability ext data]
  (let [resource-type-map (get-resource-type-map workspace editability)]
    (if-some [resource-type (resource-type-map ext)]
      (resource/make-memory-resource workspace resource-type data)
      (throw (ex-info (format "Unable to locate resource type info. Extension not loaded? (type=%s)"
                              ext)
                      {:type ext
                       :registered-types (into (sorted-set)
                                               (keys resource-type-map))})))))

(defn make-placeholder-resource
  ([workspace ext]
   (make-memory-resource workspace :editable ext nil))
  ([workspace editability ext]
   (make-memory-resource workspace editability ext nil)))

(defn make-placeholder-build-resource
  ([workspace ext]
   (make-build-resource (make-placeholder-resource workspace :editable ext)))
  ([workspace editability ext]
   (make-build-resource (make-placeholder-resource workspace editability ext))))

(defn resource-icon [resource]
  (cond
    (nil? resource)
    nil

    (and (resource/symlink? resource)
         (not (resource/exists? resource)))
    "icons/32/Icons_E_02_error.png"

    (and (resource/read-only? resource)
         (= (resource/path resource)
            (resource/resource-name resource)))
    "icons/32/Icons_03-Builtins.png"

    :else
    (case (resource/source-type resource)
      :folder "icons/32/Icons_01-Folder-closed.png"
      :file (or (:icon (resource/resource-type resource))
                "icons/32/Icons_29-AT-Unknown.png"))))

(defn file-resource
  ([workspace path-or-file]
   (file-resource (g/now) workspace path-or-file))
  ([basis workspace proj-path-or-file]
   (let [workspace-node (g/node-by-id basis workspace)
         project-directory-pathname (g/raw-property-value* basis workspace-node :root)
         editable-proj-path? (g/raw-property-value* basis workspace-node :editable-proj-path?)
         unloaded-proj-path? (g/raw-property-value* basis workspace-node :unloaded-proj-path?)
         file (if (instance? File proj-path-or-file)
                proj-path-or-file
                (File. (str project-directory-pathname proj-path-or-file)))]
     (resource/make-file-resource workspace project-directory-pathname file [] editable-proj-path? unloaded-proj-path?))))

(defn find-resource
  ([workspace proj-path]
   (find-resource (g/now) workspace proj-path))
  ([basis workspace proj-path]
   (let [resources-by-proj-path (g/raw-property-value basis workspace :resource-map)]
     (get resources-by-proj-path proj-path))))

(defn resolve-workspace-resource
  ([workspace proj-path]
   (resolve-workspace-resource (g/now) workspace proj-path))
  ([basis workspace proj-path]
   (when (not-empty proj-path)
     (or (find-resource basis workspace proj-path)
         (file-resource basis workspace proj-path)))))

(defn make-proj-path->resource-fn [workspace evaluation-context]
  (let [basis @(:basis-ref evaluation-context)
        workspace-node (g/node-by-id basis workspace)
        project-path (g/raw-property-value* basis workspace-node :root)
        editable-proj-path? (g/raw-property-value* basis workspace-node :editable-proj-path?)
        unloaded-proj-path? (g/raw-property-value* basis workspace-node :unloaded-proj-path?)
        resources-by-proj-path (g/raw-property-value* basis workspace-node :resource-map)

        make-missing-file-resource
        (fn/memoize
          (fn make-missing-file-resource [proj-path]
            (let [file (io/file (str project-path proj-path))]
              (resource/make-file-resource workspace project-path file [] editable-proj-path? unloaded-proj-path?))))]

    (assert (not (g/error? resources-by-proj-path)))
    (assert (map? resources-by-proj-path))
    (fn proj-path->resource [proj-path]
      (when-not (coll/empty? proj-path)
        (or (resources-by-proj-path proj-path)
            (make-missing-file-resource proj-path))))))

(defn- absolute-proj-path? [^String path]
  (.startsWith path "/"))

(defn to-absolute-proj-path
  ([rel-path] (to-absolute-proj-path "" rel-path))
  ([base rel-path]
   (if (absolute-proj-path? rel-path)
     rel-path
     (str base "/" rel-path))))

(defn resolve-proj-path
  ^String [^File project-directory ^String base-proj-path ^String proj-path-or-relative-path]
  (if (absolute-proj-path? proj-path-or-relative-path)
    proj-path-or-relative-path
    (cond
      (nil? base-proj-path)
      (throw (ex-info
               (format "Unable to resolve relative path %s without a base-proj-path."
                       (pr-str proj-path-or-relative-path))
               {:relative-path proj-path-or-relative-path}))

      (not (resource/proj-path? base-proj-path))
      (throw (IllegalArgumentException. (str "base-proj-path is not a proj-path: " (pr-str base-proj-path))))

      :else
      (let [project-directory-path (path/of project-directory)
            base-file-path (path/of project-directory-path (subs base-proj-path 1))
            resolved-file-path (path/normalized (path/resolve-sibling base-file-path proj-path-or-relative-path))]
        (if-not (path/starts-with? resolved-file-path project-directory-path)
          (throw (IllegalArgumentException. (str "relative-path resolves to path outside the project-directory: " (pr-str proj-path-or-relative-path))))
          (let [resolved-file (io/file (if (path/exists? resolved-file-path)
                                         (path/actual-cased resolved-file-path)
                                         resolved-file-path))]
            (resource/file->proj-path project-directory resolved-file)))))))

(defn resolve-resource
  ([base-resource path]
   (resolve-resource (g/now) base-resource path))
  ([basis base-resource path]
   (when-not (coll/empty? path)
     (let [workspace (resource/workspace base-resource)
           project-directory (project-directory basis workspace)
           base-proj-path (resource/proj-path base-resource)
           proj-path (resolve-proj-path project-directory base-proj-path path)]
       (resolve-workspace-resource basis workspace proj-path)))))

(def ^:private default-user-resource-path "/templates/default.")
(def ^:private java-resource-path "templates/template.")

(defn- find-template-resource [proj-path->resource resource-type consider-user-resource]
  (when resource-type
    (let [resource-path (:template resource-type)
          ext (:ext resource-type)]
      (or
        ;; default user resource
        (when consider-user-resource
          (proj-path->resource (str default-user-resource-path ext)))

        ;; editor resource provided from extensions
        (when resource-path (proj-path->resource resource-path))

        ;; java resource
        (io/resource (str java-resource-path ext))))))

(defn make-read-opts
  "Captures workspace data for readers, sanitizers and dependency discovery.

  The resource-type maps, resource map and lookup functions use this snapshot
  without querying the graph. :template-resource-fn takes a resource-type and
  a boolean indicating whether to consider user templates."
  [basis workspace & {:as additional-kw-opts}]
  {:pre [(coll/every? keyword? (coll/keys additional-kw-opts))]}
  (let [project-directory (project-directory basis workspace)

        editable-proj-path?
        (g/raw-property-value basis workspace :editable-proj-path?)

        proj-path->resource (g/raw-property-value basis workspace :resource-map)

        existing-proj-path-fn
        (fn existing-proj-path-fn [value]
          (when (contains? proj-path->resource value)
            value))

        resolve-proj-path-fn
        (fn resolve-proj-path-fn [base-resource proj-path-or-relative-path]
          (let [base-proj-path (resource/proj-path base-resource)]
            (resolve-proj-path project-directory base-proj-path proj-path-or-relative-path)))

        editable->type-ext->resource-type
        {true (resource/resource-types-by-type-ext basis workspace true)
         false (resource/resource-types-by-type-ext basis workspace false)}

        proj-path->resource-type
        (fn proj-path->resource-type [proj-path]
          (if-let [resource (proj-path->resource proj-path)]
            (resource/lookup-resource-type resource editable->type-ext->resource-type)
            (let [editable (editable-proj-path? proj-path)
                  type-ext (resource/filename->type-ext proj-path)
                  type-ext->resource-type (editable->type-ext->resource-type editable)]
              (or (type-ext->resource-type type-ext)
                  (type-ext->resource-type resource/placeholder-resource-type-ext)))))

        template-resource-fn
        (fn template-resource-fn [resource-type consider-user-resource]
          (find-template-resource proj-path->resource resource-type consider-user-resource))]

    (assoc additional-kw-opts
      :editable->type-ext->resource-type editable->type-ext->resource-type
      :editable-proj-path? editable-proj-path?
      :existing-proj-path-fn existing-proj-path-fn
      :proj-path->resource proj-path->resource
      :proj-path->resource-type proj-path->resource-type
      :resolve-proj-path-fn resolve-proj-path-fn
      :template-resource-fn template-resource-fn)))

(defn evaluation-context-read-opts!
  "Returns the evaluation context's shared read options.

  :tx-cache/replace captures a fresh workspace snapshot."
  [workspace {:keys [basis-ref] :as evaluation-context} tx-cache-policy]
  (g/tx-cached-value! evaluation-context [:read-opts]
    (make-read-opts @basis-ref workspace)
    tx-cache-policy))

(defn template-resource [basis workspace resource-type consider-user-resource]
  (let [proj-path->resource (g/raw-property-value basis workspace :resource-map)]
    (find-template-resource proj-path->resource resource-type consider-user-resource)))

(defn has-template?
  ([workspace resource-type]
   (has-template? (g/now) workspace resource-type))
  ([basis workspace resource-type]
   (some? (template-resource basis workspace resource-type true))))

(defn template
  ([workspace resource-type]
   (template (g/now) workspace resource-type))
  ([basis workspace resource-type]
   (when-let [resource (template-resource basis workspace resource-type true)]
     (let [{:keys [read-fn write-fn]} resource-type]
       (if (and read-fn write-fn)
         ;; Sanitize the template.
         (let [read-opts (make-read-opts basis workspace)
               owner-resource (when (resource/resource? resource) resource)]
           (write-fn
             (with-open [reader (io/reader resource)]
               (read-fn read-opts owner-resource reader))))

         ;; Just read the file as-is.
         (with-open [reader (io/reader resource)]
           (slurp reader)))))))

(defn replace-template-name
  ^String [^String template ^String name]
  (let [escaped-name (protobuf/escape-string name)]
    (string/replace template "{{NAME}}" escaped-name)))

(defn- update-dependency-notifications! [workspace lib-results]
  (let [problem-results (filterv Library$Result/.problem lib-results)
        notifications (notifications workspace)]
    (if (coll/empty? problem-results)
      (notifications/close! notifications ::dependencies-problems)
      (let [show-fetch (coll/any? (fn [^Library$Result result]
                                    (let [problem (.problem result)]
                                      (or (instance? Library$Problem$Missing problem)
                                          (instance? Library$Problem$FetchFailed problem)
                                          (instance? Library$Problem$FailedHTTPRequest problem)
                                          (instance? Library$Problem$HttpConnectTimeout problem)
                                          (instance? Library$Problem$InstallFailed problem))))
                                  problem-results)
            show-open-project (coll/any? (fn [^Library$Result result]
                                           (let [problem (.problem result)]
                                             (or (instance? Library$Problem$InvalidArchive problem)
                                                 (instance? Library$Problem$DefoldMinVersion problem))))
                                         problem-results)]
        (notifications/show!
          notifications
          {:id ::dependencies-problems
           :type :error
           :message
           (localization/message
             "notification.fetch-libraries.problems"
             {"dependencies" (->> problem-results
                                  (mapv #(localization/transform (library/result-message %) dialogs/indent-with-bullet))
                                  (localization/join "\n"))})
           :actions
           (cond-> []
             show-fetch (conj {:message (localization/message "notification.fetch-libraries.action.fetch")
                               :on-action #(ui/execute-command (ui/contexts (ui/main-scene) true) :project.fetch-libraries nil)})
             show-open-project (conj {:message (localization/message "notification.fetch-libraries.action.open-game-project")
                                      :on-action #(ui/execute-command (ui/contexts (ui/main-scene) true) :file.open "/game.project")}))})))))

(defn set-project-dependencies! [workspace lib-results]
  (g/transact
    {:undoable false}
    (g/set-property workspace :dependencies lib-results))
  (update-dependency-notifications! workspace lib-results)
  lib-results)

(defn dependencies
  ([workspace]
   (g/with-auto-evaluation-context evaluation-context
     (dependencies workspace evaluation-context)))
  ([workspace evaluation-context]
   (g/node-value workspace :dependency-uris evaluation-context)))

(defn make-snapshot-info [workspace project-path dependencies snapshot-cache]
  (let [snapshot-info (resource-watch/make-snapshot-info workspace project-path dependencies snapshot-cache)
        resources (resource-watch/make-resource-map (:snapshot snapshot-info))
        manifest-present (coll/any? #(and (= :file (resource/source-type %))
                                          (= "archivemanifest" (resource/type-ext %)))
                                    (coll/vals resources))
        archive-output-paths (if-not manifest-present
                               #{}
                               (try
                                 (set (PackageArtifacts/generatedPaths (.toPath (io/file project-path))))
                                 (catch Exception error
                                   (g/error-fatal (ex-message error)))))]
    (-> snapshot-info
        (assoc :map resources)
        (assoc-in [:snapshot :archive-output-paths] archive-output-paths))))

(defn update-snapshot-cache! [workspace snapshot-cache]
  (g/transact
    {:undoable false}
    (g/set-property workspace :snapshot-cache snapshot-cache)))

(defn snapshot-cache [workspace]
  (g/node-value workspace :snapshot-cache))

(defn- is-plugin-clojure-file? [resource]
  (= "clj" (resource/ext resource)))

(defn- load-clojure-plugin! [workspace resource]
  (when-not (Boolean/getBoolean "defold.tests")
    (log/info :message (str "Loading plugin: " (resource/path resource))))
  ;; If an exception is thrown, we reset the system back to the point it was
  ;; before we attempted to load the plugin. This should be safe as long as
  ;; there are no concurrent graph system mutations. However, we could still end
  ;; up in a somewhat inconsistent state since the load-fn can perform mutations
  ;; outside the system, but this is probably better than nothing.
  ;; Keep the live observer and ID generators across rollback.
  (let [system-snapshot @g/*the-system*
        undo-stack-revisions-before (g/undo-stack-revisions)]
    (try
      (let [plugin-fn (load-string (slurp resource))]
        (when-not (ifn? plugin-fn)
          (throw
            (ex-info "Plugin must return a function."
                     {:return-value plugin-fn})))
        (plugin-fn workspace)
        (when (not= undo-stack-revisions-before (g/undo-stack-revisions))
          (throw
            (ex-info "Plugin must not create undo steps during load." {})))
        (when-not (Boolean/getBoolean "defold.tests")
          (log/info :message (str "Loaded plugin: " (resource/path resource)))))
      (catch Exception e
        (reset! g/*the-system* system-snapshot)
        (when (Boolean/getBoolean "defold.tests")
          (throw e))
        (log/error :message (str "Exception while loading plugin: " (resource/path resource))
                   :plugin-path (resource/path resource)
                   :exception e)
        (ui/run-later
          (dialogs/make-info-dialog
            (g/with-auto-evaluation-context evaluation-context
              (localization workspace evaluation-context))
            {:title (localization/message "dialog.plugin-load-error.title")
             :icon :icon/triangle-error
             :always-on-top true
             :header (localization/message "dialog.plugin-load-error.header" {"plugin" (resource/proj-path resource)})}))
        false))))

(defn load-clojure-editor-plugins! [workspace added]
  (->> added
       (filterv is-plugin-clojure-file?)
       ;; FIXME: hack for extension-spine: spineguiext.clj requires spineext.clj
       ;;        that needs to be loaded first
       (sort-by resource/proj-path util/natural-order)
       (run! #(load-clojure-plugin! workspace %))))

(defn show-plugin-resource-type-error-dialog! [type-ext exception localization]
  (log/error :message "Plugin Resource Type Error"
             :ext type-ext
             :exception exception)
  (dialogs/make-info-dialog
    localization
    {:title (localization/message "dialog.plugin-resource-type-error.title")
     :icon :icon/triangle-error
     :always-on-top true
     :header (localization/message "dialog.plugin-resource-type-error.header"
                                   {"ext" type-ext})}))

; Determine if the extension has plugins, if so, it needs to be extracted

(defn- jar-file? [resource]
  (= "jar" (resource/ext resource)))

; from native_extensions.clj
(defn- extension-root?
  [resource]
  (some #(= "ext.manifest" (resource/resource-name %)) (resource/children resource)))

(defn- find-parent [basis resource]
  (let [workspace (resource/workspace resource)
        proj-path (resource/proj-path resource)]
    (some->> (resource/parent-proj-path proj-path)
             (find-resource basis workspace))))

(defn- is-extension-file? [basis resource]
  (or (extension-root? resource)
      (if-some [parent-resource (find-parent basis resource)]
        (recur basis parent-resource)
        false)))

(defn- is-plugin-file? [basis resource]
  (and
    (= :file (resource/source-type resource))
    (string/includes? (resource/proj-path resource) "/plugins/")
    (is-extension-file? basis resource)))

(defn- shared-library? [resource]
  (contains? #{"dylib" "dll" "so"} (resource/ext resource)))

(defn- add-to-path-property [propertyname path]
  (let [current (System/getProperty propertyname)
        newvalue (if current
                   (str current File/pathSeparator path)
                   path)]
    (System/setProperty propertyname newvalue)))

(defn- register-jar-file! [jar-file]
  (.addURL ^DynamicClassLoader java/class-loader (io/as-url jar-file)))

(defn- native-library-parent-dir-allowed? [parent-dir-name]
  (->> (Platform/getHostPlatform)
       .getExtenderPaths
       (some #(= parent-dir-name %))
       boolean))

(defn- register-shared-library-file! [^File shared-library-file]
  (let [parent-dir-file (.getParentFile shared-library-file)]
    (when (native-library-parent-dir-allowed? (.getName parent-dir-file))
      (let [parent-dir (str parent-dir-file)]
        (add-to-path-property "jna.library.path" parent-dir)
        (add-to-path-property "java.library.path" parent-dir)))))

(defn unpack-resource!
  ([workspace resource]
   (unpack-resource! workspace nil resource))
  ([workspace infix-path resource]
   (let [resource-path (str infix-path (resource/proj-path resource))
         target-file (plugin-path workspace resource-path)]
     (try
       (fs/create-parent-directories! target-file)
       (with-open [is (io/input-stream resource)]
         (io/copy is target-file))
       (when (string/includes? resource-path "/plugins/bin/")
         (.setExecutable target-file true))
       (when (jar-file? resource)
         (register-jar-file! target-file))
       (when (shared-library? resource)
         (register-shared-library-file! target-file))
       true
       (catch FileNotFoundException e
         (notifications/show!
           (notifications workspace)
           {:id ::reload-plugins-failed
            :type :warning
            :message (localization/message
                       "notification.reload-plugins-failed"
                       {"file" (str target-file)
                        "error" (.getMessage e)})
            :actions [{:message (localization/message "notification.reload-plugins-failed.action.restart")
                       :on-action #(ui/execute-command
                                     (ui/contexts (ui/main-scene) true)
                                     :app.restart
                                     nil)}]})
         false)))))

(defn- delete-directory-recursive [^File file]
  ;; Recursively delete a directory. // https://gist.github.com/olieidel/c551a911a4798312e4ef42a584677397
  ;; when `file` is a directory, list its entries and call this
  ;; function with each entry. can't `recur` here as it's not a tail
  ;; position, sadly. could cause a stack overflow for many entries?
  ;; thanks to @nikolavojicic for the idea to use `run!` instead of
  ;; `doseq` :)
  (when (.isDirectory file)
    (run! delete-directory-recursive (.listFiles file)))
  ;; delete the file or directory. if it's a file, it's easily
  ;; deletable. if it's a directory, we already have deleted all its
  ;; contents with the code above (remember?)
  (io/delete-file file))

(defn clean-editor-plugins! [workspace]
  ; At startup, we want to remove the plugins in order to avoid having issues copying the .dll on Windows
  (let [dir (plugin-path workspace)]
    (when (.exists dir)
      (delete-directory-recursive dir))))

(def ^:private plugin-zip-names
  (let [platform (Platform/getHostPlatform)]
    {"/plugins/common.zip" 0
     (str "/plugins/" (.getOs platform) ".zip") 1
     (str "/plugins/" (.getPair platform) ".zip") 2}))

(defn- plugin-zip-priority [resource]
  (plugin-zip-names (re-find #"/plugins/[^/]+\.zip" (resource/proj-path resource))))

(defn- plugin-zip? [resource]
  (let [path (resource/proj-path resource)]
    (some? (some #(string/ends-with? path %) (keys plugin-zip-names)))))

(defn- unpack-plugin-zip! [workspace resource]
  {:pre [(string/ends-with? (resource/proj-path resource) ".zip")]}
  (when (unpack-resource! workspace resource)
    (let [proj-path (resource/proj-path resource)
          plugin-file (plugin-path workspace proj-path)
          infix-path (resource/parent-proj-path proj-path)]
      (run! #(unpack-resource! workspace infix-path %)
            (eduction
              (mapcat resource/resource-seq)
              (filter #(= :file (resource/source-type %)))
              (:tree (resource/load-zip-resources workspace plugin-file)))))))

(defn unpack-editor-plugins! [basis workspace changed]
  ;; Used for unpacking the .jar files and shared libraries (.so, .dylib, .dll).
  ;; TODO: Handle removed plugins (e.g. a dependency was removed).
  (let [[plugin-zips resources]
        (->> changed
             (filter #(is-plugin-file? basis %))
             (coll/separate-by plugin-zip?))

        plugin-zips
        (->> plugin-zips
             (into []
                   (comp
                     (map #(find-parent basis %))
                     (distinct)
                     (mapcat resource/children)
                     (filter plugin-zip?)))
             (sort-by plugin-zip-priority))]

    (run! #(unpack-plugin-zip! workspace %) plugin-zips)
    (run! #(unpack-resource! workspace %) resources)
    (boolean (or (coll/not-empty plugin-zips) (coll/not-empty resources)))))

(defn- sync-snapshot-errors-notifications! [workspace old-errors new-errors]
  (when (or old-errors new-errors)
    (letfn [(errors->collision-resource-path+statuses [errors]
              (into #{}
                    (comp
                      (filter #(= :collision (:type %)))
                      (mapcat :collisions)
                      (filter #(re-matches #"^/[^/]*$" (key %))))
                    errors))
            (collision-notification-id [resource-path]
              [::resource-collision-notification resource-path])]
      (let [old-collisions (errors->collision-resource-path+statuses old-errors)
            new-collisions (errors->collision-resource-path+statuses new-errors)
            removed (set/difference old-collisions new-collisions)
            added (set/difference new-collisions old-collisions)
            notifications-node (notifications workspace)]
        (doseq [[resource-path] removed]
          (notifications/close! notifications-node (collision-notification-id resource-path)))
        (doseq [[resource-path {:keys [source] :as status}] (sort-by key added)]
          (notifications/show!
            notifications-node
            {:type :warning
             :id (collision-notification-id resource-path)
             :message (localization/message
                        (case source
                          :library "notification.resource-collision.library.warning"
                          :builtins "notification.resource-collision.builtins.warning"
                          "notification.resource-collision.directory.warning")
                        {"resource" resource-path
                         "library" (:library status)})}))))))

(defn resource-sync!
  ([workspace]
   (resource-sync! workspace []))
  ([workspace moved-files]
   (resource-sync! workspace moved-files progress/null-render-progress!))
  ([workspace moved-files render-progress!]
   (let [snapshot-info (make-snapshot-info workspace (project-directory workspace) (dependencies workspace) (snapshot-cache workspace))
         {new-snapshot :snapshot new-map :map new-snapshot-cache :snapshot-cache} snapshot-info]
     (update-snapshot-cache! workspace new-snapshot-cache)
     (resource-sync! workspace moved-files render-progress! new-snapshot new-map)))
  ([workspace moved-files render-progress! new-snapshot new-map & {:keys [verify-moved-contents]}]
   (let [project-directory (project-directory workspace)

         physical-moved-proj-paths
         (coll/into-> moved-files []
           (keep (fn [[src tgt]]
                   (let [src-path (resource/file->proj-path project-directory src)
                         tgt-path (resource/file->proj-path project-directory tgt)]
                     (assert (some? src-path) (str "project does not contain source " (pr-str src)))
                     (assert (some? tgt-path) (str "project does not contain target " (pr-str tgt)))
                     (when (not= src-path tgt-path)
                       [src-path tgt-path])))))

         old-snapshot (g/node-value workspace :resource-snapshot)
         old-map (resource-watch/make-resource-map old-snapshot)
         moved-proj-paths (resource/expand-resource-moves physical-moved-proj-paths old-map new-map)
         changes (resource-watch/diff old-snapshot new-snapshot)
         changed (or (not (resource-watch/empty-diff? changes)) (coll/not-empty moved-proj-paths))
         archive-output-paths (:archive-output-paths new-snapshot #{})]
     (sync-snapshot-errors-notifications! workspace (:errors old-snapshot) (:errors new-snapshot))
     (when (or changed (not= archive-output-paths (g/node-value workspace :archive-output-paths)))
       (g/transact
         {:undoable false}
         [(g/set-property workspace :archive-output-paths archive-output-paths)
          (when changed (g/set-property workspace :resource-snapshot new-snapshot))]))
     (when changed
       (let [changes (coll/update-vals changes coll/filterv-> #(= :file (resource/source-type %)))
             move-source-paths (map first moved-proj-paths)
             move-target-paths (map second moved-proj-paths)
             chain-moved-paths (set/intersection (set move-source-paths) (set move-target-paths))
             merged-target-paths (set (map first (filter (fn [[k v]] (> v 1)) (frequencies move-target-paths))))
             moved (keep (fn [[source-path target-path]]
                           (when-not (or
                                       ;; resource sync currently can't handle chained moves, so refactoring is
                                       ;; temporarily disabled for those cases (no move pair)
                                       (chain-moved-paths source-path) (chain-moved-paths target-path)
                                       ;; also can't handle merged targets, multiple files with same name moved to same dir
                                       (merged-target-paths target-path))
                             (let [src-resource (old-map source-path)
                                   tgt-resource (new-map target-path)]
                               ;; We used to (assert (some? src-resource)), but this could fail for instance if
                               ;; * source-path refers to a .dotfile (like .DS_Store) that we ignore in resource-watch
                               ;; * Some external process has created a file in a to-be-moved directory and we haven't run a resource-sync! before the move
                               ;; We handle these cases by ignoring the move. Any .dotfiles will stay ignored, and any new files will pop up as :added
                               ;;
                               ;; We also used to (assert (some? tgt-resource)) but an arguably very unlikely case is that the target of the move is
                               ;; deleted from disk after the move but before the snapshot.
                               ;; We handle that by ignoring the move and effectively treating target as just :removed.
                               ;; The source will be :removed or :changed (if a library snuck in).
                               (cond
                                 (nil? src-resource)
                                 (do (log/warn :msg (str "can't find source of move " source-path)) nil)

                                 (nil? tgt-resource)
                                 (do (log/warn :msg (str "can't find target of move " target-path)) nil)

                                 (and (= :file (resource/source-type src-resource))
                                      (= :file (resource/source-type tgt-resource))) ; paranoia
                                 [src-resource tgt-resource]))))
                         moved-proj-paths)

             changes-with-moved
             (cond-> (assoc changes :moved moved)
               verify-moved-contents (assoc :verify-moved-contents true))]
         (assert (= (count (distinct (map (comp resource/proj-path first) moved)))
                    (count (distinct (map (comp resource/proj-path second) moved)))
                    (count moved))) ; no overlapping sources, dito targets
         (assert (= (count (distinct (concat (map (comp resource/proj-path first) moved)
                                             (map (comp resource/proj-path second) moved))))
                    (* 2 (count moved)))) ; no chained moves src->tgt->tgt2...
         (assert (empty? (set/intersection (set (map (comp resource/proj-path first) moved))
                                           (set (map resource/proj-path (:added changes)))))) ; no move-source is in :added
         (try
           (let [listeners @(g/node-value workspace :resource-listeners)
                 total-progress-size (transduce (map first) + 0 listeners)]
             (loop [listeners listeners
                    parent-progress (progress/make localization/empty-message total-progress-size)]
               (when-some [[progress-span listener] (first listeners)]
                 (resource/handle-changes listener changes-with-moved
                                          (progress/nest-render-progress render-progress! parent-progress progress-span))
                 (recur (next listeners)
                        (progress/advance parent-progress progress-span)))))
           (finally
             (render-progress! progress/done)))))
     changes)))

(defn add-resource-listener! [workspace progress-span listener]
  (swap! (g/node-value workspace :resource-listeners) conj [progress-span listener]))

(defn prepend-resource-listener! [workspace progress-span listener]
  ;; Used from tests that need to interrogate the resource change plan before it
  ;; is executed.
  (swap! (g/node-value workspace :resource-listeners)
         (fn [resource-listener-entries]
           (let [resource-listener-entry [progress-span listener]]
             (into [resource-listener-entry]
                   resource-listener-entries)))))

(g/defnode Workspace
  (property root g/Str
            (set (gu/immutable-property-setter root)))
  (property dependencies g/Any)
  (property opened-files g/Any)
  (property resource-snapshot g/Any (default resource-watch/empty-snapshot)
            (set (fn [evaluation-context self _old-value new-value]
                   (let [basis @(:basis-ref evaluation-context)
                         editable-proj-path? (g/raw-property-value basis self :editable-proj-path?)
                         unloaded-proj-path? (g/raw-property-value basis self :unloaded-proj-path?)
                         project-directory-pathname (g/raw-property-value basis self :root)]
                     (when-not (and (ifn? editable-proj-path?)
                                    (ifn? unloaded-proj-path?)
                                    (string? project-directory-pathname))
                       (throw
                         (ex-info "The Workspace must be fully initialized before the :resource-snapshot property can be set."
                                  {:editable-proj-path? editable-proj-path?
                                   :unloaded-proj-path? unloaded-proj-path?
                                   :project-directory-pathname project-directory-pathname})))
                     (let [project-directory (io/as-file project-directory-pathname)
                           resources (:resources new-value)
                           root-file-resource (resource/make-file-resource self project-directory-pathname project-directory resources editable-proj-path? unloaded-proj-path?)
                           resource-tree (sort-resource-tree root-file-resource)
                           resource-list (vec (sort-by resource/proj-path util/natural-order (resource/resource-seq resource-tree)))
                           resource-map (coll/pair-map-by resource/proj-path identity resource-list)]
                       (g/set-properties self
                         :resource-tree resource-tree
                         :resource-list resource-list
                         :resource-map resource-map))))))
  (property resource-tree FileResource) ; Assigned from resource-snapshot property setter.
  (property resource-list g/Any) ; Assigned from resource-snapshot property setter.
  (property resource-map g/Any) ; Assigned from resource-snapshot property setter.
  (property resource-listeners g/Any)
  (property archive-output-paths g/Any (default #{}))
  (property view-types g/Any (default {:default {:id :default}}))
  (property resource-types g/Any
            (set (fn set-resource-types [_evaluation-context self old-value new-value]
                   (let [gui-resource-type (get new-value "gui")]
                     (when (not= (get old-value "gui") gui-resource-type)
                       (g/set-property self :gui-resource-type gui-resource-type))))))
  ;; GUI scenes consume only this registration. Publishing it separately avoids
  ;; invalidating their graphs when unrelated plugin resource types change.
  (property gui-resource-type g/Any)
  (property resource-types-non-editable g/Any)
  (property snapshot-cache g/Any (default {}))
  (property build-settings g/Any)
  (property editable-proj-path? g/Any
            (set (gu/immutable-property-setter editable-proj-path?)))
  (property unloaded-proj-path? g/Any
            (set (gu/immutable-property-setter unloaded-proj-path?)))
  (property resource-kind-extensions g/Any (default {:atlas ["atlas" "tilesource"]}))
  (output potential-dependencies-by-ext g/Any :cached
          (g/fnk [resource-types resource-types-non-editable resource-kind-extensions]
            (potential-dependencies/resolve-by-ext
              resource-types resource-types-non-editable resource-kind-extensions)))
  (property node-attachments g/Any (default {}))
  (property localization g/Any)

  (input code-preprocessors g/NodeID :cascade-delete)
  (input notifications g/NodeID :cascade-delete)

  (output dependency-uris g/Any (g/fnk [dependencies] (mapv Library$Result/.uri dependencies))))

(defn node-attachments [basis workspace]
  (g/raw-property-value basis workspace :node-attachments))

;; SDK api
(defn register-resource-kind-extension [workspace resource-kind extension]
  (g/non-undoable
    (g/update-property
      workspace :resource-kind-extensions
      (fn [extensions-by-resource-kind]
        (if-some [extensions (extensions-by-resource-kind resource-kind)]
          (if (neg? (coll/index-of extensions extension))
            (assoc extensions-by-resource-kind resource-kind (conj extensions extension))
            extensions-by-resource-kind) ; Already registered, return unaltered.
          (throw (IllegalArgumentException. (str "Unsupported resource-kind:" resource-kind))))))))

(defn resource-kind-extensions [workspace resource-kind evaluation-context]
  ;; TODO: This is often abused inside production functions, but this data
  ;; should really be passed through graph connections.
  (let [extensions-by-resource-kind (g/node-value workspace :resource-kind-extensions evaluation-context)]
    (or (extensions-by-resource-kind resource-kind)
        (throw (IllegalArgumentException. (str "Unsupported resource-kind:" resource-kind))))))

(defn make-build-settings
  [prefs]
  {:compress-textures? (prefs/get prefs [:build :texture-compression])})

(defn update-build-settings!
  [workspace prefs]
  (g/transact
    {:undoable false}
    (g/set-property workspace :build-settings (make-build-settings prefs))))

(defn artifact-map [workspace]
  (g/user-data workspace ::artifact-map))

(defn artifact-map! [workspace artifact-map]
  (g/user-data! workspace ::artifact-map artifact-map))

(defn etags [workspace]
  (g/user-data workspace ::etags))

(defn etag [workspace proj-path]
  (get (etags workspace) proj-path))

(defn etags! [workspace etags]
  (g/user-data! workspace ::etags etags))

(defn- artifact-map-file
  ^File [workspace]
  (io/file (build-path workspace) ".artifact-map"))

(defn- try-read-artifact-map [^File file]
  (when (.exists file)
    (try
      (with-open [reader (PushbackReader. (io/reader file))]
        (edn/read reader))
      (catch Exception error
        (log/warn :msg "Failed to read artifact map. Build cache invalidated." :exception error)
        nil))))

(defn artifact-map->etags [artifact-map]
  (when (seq artifact-map)
    (into {}
          (map (juxt key (comp :etag val)))
          artifact-map)))

(defn load-build-cache! [workspace]
  (let [file (artifact-map-file workspace)
        artifact-map (try-read-artifact-map file)
        etags (artifact-map->etags artifact-map)]
    (artifact-map! workspace artifact-map)
    (etags! workspace etags)
    nil))

(defn save-build-cache! [workspace]
  (let [file (artifact-map-file workspace)
        artifact-map (artifact-map workspace)]
    (if (empty? artifact-map)
      (fs/delete-file! file)
      (let [saved-artifact-map (into (sorted-map) artifact-map)]
        (fs/create-file! file (pr-str saved-artifact-map))))
    nil))

(defn clear-build-cache! [workspace]
  (let [file (artifact-map-file workspace)]
    (artifact-map! workspace nil)
    (etags! workspace nil)
    (fs/delete-file! file)
    nil))

(defn- make-editable-proj-path-predicate [non-editable-directory-proj-paths]
  {:pre [(vector? non-editable-directory-proj-paths)
         (coll/every? resource/proj-path? non-editable-directory-proj-paths)]}
  (fn editable-proj-path? [proj-path]
    (not-any? (fn [non-editable-directory-proj-path]
                ;; A proj-path is considered non-editable if it matches or is
                ;; located below a non-editable directory. Thus, the character
                ;; immediately following the non-editable directory should be a
                ;; slash, or should be the end of the proj-path string. We can
                ;; test this fact before matching the non-editable directory
                ;; path against the beginning of the proj-path to make the test
                ;; more efficient.
                (case (get proj-path (count non-editable-directory-proj-path))
                  (\/ nil) (string/starts-with? proj-path non-editable-directory-proj-path)
                  false))
              non-editable-directory-proj-paths)))

(defn has-non-editable-directories?
  ([workspace]
   (has-non-editable-directories? (g/now) workspace))
  ([basis workspace]
   (not= fn/constantly-true
         (g/raw-property-value basis workspace :editable-proj-path?))))

(defn make-workspace [project-path build-settings workspace-config localization]
  (let [project-directory (.getCanonicalFile (io/file project-path))
        unloaded-proj-path? (resource/defunload-pred project-directory)
        editable-proj-path? (if-some [non-editable-directory-proj-paths (not-empty (:non-editable-directories workspace-config))]
                              (make-editable-proj-path-predicate non-editable-directory-proj-paths)
                              fn/constantly-true)]
    (first
      (g/tx-nodes-added
        (g/transact
          {:undoable false}
          (g/make-nodes [workspace [Workspace
                                    :root (.getPath project-directory)
                                    :opened-files (atom #{})
                                    :resource-listeners (atom [])
                                    :build-settings build-settings
                                    :editable-proj-path? editable-proj-path?
                                    :unloaded-proj-path? unloaded-proj-path?
                                    :localization localization]
                         code-preprocessors code.preprocessors/CodePreprocessorsNode
                         notifications notifications/NotificationsNode]
            (concat
              (g/connect notifications :_node-id workspace :notifications)
              (g/connect code-preprocessors :_node-id workspace :code-preprocessors))))))))

(defn register-view-type
  "Register a new view type that can be used by resources

  Required kv-args:
    :id       keyword identifying the view type
    :label    a label for the view type shown in the editor, localization
              MessagePattern or a string

  Optional kv-args:
    :make-view-fn          fn of parent (AnchorPane), resource node and
                           opts that should create new view node, set it up and
                           return the node id; opts is a map that will contain:
                           - :app-view
                           - :select-fn
                           - :prefs
                           - :project
                           - :workspace
                           - :tab (Tab instance)
                           - all opts from resource-type's :view-opts
                           - any extra opts passed from the code
                           if not present, the resource will be opened in
                           the OS-associated application
    :make-preview-fn       fn of resource node, opts, width and height
                           that should return a node id with :image output (with
                           value of type Image); opts is a map with:
                           - :app-view
                           - :select-fn
                           - :project
                           - :workspace
                           - all opts from resource-type's :view-opts
                           This preview will be used in select resource dialog
                           on hover over resources
    :dispose-preview-fn    fn of node id returned by :make-preview-fn, will be
                           invoked on preview dispose
    :focus-fn              fn of node id returned by :make-view-fn and opts,
                           will be called on resource open request, opts will
                           only contain data passed from the code (e.g.
                           :cursor-range)
    :open-resource-args-coercer
                           editor-script coercer for view-specific
                           editor.ui.open_resource args; should return a map of
                           opts to pass to the view
    :text-selection-fn     fn of node id returned by :make-view-fn, should
                           return selected text as a string or nil; will be used
                           to pre-populate Open Assets and Search in Files
                           dialogs"
  [workspace & {:keys [id label make-view-fn make-preview-fn dispose-preview-fn focus-fn open-resource-args-coercer text-selection-fn]}]
  (let [view-type (merge {:id    id
                          :label label}
                         (when make-view-fn
                           {:make-view-fn make-view-fn})
                         (when make-preview-fn
                           {:make-preview-fn make-preview-fn})
                         (when dispose-preview-fn
                           {:dispose-preview-fn dispose-preview-fn})
                         (when focus-fn
                           {:focus-fn focus-fn})
                         (when open-resource-args-coercer
                           {:open-resource-args-coercer open-resource-args-coercer})
                         (when text-selection-fn
                           {:text-selection-fn text-selection-fn}))]
    (g/non-undoable
      (g/update-property workspace :view-types assoc (:id view-type) view-type))))
