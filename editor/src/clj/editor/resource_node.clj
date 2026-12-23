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

(ns editor.resource-node
  "Define the concept of a project, and its Project node type. This namespace bridges between Eclipse's workbench and
  ordinary paths."
  (:require [clojure.java.io :as io]
            [dynamo.graph :as g]
            [editor.code.util :as code.util]
            [editor.core :as core]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.localization :as localization]
            [editor.outline :as outline]
            [editor.potential-dependencies :as potential-dependencies]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-io :as resource-io]
            [editor.settings-core :as settings-core]
            [editor.types :as types]
            [editor.workspace :as workspace]
            [internal.graph.types :as gt]
            [util.coll :as coll]
            [util.digest :as digest]
            [util.fn :as fn]))

(set! *warn-on-reflection* true)

(def unknown-icon "icons/32/Icons_29-AT-Unknown.png")

(defn make-save-data [node-id resource save-value dirty]
  {:pre [(g/node-id? node-id)
         (resource/resource? resource)
         (boolean? dirty)]}
  {:node-id node-id ; Used to update the source-value after saving.
   :resource resource
   :dirty dirty
   :save-value save-value})

(defn save-content
  ^String [save-value resource-type]
  (when (some? save-value)
    (when-let [write-fn (:write-fn resource-type)]
      (write-fn save-value))))

(defn save-data-content
  ^String [{:keys [resource save-value]}]
  (let [resource-type (resource/resource-type resource)]
    (save-content save-value resource-type)))

(defn save-data-sha256 [save-data disk-sha256]
  (if (g/error-value? save-data)
    save-data
    (if-let [content (save-data-content save-data)]
      ;; TODO(save-value-cleanup): Can we digest the save-value without converting it to a string?
      (digest/string->sha256-hex content)
      (or disk-sha256
          (let [resource (:resource save-data)
                node-id (:node-id save-data)]
            (resource-io/with-error-translation resource node-id :sha256
              (resource/resource->sha256-hex resource)))))))

(defn dirty-save-value? [save-value source-value]
  (and (some? source-value)
       (some? save-value)
       (not= source-value save-value)))

(g/defnk produce-save-data [_node-id resource save-value source-value]
  (make-save-data _node-id resource save-value (dirty-save-value? save-value source-value)))

(defn cached-disk-sha256 [basis node-id]
  ;; Reload needs the old digest even if the file has changed.
  (let [read-result
        (g/raw-property-value basis node-id :source-value+disk-sha256)]
    (when (map-entry? read-result)
      (val read-result))))

(g/defnk produce-source-value+disk-sha256
  [^:unsafe _evaluation-context _node-id ^:unsafe _this resource ^:try source-value+disk-sha256]
  (or source-value+disk-sha256
      (when (g/shell-node? _this)
        ;; Only an unread shell consults the workspace. Its read is recorded in
        ;; this evaluation context and file changes replace it on resource-sync.
        (let [workspace (resource/workspace resource)

              {:keys [editable->type-ext->resource-type] :as read-opts}
              (workspace/evaluation-context-read-opts! workspace _evaluation-context :tx-cache/reuse)

              resource-type
              (resource/lookup-resource-type resource editable->type-ext->resource-type)

              read-source
              (fn read-source []
                (resource-io/read-source-value+disk-sha256 read-opts _node-id resource resource-type))]
          (if (:active-materialization _evaluation-context)
            ;; The loader installs the property in its transaction. Until then
            ;; the loader and dependency scan must share this disk read.
            (g/tx-cached-value! _evaluation-context [::shell-read _node-id] (read-source) :tx-cache/reuse)
            (when-let [read-result (read-source)]
              (g/initialize-shell-properties! _node-id {:source-value+disk-sha256 read-result} _evaluation-context)
              read-result))))))

(g/defnk produce-lines [_node-id resource save-value]
  (if (nil? save-value)
    (resource-io/with-error-translation resource _node-id :lines
      (let [content (slurp resource)]
        (code.util/split-lines content)))
    (let [resource-type (resource/resource-type resource)
          content (save-content save-value resource-type)]
      (code.util/split-lines content))))

(g/defnk produce-sha256 [save-data disk-sha256]
  (save-data-sha256 save-data disk-sha256))

(defn dependency-classifications [read-opts node-id resource non-materializing-save-value-ref]
  (let [resource-type
        (resource/lookup-resource-type resource (:editable->type-ext->resource-type read-opts))]
    (if-not (:dependencies-fn resource-type)
      {}
      (let [source-value @non-materializing-save-value-ref]
        (if (g/error-value? source-value)
          source-value
          (resource-io/dependency-classifications read-opts node-id resource resource-type source-value))))))

(g/defnk produce-dependency-classifications
  [^:unsafe _evaluation-context _node-id ^:lazy non-materializing-save-value resource]
  ;; Share read options within the evaluation. The cache tracks the resource
  ;; and its source. Hash references in .go and .collection files can stay
  ;; stale when only the referenced file is added or removed.
  (let [workspace (resource/workspace resource)

        read-opts
        (workspace/evaluation-context-read-opts! workspace _evaluation-context :tx-cache/reuse)]
    (dependency-classifications read-opts _node-id resource non-materializing-save-value)))

(g/defnode ResourceNode
  (inherits core/Scope)
  (inherits outline/OutlineNode)
  (inherits resource/ResourceNode)

  (property loaded g/Bool :non-materializing :unjammable (default false)
            (dynamic visible (g/constantly false)))

  ;; Disk state is updated non-undoably when reading, loading or saving.
  ;; Nil until read, then an ErrorValue or a pair with independently optional
  ;; components.
  (property source-value+disk-sha256 g/Any :non-materializing :unjammable
            (dynamic visible (g/constantly false))
            (value produce-source-value+disk-sha256))

  ;; Shells retain successful reads in their original representation. Loading
  ;; reuses that value, and dirty checking compares it with :save-value.
  (output source-value g/Any :non-materializing :unjammable
          (g/fnk [_node-id resource ^:try source-value+disk-sha256]
            (resource-io/guarded-source-value
              _node-id resource
              (if (map-entry? source-value+disk-sha256)
                (key source-value+disk-sha256)
                source-value+disk-sha256))))
  (output disk-sha256 g/Str :non-materializing :unjammable
          (g/fnk [^:try source-value+disk-sha256]
            (if (map-entry? source-value+disk-sha256)
              (val source-value+disk-sha256)
              source-value+disk-sha256)))
  (output non-materializing-save-value g/Any :non-materializing
          (g/fnk [^:unsafe _this ^:try save-value ^:try source-value]
            (if (or (nil? save-value)
                    (g/shell-node? _this))
              source-value
              save-value)))
  (output dependency-classifications g/Any :cached :non-materializing produce-dependency-classifications)

  (output save-data g/Any :cached produce-save-data)
  (output save-value g/Any (g/constantly nil))
  (output lines types/Lines produce-lines)

  (output dirty g/Bool (g/fnk [save-data] (:dirty save-data false)))
  (output node-id+resource g/Any :non-materializing :unjammable
          (g/fnk [_node-id resource]
            [_node-id resource]))
  ;; Jammed when defective.
  (output valid-node-id+type+resource g/Any :non-materializing
          (g/fnk [_node-id _this resource]
            (let [node-type (g/node-type _this)]
              [_node-id node-type resource])))
  (output own-build-errors g/Any (g/constantly nil))
  (output build-targets g/Any (g/constantly []))
  (output node-outline outline/OutlineData :cached
          (g/fnk [_node-id _overridden-properties child-outlines own-build-errors resource source-outline]
            (let [rt (resource/resource-type resource)]
              {:node-id _node-id
               :node-outline-key (or (:ext rt) "unknown")
               :label (or (:label rt) (:ext rt) (localization/message "outline.unknown"))
               :icon (or (:icon rt) unknown-icon)
               :children (cond-> child-outlines source-outline (into (:children source-outline)))
               :outline-error? (g/error-fatal? own-build-errors)
               :outline-overridden? (not (empty? _overridden-properties))})))
  (output sha256 g/Str :cached produce-sha256))

;; TODO(save-value-cleanup): Can we remove this now?
(g/defnode NonEditableResourceNode
  (inherits ResourceNode)

  (output save-data g/Any (g/constantly nil))
  (output save-value g/Any (g/constantly nil)))

(definline node-loaded? [basis resource-node]
  `(g/raw-property-value* ~basis ~resource-node :loaded))

(defn loaded?
  "Returns true if the specified node-id corresponds to a resource that has been
  loaded. The node-id must refer to an existing resource node. A resource node
  can exist in the graph in an unloaded state, for example if its
  proj-path matches a pattern listed in the .defunload file."
  ([resource-node-id]
   (loaded? (g/now) resource-node-id))
  ([basis resource-node-id]
   (let [resource-node (g/node-by-id basis resource-node-id)]
     (assert (some? resource-node) (str "Node not found: " resource-node-id))
     (assert (g/node-instance*? ResourceNode resource-node))
     (node-loaded? basis resource-node))))

(defn resource
  ([resource-node-id]
   (resource (g/now) resource-node-id))
  ([basis resource-node-id]
   (let [resource-node (g/node-by-id basis resource-node-id)]
     (assert (g/node-instance*? resource/ResourceNode resource-node))
     (resource/node-resource basis resource-node))))

(defn as-resource
  ([node-id]
   (as-resource (g/now) node-id))
  ([basis node-id]
   (when-some [node (g/node-by-id basis node-id)]
     (when (g/node-instance*? resource/ResourceNode node)
       (resource/node-resource basis node)))))

(defn as-resource-original
  ([node-id]
   (as-resource-original (g/now) node-id))
  ([basis node-id]
   (when-some [node (g/node-by-id basis node-id)]
     (when (and (nil? (gt/original node))
                (g/node-instance*? resource/ResourceNode node))
       (resource/node-resource basis node)))))

(defn dirty?
  ([resource-node-id]
   (g/valid-node-value resource-node-id :dirty))
  ([resource-node-id evaluation-context]
   (g/valid-node-value resource-node-id :dirty evaluation-context)))

(defn- resource-field-value-path-pattern? [pb-class field-value-path-pattern]
  ;; Check paths at registration time so a misspelled field or missing list
  ;; index cannot silently keep a dependency out of scene preparation.
  (and (vector? field-value-path-pattern)
       (loop [pb-class pb-class
              field-value-path-pattern field-value-path-pattern]
         (when-let [{:keys [field-kind value-class value-type-kw] :as field-info}
                    (get (protobuf/field-infos pb-class) (first field-value-path-pattern))]
           (let [selector (get field-value-path-pattern 1)

                 step
                 (case field-kind
                   :pb-field-kind/list (when (or (= :* selector) (nat-int? selector)) 2)
                   :pb-field-kind/map (when (some? selector) 2)
                   1)]
             (and step
                  (if (= step (count field-value-path-pattern))
                    (protobuf/resource-field? field-info)
                    (and (= :message value-type-kw)
                         (recur value-class (subvec field-value-path-pattern step))))))))))

(defn- matches-field-value-path? [field-value-path field-value-path-pattern]
  (let [field-value-path-pattern-length (count field-value-path-pattern)]
    (and (= field-value-path-pattern-length
            (count field-value-path))
         (loop [index 0]
           (or (= index field-value-path-pattern-length)
               (let [element (field-value-path-pattern index)]
                 (and (or (= :* element)
                          (= element (field-value-path index)))
                      (recur (inc index)))))))))

(defn- make-ddf-dependencies-fn-raw
  [^Class pb-class & {:keys [editor-resource-field-value-paths]}]
  {:pre [(protobuf/pb-class? pb-class)
         (or (nil? editor-resource-field-value-paths)
             (and (set? editor-resource-field-value-paths)
                  (coll/every? #(resource-field-value-path-pattern? pb-class %)
                               editor-resource-field-value-paths)))]}
  (fn ddf-dependencies-fn [{:keys [resolve-proj-path-fn]} owner-resource pb-map]
    {:pre [(map? pb-map)]} ; pb-class instance in map format.
    (coll/reduce-> (protobuf/resource-field-value-paths pb-class pb-map) {}
      (remove (comp coll/empty? second))
      (fn [result [field-path path]]
        (let [proj-path (resolve-proj-path-fn owner-resource path)

              classifications
              (if (or (nil? editor-resource-field-value-paths)
                      (coll/any? #(matches-field-value-path? field-path %)
                                 editor-resource-field-value-paths))
                #{:dependency :editor-dependency}
                #{:dependency})]
          ;; The same resource may occur in fields with different uses.
          (update result proj-path coll/merge classifications))))))

(def make-ddf-dependencies-fn (fn/memoize make-ddf-dependencies-fn-raw))

(defn owner-resource-node-id
  ([node-id]
   (owner-resource-node-id (g/now) node-id))
  ([basis node-id]
   ;; The owner resource node is the first non-override ResourceNode we find by
   ;; traversing the explicit :cascade-delete connections between nodes. I.e, we
   ;; want to find the ResourceNode that will delete our node if the resource is
   ;; deleted from the project.
   (let [node (g/node-by-id basis node-id)]
     ;; Embedded resources will be represented by ResourceNodes, but we want the
     ;; ultimate owner of the embedded resource, so we keep looking if we
     ;; encounter an override node or a ResourceNode whose resource does not
     ;; have a valid proj-path.
     (if (and (nil? (gt/original node))
              (g/node-instance*? ResourceNode node)
              (some? (resource/proj-path (resource/node-resource basis node))))

       ;; We found our owner ResourceNode. Return its node-id.
       node-id

       ;; This is not our owner ResourceNode. Recursively follow the outgoing
       ;; connections that connect to a :cascade-delete input.
       (some->> (core/owner-node-id basis node-id)
                (owner-resource-node-id basis))))))

(defn owner-resource
  ([node-id]
   (owner-resource (g/now) node-id))
  ([basis node-id]
   (some->> (owner-resource-node-id basis node-id)
            (resource basis))))

(defn referenced-proj-paths [selected-classifications node-id resource evaluation-context]
  (let [evaluation-context (g/live-run-evaluation-context evaluation-context)

        dependency-classifications
        (resource-io/with-error-translation resource node-id :dependency-classifications
          (g/node-value node-id :dependency-classifications evaluation-context))]
    (when-not (g/error? dependency-classifications)
      (dependency-classifications/select dependency-classifications selected-classifications))))

(defn reduce-referencer-candidates
  "Reduces over potential referencers, including excluded resources.

  Calls rf with the result, node-id, resource and read-opts so migrations
  can check excluded files without materializing them."
  [referencer-exts-fn selected-classifications project resources evaluation-context init rf]
  (let [workspace (some-> resources first resource/workspace)

        ;; Filter at the type level before evaluating any shell outputs.
        referencer-exts
        (when (and workspace (coll/not-empty selected-classifications))
          (referencer-exts-fn
            (g/node-value workspace :potential-dependencies-by-ext evaluation-context)
            selected-classifications
            (coll/into-> resources #{} (map resource/type-ext))))]
    (if (coll/empty? referencer-exts)
      init
      (let [{:keys [proj-path->resource] :as read-opts}
            (workspace/evaluation-context-read-opts! workspace evaluation-context :tx-cache/reuse)

            proj-path->resource-node-id
            (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse)]
        (coll/reduce-kv-> proj-path->resource-node-id init
          (fn [result proj-path node-id]
            (let [resource (proj-path->resource proj-path)]
              (if (and resource (contains? referencer-exts (resource/type-ext resource)))
                (rf result node-id resource read-opts)
                result))))))))

(defn- reduce-referencers
  [referencer-exts-fn selected-classifications project resources evaluation-context init rf]
  (reduce-referencer-candidates
    referencer-exts-fn selected-classifications project resources evaluation-context init
    (fn [result node-id resource _read-opts]
      (if-not (resource/loaded? resource)
        result
        (rf result
            node-id
            (referenced-proj-paths selected-classifications node-id resource evaluation-context))))))

(defn materialize-resource-referencers!
  "Materializes direct referencers of the supplied resources.

  The selection matches references to the supplied resources only. Each
  referencer loads its own editor prerequisites recursively as usual."
  [selected-classifications project resources evaluation-context]
  {:pre [(dependency-classifications/classifications-set? selected-classifications)]}
  (let [evaluation-context (g/live-run-evaluation-context evaluation-context)
        target-proj-paths (coll/into-> resources #{} (map resource/proj-path))

        referencing-node-ids
        (reduce-referencers
          potential-dependencies/referencer-exts
          selected-classifications project resources evaluation-context
          []
          (fn [node-ids node-id referenced-proj-paths]
            (if (coll/any? target-proj-paths referenced-proj-paths)
              (conj node-ids node-id)
              node-ids)))]
    (coll/run!-> referencing-node-ids
      #(g/materialize-node! % evaluation-context))))

(defn materialize-transitive-resource-referencers!
  "Materializes direct and transitive referencers of the supplied resources.

  Follows references matching any of the selected classifications at each
  step. Pass dependency-classifications/all to follow every reference."
  [selected-classifications project resources {:keys [basis-ref] :as evaluation-context}]
  {:pre [(dependency-classifications/classifications-set? selected-classifications)]}
  (let [evaluation-context (g/live-run-evaluation-context evaluation-context)

        proj-path->referencing-node-ids
        (reduce-referencers
          potential-dependencies/transitive-referencer-exts
          selected-classifications project resources evaluation-context
          {}
          (fn [result node-id referenced-proj-paths]
            (coll/reduce-> referenced-proj-paths result
              (fn [result referenced-proj-path]
                (update result referenced-proj-path coll/conj-vector node-id)))))

        direct-referencing-node-ids
        (coll/into-> resources [] ; De-duplicated by g/pre-traverse below.
          (mapcat #(proj-path->referencing-node-ids (resource/proj-path %))))

        transitively-referencing-node-ids
        (g/pre-traverse @basis-ref direct-referencing-node-ids
          (fn [basis node-id]
            (let [proj-path (resource/proj-path (resource basis node-id))]
              (proj-path->referencing-node-ids proj-path))))]
    (coll/run!-> transitively-referencing-node-ids
      #(g/materialize-node! % evaluation-context))))

(defn materialize-owner-resource-referencers!
  "Applies materialize-resource-referencers! to the owner resource of node-id."
  [selected-classifications node-id evaluation-context]
  (let [basis @(:basis-ref evaluation-context)
        project (g/graph-value basis :project-id) ; Can't call project/get-project, since they depend on us.
        owner-resource (owner-resource basis node-id)]
    (when owner-resource
      (materialize-resource-referencers! selected-classifications project [owner-resource] evaluation-context))))

(defn sha256-or-throw
  ^String [resource-node-id evaluation-context]
  (let [sha256-or-error (g/node-value resource-node-id :sha256 evaluation-context)]
    (if-not (g/error? sha256-or-error)
      sha256-or-error
      (let [{:keys [basis-ref]} evaluation-context
            resource (resource @basis-ref resource-node-id)
            proj-path (resource/proj-path resource)]
        (throw (ex-info (str "Failed to calculate sha256 hash of resource: " proj-path)
                        {:proj-path proj-path
                         :error-value sha256-or-error}))))))

(defn default-ddf-resource-search-fn
  ([search-string]
   (protobuf/make-map-search-match-fn search-string))
  ([pb-map match-fn]
   (mapv (fn [[text-match path]]
           (assoc text-match
             :match-type :match-type-protobuf
             :path path))
         (coll/search-with-path pb-map [] match-fn))))

(defn make-ddf-resource-search-fn [init-path path-fn]
  (defn search-fn
    ([search-string]
     (protobuf/make-map-search-match-fn search-string))
    ([pb-map match-fn]
     (mapv (fn [[text-match path]]
             (assoc text-match
               :match-type :match-type-protobuf
               :path (path-fn pb-map path)))
           (coll/search-with-path pb-map init-path match-fn)))))

(defn register-ddf-resource-type
  "Registers a protobuf resource type.

  The optional :sanitize-fn receives [read-opts owner-resource source-value]
  and returns the sanitized source-value. The owner-resource is the containing
  resource, or nil for a template without an owner. The same read-opts map is
  passed to :read-fn and :sanitize-fn. See workspace/make-read-opts for details.

  The default scanner reports all resource fields as both :dependency and
  :editor-dependency and copies the potential game dependency extensions.
  To limit editor dependencies, supply :editor-resource-field-value-paths
  as a set of full paths from protobuf/resource-field-value-paths. Use :*
  for any list index or map key, e.g. #{[:material] [:textures :*]}.
  An empty set leaves all fields game-only. When selecting paths, declare
  the corresponding editor extensions in :potential-dependencies.
  A custom scanner can pass the same option to make-ddf-dependencies-fn."
  [workspace & {:keys [ddf-type read-defaults dependencies-fn editor-resource-field-value-paths
                       sanitize-fn search-fn pb-encode-fn built-pb-class]
                :as args}]
  {:pre [(protobuf/pb-class? ddf-type)
         (not (and dependencies-fn editor-resource-field-value-paths))
         (or (nil? built-pb-class) (protobuf/pb-class? built-pb-class))]}
  (let [read-defaults (boolean read-defaults)
        read-raw-fn (if read-defaults
                      (fn read-with-defaults [_read-opts _owner-resource readable]
                        (protobuf/read-map-with-defaults ddf-type readable))
                      (fn read-without-defaults [_read-opts _owner-resource readable]
                        (protobuf/read-map-without-defaults ddf-type readable)))
        read-fn (if-not sanitize-fn
                  read-raw-fn
                  (fn read-fn [read-opts owner-resource readable]
                    (let [source-value (read-raw-fn read-opts owner-resource readable)]
                      (sanitize-fn read-opts owner-resource source-value))))
        write-fn (cond-> (partial protobuf/map->str ddf-type)
                   (some? pb-encode-fn) (comp pb-encode-fn))
        search-fn (or search-fn default-ddf-resource-search-fn)

        default-editor-dependency-exts
        (when-not (or dependencies-fn editor-resource-field-value-paths)
          (get-in args [:potential-dependencies :dependency]))

        dependencies-fn
        (or dependencies-fn
            (make-ddf-dependencies-fn
              ddf-type :editor-resource-field-value-paths editor-resource-field-value-paths))

        built-pb-class (or built-pb-class ddf-type)
        args (-> args
                 (dissoc :editor-resource-field-value-paths
                         :pb-encode-fn
                         :read-defaults)
                 (cond-> default-editor-dependency-exts
                   (update-in [:potential-dependencies :editor-dependency]
                              coll/into-set
                              default-editor-dependency-exts))
                 (assoc :textual? true
                        :dependencies-fn dependencies-fn
                        :read-fn read-fn
                        :write-fn write-fn
                        :search-fn search-fn
                        :test-info {:type :ddf
                                    :ddf-type ddf-type
                                    :read-defaults read-defaults
                                    :built-pb-class built-pb-class}))]
    (apply workspace/register-resource-type workspace (mapcat identity args))))

(defn- read-settings [_read-opts _owner-resource readable]
  (with-open [setting-reader (io/reader readable)]
    (settings-core/parse-settings setting-reader)))

(defn register-settings-resource-type [workspace & {:keys [meta-settings dependencies-fn] :as args}]
  {:pre [(seqable? meta-settings)]}
  (let [resource-exts
        (coll/into-> meta-settings #{}
          (filter #(= :resource (:type %)))
          (keep :filter)
          (mapcat #(if (string? %) [%] %)))

        potential-dependencies
        (coll/merge-with into (:potential-dependencies args) {:dependency resource-exts})

        write-fn
        (comp #(settings-core/settings->str % meta-settings :multi-line-list)
              settings-core/settings-with-value)

        args
        (assoc args
          :textual? true
          :potential-dependencies potential-dependencies
          :read-fn read-settings
          :write-fn write-fn
          :dependencies-fn (or dependencies-fn (settings-core/make-settings-dependencies-fn meta-settings))
          :search-fn settings-core/raw-settings-search-fn
          :test-info {:type :settings
                      :meta-settings meta-settings})]
    (apply workspace/register-resource-type workspace (mapcat identity args))))
