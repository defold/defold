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

(ns editor.editor-extensions.graph
  "Code for interacting with graph from editor scripts, i.e. get/set values"
  (:require [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.attachment :as attachment]
            [editor.code.util :as code.util]
            [editor.defold-project :as project]
            [editor.editor-extensions.coerce :as coerce]
            [editor.editor-extensions.node-types :as node-types]
            [editor.editor-extensions.runtime :as rt]
            [editor.editor-extensions.tile-map :as tile-map]
            [editor.form :as form]
            [editor.game-project :as game-project]
            [editor.gui-attachment :as gui-attachment]
            [editor.id :as id]
            [editor.outline :as outline]
            [editor.properties :as properties]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.settings-core :as settings-core]
            [editor.types :as types]
            [editor.util :as util]
            [editor.workspace :as workspace]
            [internal.node :as in]
            [util.coll :as coll]
            [util.defonce :as defonce]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.id-vec :as iv]
            [util.text-util :as text-util])
  (:import [com.dynamo.particle.proto Particle$ModifierType]
           [editor.editor_extensions.tile_map Tiles]
           [editor.properties Curve CurveSpread]
           [java.io IOException]
           [java.net URI URISyntaxException]
           [java.util ArrayDeque HashSet]
           [javax.vecmath Vector3d]
           [org.apache.commons.io FilenameUtils]
           [org.luaj.vm2 LuaError]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Terminology:
;; - unresolved-editor-lookup: input value accepted from Lua, either a node id,
;;   NodeIdWithAncestors, or a resource path string. use to look up properties
;; - editor-lookup: resolved value used by property APIs, either a node id,
;;   NodeIdWithAncestors, or a folder resource (files get resolved to node ids)

;; ancestors is a non-empty vector of semantical node id ancestors, with the
;; nearest ancestor (parent) at the end
(defonce/type NodeIdWithAncestors [node-id ancestors])

(defn node-id-with-ancestors? [x]
  (instance? NodeIdWithAncestors x))

(defn node-id-with-ancestors [node-id ancestors]
  {:pre [(g/node-id? node-id) (vector? ancestors) (coll/every? g/node-id? ancestors)]}
  (if (coll/empty? ancestors)
    node-id
    (->NodeIdWithAncestors node-id ancestors)))

(defn editor-lookup->node-id
  "Extract node id from editor-lookup known to reference a node.

  Precondition: editor-lookup is not a resource."
  [editor-lookup]
  {:pre [(not (resource/resource? editor-lookup))]}
  (if (node-id-with-ancestors? editor-lookup)
    (.-node-id ^NodeIdWithAncestors editor-lookup)
    editor-lookup))

(defn editor-lookup->ancestors
  "Return ancestors from editor-lookup.

  Returns nil unless editor-lookup is NodeIdWithAncestors."
  [editor-lookup]
  (when (node-id-with-ancestors? editor-lookup)
    (.-ancestors ^NodeIdWithAncestors editor-lookup)))

(def resource-path-coercer
  (coerce/wrap-with-pred coerce/string resource/proj-path? "is not a resource path"))

(def unresolved-editor-lookup-coercer
  (coerce/one-of
    (coerce/wrap-with-pred coerce/userdata (some-fn g/node-id? node-id-with-ancestors?) "is not a node id")
    resource-path-coercer))

(defn resolve-unresolved-editor-lookup
  "Resolve unresolved-editor-lookup to editor-lookup.

  Resource paths are resolved in workspace. A file resource path resolves to
  node id, while a folder path resolves to folder resource."
  [unresolved-editor-lookup project evaluation-context]
  (if (string? unresolved-editor-lookup)
    (let [{:keys [basis-ref]} evaluation-context
          workspace (project/workspace project evaluation-context)
          resource (workspace/find-resource @basis-ref workspace unresolved-editor-lookup)]
      (when-not resource
        (throw (LuaError. (str unresolved-editor-lookup " not found"))))
      (or (project/get-resource-node project resource evaluation-context)
          resource))
    unresolved-editor-lookup))

(defn unresolved-editor-lookup->node-id
  "Resolve unresolved-editor-lookup and return existing node id.

  Folder resources are rejected with LuaError."
  [unresolved-editor-lookup project evaluation-context]
  (let [editor-lookup (resolve-unresolved-editor-lookup unresolved-editor-lookup project evaluation-context)]
    (when (resource/resource? editor-lookup)
      (throw (LuaError. (str (resource/proj-path editor-lookup) " is not a file resource"))))
    (editor-lookup->node-id editor-lookup)))

(defn- ensure-non-defective-node-id
  [unresolved-editor-lookup node-id evaluation-context]
  (let [basis @(:basis-ref evaluation-context)]
    (when (g/defective? basis node-id)
      (throw (LuaError. (if (string? unresolved-editor-lookup)
                          (str "Cannot edit defective resource: " unresolved-editor-lookup)
                          (str "Cannot edit defective node of type "
                               (name (g/node-type-kw basis node-id)))))))
    node-id))

(defn non-defective-unresolved-editor-lookup->node-id
  "Resolve a node id and reject known defects without materializing the node."
  [unresolved-editor-lookup project evaluation-context]
  (let [node-id (unresolved-editor-lookup->node-id unresolved-editor-lookup project evaluation-context)]
    (ensure-non-defective-node-id unresolved-editor-lookup node-id evaluation-context)))

(defn editable-unresolved-editor-lookup->node-id
  "Materialize unresolved-editor-lookup and return a non-defective node id.

  Folder resources and defective nodes are rejected with LuaError."
  [unresolved-editor-lookup project evaluation-context]
  (let [node-id (non-defective-unresolved-editor-lookup->node-id unresolved-editor-lookup project evaluation-context)]
    ;; Complete non-undoable loading before the script's undoable edits.
    (g/materialize-node! node-id evaluation-context)
    (ensure-non-defective-node-id unresolved-editor-lookup node-id evaluation-context)))

(defn node-id->type-keyword [node-id evaluation-context]
  (g/node-type-kw @(:basis-ref evaluation-context) node-id))

;; region get

(defn- coercing-converter [coercer]
  (fn [lua-value rt _edit-type _project _evaluation-context]
    (rt/->clj rt coercer lua-value)))

(def unresolved-editor-lookup-or-empty-string-coercer
  (coerce/one-of
    unresolved-editor-lookup-coercer
    (coerce/enum "")))

(defn- resource-converter [lua-value rt edit-type project evaluation-context]
  (let [unresolved-editor-lookup (rt/->clj rt unresolved-editor-lookup-or-empty-string-coercer lua-value)]
    (when-not (= unresolved-editor-lookup "")
      (let [resource (if (string? unresolved-editor-lookup)
                       (let [{:keys [basis-ref]} evaluation-context
                             workspace (project/workspace project evaluation-context)]
                         (workspace/resolve-workspace-resource @basis-ref workspace unresolved-editor-lookup))
                       (g/node-value (editor-lookup->node-id unresolved-editor-lookup) :resource evaluation-context))
            ext (:ext edit-type)
            ext (if (string? ext) [ext] ext)]
        (when (and (seq ext)
                   (not ((set ext) (resource/type-ext resource))))
          (throw (LuaError. (str "resource extension should be "
                                 (->> ext sort (util/join-words ", " " or "))))))
        resource))))

(defn- choicebox-converter [lua-value rt edit-type _project _evaluation-context]
  (let [opts (->> edit-type :options (mapv first))]
    (rt/->clj rt (apply coerce/enum opts) lua-value)))

(defn- slider-converter [lua-value rt edit-type _project _evaluation-context]
  (let [{:keys [min max] :or {min 0.0 max 1.0}} edit-type
        coercer (coerce/wrap-with-pred coerce/number #(<= min % max) (str "should be between " min " and " max))]
    (double (rt/->clj rt coercer lua-value))))

(defn- curve-points->lua [points]
  (->> points
       (iv/iv-vals)
       (sort-by #(% 0))
       (mapv #(array-map :x (% 0) :y (% 1) :tx (% 2) :ty (% 3)))))

(defn- Curve->lua [^Curve curve]
  {:points (curve-points->lua (.-points curve))})

(defn- CurveSpread->lua [^CurveSpread curve-spread]
  {:points (curve-points->lua (.-points curve-spread))
   :spread (.-spread curve-spread)})

(def ^:private curve-points-coercer
  (-> (coerce/hash-map
        :req {:x (-> coerce/number
                     (coerce/wrap-with-pred #(<= 0.0 (double %) 1.0) "is not between 0 and 1")
                     (coerce/wrap-transform float))
              :y (coerce/wrap-transform coerce/number float)
              :tx (-> coerce/number
                      (coerce/wrap-with-pred #(<= 0.0 (double %) 1.0) "is not between 0 and 1")
                      (coerce/wrap-transform #(Math/max (double 0.001) (double %))))
              :ty (-> coerce/number
                      (coerce/wrap-with-pred #(<= -1.0 (double %) 1.0) "is not between -1 and 1")
                      (coerce/wrap-transform double))}
        :extra-keys false)
      (coerce/vector-of :min-count 1)
      (coerce/wrap-with-pred
        (fn validate-curve-points [points]
          (and (zero? (double (:x (points 0))))
               (apply < (mapv :x points))
               (or (= 1 (count points))
                   (= 1.0 (:x (peek points))))))
        "does not increase xs monotonically from 0 to 1")
      (coerce/wrap-transform
        (fn transform-curve-points [points]
          (mapv
            (fn transform-point [{:keys [x y tx ty]}]
              (let [tangent (doto (Vector3d. tx ty 0) (.normalize))]
                [x y (float (.-x tangent)) (float (.-y tangent))]))
            points)))))

(def ^:private number-curve-coercer
  (coerce/wrap-transform
    coerce/number
    (fn transform-number->curve [n]
      {:points [[protobuf/float-zero (float n) protobuf/float-one protobuf/float-zero]]})))

(def ^:private Curve-coercer
  (coerce/wrap-transform
    (coerce/one-of
      number-curve-coercer
      (coerce/hash-map :opt {:points curve-points-coercer}
                       :extra-keys false))
    #(properties/->curve (:points %))))

(def ^:private CurveSpread-coercer
  (coerce/wrap-transform
    (coerce/one-of
      number-curve-coercer
      (coerce/hash-map :opt {:points curve-points-coercer
                             :spread (coerce/wrap-transform coerce/number float)}
                       :extra-keys false))
    #(properties/->curve-spread (:points %) (:spread %))))

(def edit-type-id->value-converter
  {g/Str {:to identity :from (coercing-converter coerce/string)}
   g/Bool {:to identity :from (coercing-converter coerce/boolean)}
   g/Num {:to identity :from (coercing-converter coerce/number)}
   g/Int {:to identity :from (coercing-converter coerce/integer)}
   [g/Int] {:to identity :from (coercing-converter (coerce/vector-of coerce/integer))}
   types/Vec2 {:to identity :from (coercing-converter (coerce/tuple coerce/number coerce/number))}
   types/Vec3 {:to identity :from (coercing-converter (coerce/tuple coerce/number coerce/number coerce/number))}
   types/Vec4 {:to identity :from (coercing-converter (coerce/tuple coerce/number coerce/number coerce/number coerce/number))}
   'editor.resource.Resource {:to resource/proj-path :from resource-converter}
   types/Color {:to identity :from (coercing-converter (coerce/tuple coerce/number coerce/number coerce/number coerce/number))}
   :multi-line-text {:to identity :from (coercing-converter coerce/string)}
   :choicebox {:to identity :from choicebox-converter}
   :slider {:to identity :from slider-converter}
   Curve {:to Curve->lua :from (coercing-converter Curve-coercer)}
   CurveSpread {:to CurveSpread->lua :from (coercing-converter CurveSpread-coercer)}})

(defn- property->prop-kw [property]
  (if (string/starts-with? property "__")
    (keyword property)
    (keyword (string/replace property "_" "-"))))

(defn- prop-kw->property [prop-kw]
  (let [property (name prop-kw)]
    (if (string/starts-with? property "__")
      property
      (string/replace property "-" "_"))))

(defn- available-outline-property [prop-kw outline-property]
  (when (and outline-property
             (properties/visible? outline-property))
    (let [ext-edit-type (:ext-edit-type outline-property)
          outline-property (cond-> outline-property
                             ext-edit-type
                             (assoc :edit-type ext-edit-type)

                             (not (contains? outline-property :prop-kw))
                             (assoc :prop-kw prop-kw))]
      (when (edit-type-id->value-converter (properties/property-edit-type-id outline-property))
        outline-property))))

(defn- uses-default-properties-output? [node-type]
  ;; Custom _properties outputs can introduce properties and resettable values
  ;; that are absent from the node type's declarations.
  (= (get-in (g/declared-outputs resource-node/ResourceNode) [:_properties :fn])
     (get-in (g/declared-outputs node-type) [:_properties :fn])))

(defn- outline-property
  [node-id property {:keys [basis-ref] :as evaluation-context}]
  (let [prop-kw (property->prop-kw property)
        node (g/node-by-id @basis-ref node-id)
        node-type (g/node-type node)]
    (when-not (and (in/shell-node? node)
                   (or (= :source-value+disk-sha256 prop-kw)
                       (and (or (= :type prop-kw)
                                (uses-default-properties-output? node-type))
                            (not (g/has-property? node-type prop-kw)))))
      (let [outline-property
            (-> node-id
                (g/node-value :_properties evaluation-context)
                (get-in [:properties prop-kw]))]
        (available-outline-property prop-kw outline-property)))))

(defn- make-property-fn-builder [{:keys [parents]} node-type-kw->f result-fn]
  (fn/memoize
    (fn build-property-fn [node-type-kw]
      (let [seen (HashSet.)
            queue (doto (ArrayDeque.) (.add node-type-kw))
            fs (loop [fs (transient [])]
                 (if-let [node-type-kw (.pollFirst queue)]
                   (if (.contains seen node-type-kw)
                     (recur fs)
                     (do
                       (.add seen node-type-kw)
                       (some->> (parents node-type-kw) (run! #(.add queue %)))
                       (recur (if-let [f (node-type-kw->f node-type-kw)]
                                (conj! fs f)
                                fs))))
                   (persistent! fs)))]
        (result-fn fs)))))

(defn first-non-nil-result-fn [fs]
  (case (count fs)
    0 fn/constantly-nil
    1 (fs 0)
    (fn
      ([] (coll/some #(%) fs))
      ([a] (coll/some #(% a) fs))
      ([a b] (coll/some #(% a b) fs))
      ([a b c] (coll/some #(% a b c) fs))
      ([a b c d] (coll/some #(% a b c d) fs))
      ([a b c d e] (coll/some #(% a b c d e) fs)))))

(defn all-results-fn [fs]
  (case (count fs)
    0 (constantly [])
    (fn
      ([] (mapv #(%) fs))
      ([a] (mapv #(% a) fs))
      ([a b] (mapv #(% a b) fs))
      ([a b c] (mapv #(% a b c) fs))
      ([a b c d] (mapv #(% a b c d) fs))
      ([a b c d e] (mapv #(% a b c d e) fs)))))

(defn make-inheritance-chain
  "Create an inheritance chain

  The inheritance chain is somewhat similar to multimethods. It uses hierarchy,
  though it dispatches only on a single value. Register methods by calling the
  inheritance chain instance with 2 args: dispatch value and a function.
  Get a method chain by calling the inheritance chain instance with a dispatch
  value. The result value depends on the result-fn, which gets an ordered list
  of functions and invokes them as it wishes. By default, if there are multiple
  methods that satisfy the dispatch value, they will be tried in order, from
  most specific to least specific, until a method returns a non-nil value.

  Kv-args:
    :hierarchy-ref    a reference to a Clojure hierarchy object
    :result-fn        a function that controls the production of the final
                      result from a list of sorted candidate fns, see, e.g.,
                      [[first-non-nil-result-fn]] or [[all-results-fn]]"
  [& {:keys [hierarchy-ref result-fn]
      :or {hierarchy-ref #'clojure.core/global-hierarchy
           result-fn first-non-nil-result-fn}}]
  (let [state-atom (atom {::builder nil
                          ::hierarchy @hierarchy-ref
                          ::node-type-kw->f {}})]
    (fn inheritance-chain
      ([node-type-kw]
       (let [h @hierarchy-ref
             {::keys [builder hierarchy] :as current-state} @state-atom
             builder (if (and builder (identical? hierarchy h))
                       builder
                       (let [builder (make-property-fn-builder h (::node-type-kw->f current-state) result-fn)]
                         (swap! state-atom assoc ::hierarchy h ::builder builder)
                         builder))]
         (builder node-type-kw)))
      ([node-type-kw f]
       (swap! state-atom #(-> % (update ::node-type-kw->f assoc node-type-kw f) (assoc ::builder nil)))
       nil))))

(defonce ^:private ext-property-getter
  (make-inheritance-chain))

(defonce ^:private ext-property-lister
  (make-inheritance-chain :result-fn all-results-fn))

;; Metadata lookup must defer to handlers registered outside the standard
;; outline and resource accessors, which can expose additional properties.
(defonce ^:private property-resolver-types (atom {}))

(defn- custom-property-resolver? [operation node-type]
  (let [standard-types
        (case operation
          :get #{::outline/OutlineNode :editor.resource/ResourceNode}
          :set #{::outline/OutlineNode :editor.code.resource/CodeEditorResourceNode}
          :reset #{::outline/OutlineNode})]
    (coll/any? #(and (not (standard-types %)) (isa? (:k node-type) %))
               (get @property-resolver-types operation))))

(defn register-property-getter!
  "Register a getter associated with a node type

  Args:
    node-type-kw    keyword of a graph node type
    getter-fn       a function of 3 args:
                      node-id               the node id to resolve the value
                      property              string property name
                      evaluation-context    the evaluation context
    lister-fn       optional, a function of 2 args:
                      node-id               the node id to resolve the list of
                                            available property names
                      evaluation-context    the evaluation context"
  ([node-type-kw getter-fn]
   (register-property-getter! node-type-kw getter-fn nil))
  ([node-type-kw getter-fn lister-fn]
   {:pre [(qualified-keyword? node-type-kw) (ifn? getter-fn) (or (nil? lister-fn) (ifn? lister-fn))]}
   (ext-property-getter node-type-kw getter-fn)
   (swap! property-resolver-types update :get coll/conj-set node-type-kw)
   (when lister-fn (ext-property-lister node-type-kw lister-fn))))

(defn- textual-resource-node? [node-id {:keys [basis-ref] :as evaluation-context}]
  (let [basis @basis-ref
        node (g/node-by-id basis node-id)]
    (when-let [resource (resource/node-resource basis node)]
      (let [resource-type (resource/resource-type resource basis)]
        (cond
          (not (resource/placeholder-resource-type? resource-type))
          (:textual? resource-type)

          (not (g/shell-node? node))
          (vector? (g/node-value node-id :lines evaluation-context))

          :else
          (if-let [read-result (g/raw-property-value* basis node :source-value+disk-sha256)]
            (and (map-entry? read-result)
                 (some? (key read-result)))
            (try
              (not (text-util/binary? resource))
              (catch IOException _ false))))))))

(register-property-getter!
  :editor.resource/ResourceNode
  (fn ResourceNode-getter [node-id property evaluation-context]
    (case property
      "text" (when (textual-resource-node? node-id evaluation-context)
               #(coll/join-to-string \newline (g/node-value node-id :lines evaluation-context)))
      "path" #(resource/resource->proj-path (g/node-value node-id :resource evaluation-context))
      nil))
  (fn ResourceNode-lister [node-id evaluation-context]
    (cond-> ["path"] (textual-resource-node? node-id evaluation-context) (conj "text"))))

(register-property-getter!
  :editor.view/WorkbenchView
  (fn WorkbenchView-getter [node-id property evaluation-context]
    (case property
      "resource" #(rt/wrap-userdata (g/node-value node-id :resource-node evaluation-context))
      "dirty" #(g/node-value node-id :dirty evaluation-context)
      nil))
  (fn WorkbenchView-lister [_node-id _evaluation-context]
    ["dirty" "resource"]))

(register-property-getter!
  :editor.tile-source/TileSourceNode
  (fn TileSourceNode-getter [node-id property evaluation-context]
    (case property
      "tile_collision_groups"
      (fn get-tile-collision-groups []
        (coll/pair-map-by
          (comp inc key) ;; 0-indexed to 1-indexed
          #(g/node-value (val %) :id evaluation-context)
          (g/node-value node-id :tile->collision-group-node evaluation-context)))
      nil))
  (fn TileSourceNode-lister [_ _]
    ["tile_collision_groups"]))

(register-property-getter!
  :editor.tile-map/LayerNode
  (fn LayerNode-getter [node-id property evaluation-context]
    (case property
      "tiles" #(tile-map/make (g/node-value node-id :cell-map evaluation-context))
      nil))
  (fn LayerNode-lister [_ _]
    ["tiles"]))

(register-property-getter!
  :editor.particlefx/ModifierNode
  (fn ModifierNode-getter [node-id property evaluation-context]
    (case property
      "type" #(g/node-value node-id :type evaluation-context)
      nil))
  (fn ModifierNode-lister [_ _]
    ["type"]))

(def ^:private game-project-setting-path-regex #"^[a-zA-Z_][a-zA-Z0-9_]*\.[a-zA-Z_][a-zA-Z0-9_]*$")

(register-property-getter!
  :editor.game-project/GameProjectNode
  (fn GameProjectNode-getter [node-id property evaluation-context]
    (when (re-matches game-project-setting-path-regex property)
      (let [path (string/split property #"\." 2)]
        #(game-project/get-setting node-id path evaluation-context))))
  (fn GameProjectNode-lister [node-id evaluation-context]
    (coll/into-> (:meta-settings (g/node-value node-id :form-data evaluation-context)) []
      (map :path)
      (map #(coll/join-to-string "." %))
      (filter #(re-matches game-project-setting-path-regex %)))))

(register-property-getter!
  ::outline/OutlineNode
  (fn OutlineNode-getter [node-id property evaluation-context]
    (when-let [outline-property (outline-property node-id property evaluation-context)]
      (when-let [to (-> outline-property properties/property-edit-type-id edit-type-id->value-converter :to)]
        #(some-> (properties/value outline-property) to))))
  (fn OutlineNode-lister [node-id evaluation-context]
    (coll/into-> (:properties (g/node-value node-id :_properties evaluation-context)) []
      (keep (fn [[prop-kw outline-property]]
              (when (available-outline-property prop-kw outline-property)
                (prop-kw->property prop-kw)))))))

(defn- shell-property-dynamic
  [node prop-kw dynamic-label default-value evaluation-context]
  (let [dynamic (get-in (in/all-properties (g/node-type node)) [prop-kw :dynamics dynamic-label])]
    ;; Disk state is deliberately excluded even after a partial shell read.
    (if (coll/every? #{:_node-id :_output-jammers :_this :resource :loaded :node-id+resource}
                     (:arguments dynamic))
      (g/node-property-dynamic node prop-kw dynamic-label default-value evaluation-context)
      ::unresolved)))

(defn- resolve-declared-property
  [node prop-kw operation evaluation-context]
  (let [node-type (g/node-type node)]
    ;; Shells cannot be override nodes. Default outline properties have nothing
    ;; to reset, regardless of visibility or edit type.
    (when (and (not= :reset operation) (g/has-property? node-type prop-kw))
      (let [visible (shell-property-dynamic node prop-kw :visible true evaluation-context)

            read-only
            (when (= :set operation)
              (shell-property-dynamic node prop-kw :read-only? false evaluation-context))]
        (cond
          (or (not visible) (and (not= ::unresolved read-only) read-only)) nil

          (coll/any? #{::unresolved} [visible read-only]) ::unresolved

          :else
          (let [edit-type
                (or (shell-property-dynamic node prop-kw :ext-edit-type nil evaluation-context)
                    (shell-property-dynamic node prop-kw :edit-type nil evaluation-context))]
            (if (= ::unresolved edit-type)
              ::unresolved
              (let [outline-property
                    (available-outline-property
                      prop-kw
                      (cond-> {:node-id (g/node-id node)
                               :type (get-in (in/all-properties node-type) [prop-kw :value-type])}
                        edit-type (assoc :edit-type edit-type)))]
                (when outline-property
                  {:kind :outline :property outline-property})))))))))

(defn- resolve-property
  "Resolve access from metadata: a descriptor, nil, or ::unresolved.

  Unresolved access uses the existing handlers, including dynamic properties."
  [editor-lookup property operation project {:keys [basis-ref] :as evaluation-context}]
  (let [node-id (editor-lookup->node-id editor-lookup)
        node (g/node-by-id @basis-ref node-id)
        node-type (g/node-type node)
        shell (in/shell-node? node)
        prop-kw (property->prop-kw property)
        ancestors (editor-lookup->ancestors editor-lookup)]
    (cond
      (and (= "parent" property) (or shell ancestors))
      (when (and (= :get operation) ancestors)
        {:kind :parent :ancestors ancestors})

      (and (= "type" property) (node-types/->name node-type))
      (when (= :get operation)
        {:kind :type :value (node-types/->name node-type)})

      (and (= "path" property) (g/node-instance*? resource/ResourceNode node))
      (when (= :get operation) {:kind :path})

      (and (= "text" property) (g/node-instance*? resource/ResourceNode node))
      (case operation
        :get (when (textual-resource-node? node-id evaluation-context) {:kind :text})
        :set (when (and (isa? (:k node-type) :editor.code.resource/CodeEditorResourceNode)
                        (textual-resource-node? node-id evaluation-context))
               {:kind :text})
        :reset nil)

      (not shell)
      ::unresolved

      ;; A partial disk read still leaves a shell. Expose disk state only after
      ;; full materialization, even if its property definition is visible.
      (= :source-value+disk-sha256 prop-kw)
      nil

      (and (= :type prop-kw)
           (not (g/has-property? node-type prop-kw)))
      nil

      (or (custom-property-resolver? operation node-type)
          (not (uses-default-properties-output? node-type)))
      ::unresolved

      :else
      (or (resolve-declared-property node prop-kw operation evaluation-context)
          ;; Reset only considers the queried node; get and set also inspect
          ;; alternatives. Property handlers take precedence over list access.
          (when (not= :reset operation)
            (let [workspace (project/workspace project evaluation-context)
                  node-types (attachment/node-type-chain workspace node-type @basis-ref)]
              (if (or (nil? node-types)
                      (coll/any? #(or (custom-property-resolver? operation %)
                                      (not (uses-default-properties-output? %))
                                      (g/has-property? % prop-kw))
                                 (subvec node-types 1)))
                ::unresolved
                (when (and (= :get operation)
                           (attachment/list-info workspace node-id prop-kw evaluation-context))
                  {:kind :attachment :list-kw prop-kw}))))))))

(defn- unresolved-value-getter
  "Create 0-arg fn that produces property value for editor-lookup.

  Returns nil if there is no getter for editor-lookup+property

  Args:
    editor-lookup          editor lookup
    property               string property name
    project                the project node id
    evaluation-context     used evaluation context"
  [editor-lookup property project evaluation-context]
  (if (resource/resource? editor-lookup)
    (case property
      "path" #(resource/proj-path editor-lookup)
      "children" #(mapv resource/proj-path (resource/children editor-lookup))
      nil)
    (let [node-id (editor-lookup->node-id editor-lookup)
          {:keys [basis-ref]} evaluation-context
          workspace (project/workspace project evaluation-context)]
      (or (coll/some #((ext-property-getter (:k (g/node-type* @basis-ref %))) % property evaluation-context)
                     ;; Type describes the queried node itself.
                     (if (= "type" property)
                       [node-id]
                       (attachment/alternatives workspace node-id evaluation-context)))
          (case property
            "parent" (when-let [ancestors (editor-lookup->ancestors editor-lookup)]
                       (fn get-parent []
                         (let [parent-node-id (peek ancestors)
                               parent-ancestors (pop ancestors)]
                           (rt/wrap-userdata
                             (node-id-with-ancestors parent-node-id parent-ancestors)))))
            "type" nil
            (let [list-kw (property->prop-kw property)]
              (when (attachment/defined? workspace node-id list-kw evaluation-context)
                #(mapv rt/wrap-userdata (attachment/get workspace node-id list-kw evaluation-context)))))))))

(defn ext-value-getter
  "Returns a value getter, or nil when the property is unavailable."
  [editor-lookup property project evaluation-context]
  (if (resource/resource? editor-lookup)
    (unresolved-value-getter editor-lookup property project evaluation-context)
    (let [resolution (resolve-property editor-lookup property :get project evaluation-context)
          node-id (editor-lookup->node-id editor-lookup)]
      (if (= ::unresolved resolution)
        (unresolved-value-getter editor-lookup property project evaluation-context)
        (case (:kind resolution)
          :path #(resource/resource->proj-path (g/node-value node-id :resource evaluation-context))
          :text #(coll/join-to-string \newline (g/node-value node-id :lines evaluation-context))
          :type (constantly (:value resolution))
          :parent (fn get-parent []
                    (let [ancestors (:ancestors resolution)]
                      (rt/wrap-userdata (node-id-with-ancestors (peek ancestors) (pop ancestors)))))
          :attachment (fn get-attachments []
                        (mapv rt/wrap-userdata
                              (attachment/get (project/workspace project evaluation-context)
                                              node-id (:list-kw resolution) evaluation-context)))
          :outline
          (let [outline-property (:property resolution)

                to
                (-> outline-property properties/property-edit-type-id edit-type-id->value-converter :to)]
            (fn get-outline-value []
              (let [value (g/node-value node-id (:prop-kw outline-property) evaluation-context)]
                (some-> (assoc outline-property :value value)
                        properties/value
                        to))))
          nil)))))

;; endregion

;; region properties list

(defn- unresolved-readable-properties
  "Return sorted unique readable property names for editor-lookup."
  [editor-lookup project evaluation-context]
  (if (resource/resource? editor-lookup)
    ["children" "path"]
    (let [node-id (editor-lookup->node-id editor-lookup)
          ancestors (editor-lookup->ancestors editor-lookup)
          workspace (project/workspace project evaluation-context)
          explicit-type-name (node-types/->name (g/node-type* @(:basis-ref evaluation-context) node-id))]
      (-> (e/distinct
            (e/concat
              (when ancestors ["parent"])
              (->> (attachment/alternatives workspace node-id evaluation-context)
                   (e/mapcat #(e/cat ((ext-property-lister (node-id->type-keyword % evaluation-context)) % evaluation-context))))
              (e/map prop-kw->property (attachment/list-kws workspace node-id evaluation-context))
              (when explicit-type-name ["type"])))
          coll/sort
          vec))))

(defn ext-readable-properties
  "Returns all readable property names, loading dynamic definitions as needed."
  [editor-lookup project {:keys [basis-ref] :as evaluation-context}]
  (if (resource/resource? editor-lookup)
    ["children" "path"]
    (let [node-id (editor-lookup->node-id editor-lookup)
          node (g/node-by-id @basis-ref node-id)
          node-type (g/node-type node)
          workspace (project/workspace project evaluation-context)
          node-types (attachment/node-type-chain workspace node-type @basis-ref)]
      (if-not (and (in/shell-node? node)
                   node-types
                   (uses-default-properties-output? node-type)
                   (not (custom-property-resolver? :get node-type))
                   (coll/every? #(and (uses-default-properties-output? %)
                                      (coll/empty? (g/declared-property-labels %))
                                      (not (custom-property-resolver? :get %)))
                                (subvec node-types 1)))
        (unresolved-readable-properties editor-lookup project evaluation-context)
        (let [names
              (coll/into-> (into (g/declared-property-labels node-type)
                                 (attachment/list-kws workspace node-id evaluation-context))
                #{"path" "text" "type" "parent"}
                (map prop-kw->property))

              resolutions
              (coll/pair-map-by identity
                                #(resolve-property editor-lookup % :get project evaluation-context)
                                names)]
          (if (coll/any? #(= ::unresolved (val %)) resolutions)
            (unresolved-readable-properties editor-lookup project evaluation-context)
            (-> (coll/into-> resolutions []
                  (keep (fn [[property resolution]] (when resolution property))))
                coll/sort
                vec)))))))

;; endregion

;; region set

(defonce ^:private ext-property-setter
  (make-inheritance-chain))

(defn register-property-setter!
  "Register a setter associated with a node type

  Args:
    node-type-kw    keyword of a graph node type
    f               a function of 5 args:
                      node-id               the node id to resolve the value
                      property              string property name
                      rt                    editor script runtime
                      project               the project node id
                      evaluation-context    the evaluation context
                    the function should return either a 1-arg function from lua
                    value to transaction steps or nil"
  [node-type-kw f]
  {:pre [(qualified-keyword? node-type-kw) (ifn? f)]}
  (swap! property-resolver-types update :set coll/conj-set node-type-kw)
  (ext-property-setter node-type-kw f))

(register-property-setter!
  :editor.code.resource/CodeEditorResourceNode
  (fn CodeEditorResourceNode-setter [node-id property rt _ evaluation-context]
    (case property
      "text" (when (textual-resource-node? node-id evaluation-context)
               (fn set-text [lua-value]
                 [(g/set-property node-id :lines (code.util/split-lines (rt/->clj rt coerce/string lua-value)))
                  (g/update-property node-id :invalidated-rows conj 0)
                  (g/set-property node-id :cursor-ranges [#code/range[[0 0] [0 0]]])
                  (g/set-property node-id :regions [])]))
      nil)))

(def ^:private tile-collision-group-coercer
  (coerce/map-of coerce/integer coerce/string))

(register-property-setter!
  :editor.tile-source/TileSourceNode
  (fn TileSourceNode-setter [node-id property rt project _]
    (case property
      "tile_collision_groups"
      (fn set-tile-collision-groups [lua-value]
        (let [one-indexed-tile-index->collision-group-id (rt/->clj rt tile-collision-group-coercer lua-value)]
          (g/expand-ec
            (fn [evaluation-context]
              (let [workspace (project/workspace project evaluation-context)
                    collision-id->node-id
                    (coll/pair-map-by
                      #(g/node-value % :id evaluation-context)
                      identity
                      (attachment/get workspace node-id :collision-groups evaluation-context))
                    new-tile->collision-group-node
                    (coll/pair-map-by
                      (comp dec key) ;; 1-indexed to 0-indexed
                      (fn [e]
                        (let [id (val e)]
                          (or (collision-id->node-id id)
                              (throw (LuaError. (format "Collision group \"%s\" is not defined in the tilesource" id))))))
                      one-indexed-tile-index->collision-group-id)]
                (g/set-property node-id :tile->collision-group-node new-tile->collision-group-node))))))
      nil)))

(def ^:private tiles-coercer
  (coerce/wrap-with-pred coerce/userdata #(instance? Tiles %) "is not a tiles datatype"))

(register-property-setter!
  :editor.tile-map/LayerNode
  (fn LayerNode-setter [node-id property rt _ _]
    (case property
      "tiles" (fn set-tiles [lua-value]
                (g/set-property node-id :cell-map ((rt/->clj rt tiles-coercer lua-value))))
      nil)))

(register-property-setter!
  :editor.particlefx/EmitterNode
  (fn EmitterNode-setter [node-id property rt _ _]
    (case property
      "animation"
      ;; set property directly instead of going through outline so that there is no
      ;; order dependency between setting animation and material
      (fn set-emitter-animation [lua-value]
        (g/set-property node-id :animation (rt/->clj rt coerce/string lua-value)))

      nil)))

(def ^:private modifier-type-coercer
  (apply coerce/enum (mapv first (protobuf/enum-values Particle$ModifierType))))

(register-property-setter!
  :editor.particlefx/ModifierNode
  (fn ModifierNode-setter [node-id property rt _ _]
    (case property
      "type"
      ;; hidden in the outline, but we want to set it from editor scripts
      (fn set-modifier-type [lua-value]
        (g/set-property node-id :type (rt/->clj rt modifier-type-coercer lua-value)))

      nil)))

(defn- coercing-meta-setting-converter [coercer]
  (fn converter [lua-value rt _project _evaluation-context]
    (rt/->clj rt coercer lua-value)))

(defn meta-setting-converter [meta-setting]
  (if (not meta-setting)
    nil
    (if-let [options (:options meta-setting)]
      (coercing-meta-setting-converter (apply coerce/enum (mapv first options)))
      (case (:type meta-setting)
        :string
        (coercing-meta-setting-converter coerce/string)

        :number
        (coercing-meta-setting-converter (coerce/wrap-transform coerce/number double))

        :integer
        (coercing-meta-setting-converter coerce/integer)

        :boolean
        (coercing-meta-setting-converter coerce/boolean)

        :url
        (coercing-meta-setting-converter
          (-> coerce/string
              (coerce/wrap-transform #(try (URI. %) (catch URISyntaxException _)))
              (coerce/wrap-with-pred some? "is not a valid URL")))

        :resource
        (fn [lua-value rt project evaluation-context]
          (resource-converter lua-value rt {:ext (:filter meta-setting)} project evaluation-context))

        (:list :comma-separated-list)
        (when-let [element-converter (meta-setting-converter (:element meta-setting))]
          (fn list-converter [lua-value rt project evaluation-context]
            (rt/->clj
              rt
              (coerce/vector-of
                (-> coerce/untouched
                    (coerce/wrap-transform
                      (fn [lua-element]
                        (element-converter lua-element rt project evaluation-context)))))
              lua-value)))

        nil))))

(register-property-setter!
  :editor.game-project/GameProjectNode
  (fn GameProjectNode-setter [node-id property rt project evaluation-context]
    (when (re-matches game-project-setting-path-regex property)
      (when-let [path (string/split property #"\." 2)]
        (let [{:keys [meta-settings form-ops]} (g/node-value node-id :form-data evaluation-context)]
          (when-let [converter (meta-setting-converter (settings-core/get-meta-setting meta-settings path))]
            #(form/set-value form-ops path (converter % rt project evaluation-context))))))))

(register-property-setter!
  ::outline/OutlineNode
  (fn OutlineNode-setter [node-id property rt project evaluation-context]
    (when-let [outline-property (outline-property node-id property evaluation-context)]
      (when-not (properties/read-only? outline-property)
        (let [edit-type (properties/property-edit-type outline-property)]
          (when-let [from (-> edit-type
                              properties/edit-type-id
                              edit-type-id->value-converter
                              :from)]
            #(properties/set-value evaluation-context
                                   outline-property
                                   (from % rt edit-type project evaluation-context))))))))

(defn ext-lua-value-setter
  "Create 1-arg fn from new lua value to transaction steps setting the property

  Returns nil if there is no setter for the node-id+property pair"
  [node-id property rt project evaluation-context]
  (let [resolution (resolve-property node-id property :set project evaluation-context)]
    (cond
      (= ::unresolved resolution)
      (coll/some
        #((ext-property-setter (node-id->type-keyword % evaluation-context)) % property rt project evaluation-context)
        (if (= "type" property)
          [node-id]
          (attachment/alternatives (project/workspace project evaluation-context) node-id evaluation-context)))

      resolution
      (fn set-resolved-property [lua-value]
        (g/materialize-node! node-id evaluation-context)
        (let [setter ((ext-property-setter (node-id->type-keyword node-id evaluation-context))
                      node-id property rt project evaluation-context)]
          (setter lua-value))))))

;; endregion

;; region reset

(defonce ^:private ext-property-resetter
  (make-inheritance-chain))

(defn register-property-resetter!
  "Register a setter associated with a node type

  Args:
    node-type-kw    keyword of a graph node type
    f               a function of 3 args:
                      node-id               the node id to resolve the value
                      property              string property name
                      evaluation-context    the evaluation context
                    the function should return either a 0-arg function that
                    creates transaction steps or nil"
  [node-type-kw f]
  {:pre [(qualified-keyword? node-type-kw) (ifn? f)]}
  (swap! property-resolver-types update :reset coll/conj-set node-type-kw)
  (ext-property-resetter node-type-kw f))

(register-property-resetter!
  ::outline/OutlineNode
  (fn OutlineNode-resetter [node-id property evaluation-context]
    (when-let [property (outline-property node-id property evaluation-context)]
      (when (and (not (properties/read-only? property))
                 (properties/overridden-uncoalesced? property))
        #(properties/clear-override-uncoalesced property)))))

(def ^:private can-reset-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string))

(defn- ext-value-resetter [node-id property project evaluation-context]
  (when (= ::unresolved (resolve-property node-id property :reset project evaluation-context))
    ((ext-property-resetter (node-id->type-keyword node-id evaluation-context))
     node-id property evaluation-context)))

(defn make-ext-can-reset-fn [project]
  (rt/varargs-lua-fn ext-can-reset [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property]} (rt/->clj rt can-reset-args-coercer varargs)
          editor-lookup (resolve-unresolved-editor-lookup node project evaluation-context)]
      (and (not (resource/resource? editor-lookup))
           (let [node-id (editor-lookup->node-id editor-lookup)]
             (some? (ext-value-resetter node-id property project evaluation-context)))))))

(def ^:private reset-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string))

(defn make-ext-reset-fn [project]
  (rt/varargs-lua-fn ext-reset [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property]} (rt/->clj rt reset-args-coercer varargs)
          node-id (non-defective-unresolved-editor-lookup->node-id node project evaluation-context)
          resetter (ext-value-resetter node-id property project evaluation-context)]
      ;; Dynamic property resolution can discover a defective resource.
      (ensure-non-defective-node-id node node-id evaluation-context)
      (if resetter
        (do
          (editable-unresolved-editor-lookup->node-id node project evaluation-context)
          (-> (resetter)
              (with-meta {:type :transaction-step})
              (rt/wrap-userdata "editor.tx.reset(...)")))
        (throw (LuaError. (format "Can't reset property \"%s\" of %s"
                                  property
                                  (name (node-id->type-keyword node-id evaluation-context)))))))))

;; endregion

;; region attach

;; SDK api
(defn attachment->set-tx-steps [attachment child-node-id rt project evaluation-context]
  (coll/mapcat
    (fn [[property lua-value]]
      (if-let [setter (ext-lua-value-setter child-node-id property rt project evaluation-context)]
        (setter lua-value)
        (throw (LuaError. (format "Can't set property \"%s\" of %s"
                                  property
                                  (name (node-id->type-keyword child-node-id evaluation-context)))))))
    attachment))

;; SDK api
(defmulti init-attachment
  (fn init-attachment-dispatch-fn [_evaluation-context _rt _project _parent-node-id child-node-type _child-node-id _attachment]
    (:k child-node-type)))

(defmethod init-attachment :default [evaluation-context rt project _ _ child-node-id attachment]
  (attachment->set-tx-steps attachment child-node-id rt project evaluation-context))

(def ^:private default-new-animation-name-lua-value (rt/->lua "New Animation"))
(defmethod init-attachment :editor.atlas/AtlasAnimation [evaluation-context rt project _ _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "id" default-new-animation-name-lua-value)
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.tile-source/TileAnimationNode [evaluation-context rt project _ _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "id" default-new-animation-name-lua-value)
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.tile-source/CollisionGroupNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "id" (rt/->lua
               (id/gen "collision_group"
                       (g/node-value parent-node-id :collision-groups evaluation-context))))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.tile-map/LayerNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "id" (rt/->lua (id/gen "layer" (g/node-value parent-node-id :layer-ids evaluation-context))))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(def ^:private default-emitter-mode (rt/->lua :play-mode-loop))
(def ^:private default-emitter-space (rt/->lua :emission-space-world))
(def ^:private default-emitter-type (rt/->lua :emitter-type-2dcone))
(def ^:private default-emitter-max-particle-count (rt/->lua 128))
(def ^:private default-emitter-tile-source (rt/->lua "/builtins/graphics/particle_blob.tilesource"))
(def ^:private default-emitter-animation (rt/->lua "anim"))
(def ^:private default-emitter-material (rt/->lua "/builtins/materials/particlefx.material"))
(def ^:private default-emitter-curve-1 (rt/->lua {:points [{:x 0 :y 1 :tx 1 :ty 0}]}))
(def ^:private default-emitter-curve-10 (rt/->lua {:points [{:x 0 :y 10 :tx 1 :ty 0}]}))

(defmethod init-attachment :editor.particlefx/EmitterNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "id" (rt/->lua (id/gen "emitter" (g/node-value parent-node-id :ids evaluation-context)))
        "mode" default-emitter-mode
        "space" default-emitter-space
        "type" default-emitter-type
        "max_particle_count" default-emitter-max-particle-count
        "material" default-emitter-material
        "tile_source" default-emitter-tile-source
        "animation" default-emitter-animation

        "emitter_key_particle_red" default-emitter-curve-1
        "emitter_key_particle_green" default-emitter-curve-1
        "emitter_key_particle_blue" default-emitter-curve-1
        "emitter_key_particle_alpha" default-emitter-curve-1

        "emitter_key_particle_life_time" default-emitter-curve-1
        "emitter_key_particle_size" default-emitter-curve-1
        "emitter_key_particle_speed" default-emitter-curve-1
        "emitter_key_spawn_rate" default-emitter-curve-10

        "particle_key_red" default-emitter-curve-1
        "particle_key_green" default-emitter-curve-1
        "particle_key_blue" default-emitter-curve-1
        "particle_key_alpha" default-emitter-curve-1

        "particle_key_scale" default-emitter-curve-1)
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(def ^:private default-modifier-type (rt/->lua :modifier-type-acceleration))
(defmethod init-attachment :editor.particlefx/ModifierNode [evaluation-context rt project _ _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "type" default-modifier-type)
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(def ^:private default-sphere-diameter (rt/->lua 20.0))
(defmethod init-attachment :editor.collision-object/SphereShape [evaluation-context rt project _ _ child-node-id attachment]
  (concat
    (g/set-property child-node-id :shape-type :type-sphere)
    (-> attachment
        (util/provide-defaults
          "diameter" default-sphere-diameter)
        (attachment->set-tx-steps child-node-id rt project evaluation-context))))

(def ^:private default-box-dimensions (rt/->lua [20.0 20.0 20.0]))
(defmethod init-attachment :editor.collision-object/BoxShape [evaluation-context rt project _ _ child-node-id attachment]
  (concat
    (g/set-property child-node-id :shape-type :type-box)
    (-> attachment
        (util/provide-defaults
          "dimensions" default-box-dimensions)
        (attachment->set-tx-steps child-node-id rt project evaluation-context))))

(def ^:private default-capsule-diameter (rt/->lua 20.0))
(def ^:private default-capsule-height (rt/->lua 40.0))
(defmethod init-attachment :editor.collision-object/CapsuleShape [evaluation-context rt project _ _ child-node-id attachment]
  (concat
    (g/set-property child-node-id :shape-type :type-capsule)
    (-> attachment
        (util/provide-defaults
          "diameter" default-capsule-diameter
          "height" default-capsule-height)
        (attachment->set-tx-steps child-node-id rt project evaluation-context))))

(defmethod init-attachment :editor.gui/LayerNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (let [{:keys [basis-ref]} evaluation-context
        layers-node (gui-attachment/scene-node->layers-node @basis-ref parent-node-id)]
    (concat
      (g/set-property child-node-id :child-index (gui-attachment/next-child-index layers-node evaluation-context))
      (-> attachment
          (util/provide-defaults
            "name" (rt/->lua (id/gen "layer" (g/node-value layers-node :name-counts evaluation-context))))
          (attachment->set-tx-steps child-node-id rt project evaluation-context)))))

;; SDK api
(defn gen-gui-component-name [attachment resource-key container-node-fn rt parent-node-id evaluation-context]
  (rt/->lua
    (id/gen
      (if-let [lua-material-str (get attachment resource-key)]
        (FilenameUtils/getBaseName (rt/->clj rt coerce/string lua-material-str))
        resource-key)
      (-> evaluation-context
          :basis-ref
          deref
          (container-node-fn parent-node-id)
          (g/node-value :name-counts evaluation-context)))))

(defmethod init-attachment :editor.gui/MaterialNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "name" (gen-gui-component-name attachment "material" gui-attachment/scene-node->materials-node rt parent-node-id evaluation-context))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.gui/ParticleFXResource [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "name" (gen-gui-component-name attachment "particlefx" gui-attachment/scene-node->particlefx-resources-node rt parent-node-id evaluation-context))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.gui/TextureNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "name" (gen-gui-component-name attachment "texture" gui-attachment/scene-node->textures-node rt parent-node-id evaluation-context))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(defmethod init-attachment :editor.gui/LayoutNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (if-let [lua-name (get attachment "name")]
    (concat
      (g/set-property child-node-id :name (rt/->clj rt (apply coerce/enum (g/node-value parent-node-id :unused-display-profiles evaluation-context)) lua-name))
      (-> attachment
          (dissoc "name")
          (attachment->set-tx-steps child-node-id rt project evaluation-context)))
    (throw (LuaError. "layout name is required"))))

(defmethod init-attachment :editor.gui/FontNode [evaluation-context rt project parent-node-id _ child-node-id attachment]
  (-> attachment
      (util/provide-defaults
        "name" (gen-gui-component-name attachment "font" gui-attachment/scene-node->fonts-node rt parent-node-id evaluation-context))
      (attachment->set-tx-steps child-node-id rt project evaluation-context)))

(def ^:private attachment-coercer (coerce/map-of coerce/string coerce/untouched))
(def ^:private attachments-coercer (coerce/vector-of attachment-coercer))

;; Attachment -> node tree creation order:
;; 1. extract-node-type — figure out the node type of node to create
;; 2. create-extra-nodes — create extra nodes that should be a part of the node
;;    tree and influence node initialization. For example, if a node type is
;;    configured to define an alternative (attachment/define-alternative), this
;;    is the place to create the alternative node, since its existence defines
;;    the existence of list properties
;; 3. init-attachment — strip the attachment of list properties, and apply
;;    the remaining entries as property setters
;; 4. add-child-attachments — take all list properties from the attachment, and
;;    recursively attach the list item attachments to the created node.

(defmulti extract-node-type
  "Given an attachment, return a tuple of attachment+node-type

  The returned attachment might be modified, typically stripped of the type key"
  (fn extract-node-type-dispatch-fn [_rt _attachment workspace node-id list-kw evaluation-context]
    (let [{:keys [basis-ref]} evaluation-context
          node-id (attachment/list-node-id workspace node-id list-kw evaluation-context)]
      [(g/node-type-kw @basis-ref node-id) list-kw])))

(defmethod extract-node-type :default [rt attachment workspace node-id list-kw evaluation-context]
  (let [possible-node-types (attachment/child-node-types workspace node-id list-kw evaluation-context)
        n (count possible-node-types)]
    (assert (pos? n) "Check for attachment/editable? before extracting node type")
    (if (= 1 n)
      (coll/pair attachment (reduce-kv (fn [_ k _] (reduced k)) nil possible-node-types))
      (if-let [lua-type (attachment "type")]
        (let [node-type-name (rt/->clj rt coerce/string lua-type)
              node-type (node-types/->type node-type-name)]
          (if (and node-type (contains? possible-node-types node-type))
            (coll/pair (dissoc attachment "type") node-type)
            (throw (LuaError. (str node-type-name " is not " (->> possible-node-types keys (keep node-types/->name) sort (util/join-words ", " " or ")))))))
        (throw (LuaError. "type is required"))))))

(defn- init-attachment-without-list-properties [evaluation-context rt project workspace attachment parent-node-id child-node-id]
  (init-attachment
    evaluation-context
    rt
    project
    parent-node-id
    (g/node-type* @(:basis-ref evaluation-context) child-node-id)
    child-node-id
    (reduce-kv
      (fn [acc property _]
        (let [list-kw (property->prop-kw property)]
          (if (attachment/defined? workspace child-node-id list-kw evaluation-context)
            (dissoc acc property)
            acc)))
      attachment
      attachment)))

(defmulti create-extra-nodes
  (fn create-extra-nodes-dispatch-fn [evaluation-context _rt _project _workspace _attachment _parent-node-id node-id]
    (g/node-type-kw @(:basis-ref evaluation-context) node-id)))

(defmethod create-extra-nodes :default [_evaluation-context _rt _project _workspace _attachment _parent-node-id _node-id])

(defn- construct-and-init-attachment [rt project workspace attachment parent-node-id child-node-id]
  (concat
    (g/expand-ec create-extra-nodes rt project workspace attachment parent-node-id child-node-id)
    (g/expand-ec init-attachment-without-list-properties rt project workspace attachment parent-node-id child-node-id)))

(defn- add-child-attachments [evaluation-context rt project workspace attachment node-id]
  (persistent!
    (reduce-kv
      (fn [acc property lua-value]
        (let [list-kw (property->prop-kw property)]
          (if (attachment/defined? workspace node-id list-kw evaluation-context)
            (if (attachment/editable? workspace node-id list-kw evaluation-context)
              (reduce
                (fn [acc attachment]
                  (let [[attachment node-type] (extract-node-type rt attachment workspace node-id list-kw evaluation-context)]
                    (conj! acc (attachment/add
                                 workspace node-id list-kw node-type
                                 (partial construct-and-init-attachment rt project workspace attachment)
                                 (partial g/expand-ec add-child-attachments rt project workspace attachment)))))
                acc
                (rt/->clj rt attachments-coercer lua-value))
              (throw (LuaError. (format "\"%s\" is read-only" property))))
            acc)))
      (transient [])
      attachment)))

(def ^:private add-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer
                :property coerce/string
                :attachment attachment-coercer))

(defn make-ext-add-fn [project]
  (rt/varargs-lua-fn ext-add [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property attachment]} (rt/->clj rt add-args-coercer varargs)
          workspace (project/workspace project evaluation-context)
          node-id (non-defective-unresolved-editor-lookup->node-id node project evaluation-context)
          list-kw (property->prop-kw property)]
      (when-not (attachment/defined? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is undefined" property))))
      (when-not (attachment/editable? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is read-only" property))))
      (editable-unresolved-editor-lookup->node-id node project evaluation-context)
      (let [[attachment node-type] (extract-node-type rt attachment workspace node-id list-kw evaluation-context)]
        (-> (attachment/add
              workspace node-id list-kw node-type
              (partial construct-and-init-attachment rt project workspace attachment)
              (partial g/expand-ec add-child-attachments rt project workspace attachment))
            (with-meta {:type :transaction-step})
            (rt/wrap-userdata "editor.tx.add(...)"))))))

(def ^:private can-add-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string))

(defn make-ext-can-add-fn [project]
  (rt/varargs-lua-fn ext-can-add [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property]} (rt/->clj rt can-add-args-coercer varargs)
          editor-lookup (resolve-unresolved-editor-lookup node project evaluation-context)
          list-kw (property->prop-kw property)
          workspace (project/workspace project evaluation-context)]
      (and (not (resource/resource? editor-lookup))
           (let [node-id (editor-lookup->node-id editor-lookup)]
             (and (attachment/defined? workspace node-id list-kw evaluation-context)
                  (attachment/editable? workspace node-id list-kw evaluation-context)))))))

(def ^:private clear-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string))

(defn make-ext-clear-fn [project]
  (rt/varargs-lua-fn ext-clear [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property]} (rt/->clj rt clear-args-coercer varargs)
          workspace (project/workspace project evaluation-context)
          node-id (non-defective-unresolved-editor-lookup->node-id node project evaluation-context)
          list-kw (property->prop-kw property)]
      (when-not (attachment/defined? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is undefined" property))))
      (when-not (attachment/editable? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is read-only" property))))
      (editable-unresolved-editor-lookup->node-id node project evaluation-context)
      (-> (attachment/clear workspace node-id list-kw)
          (with-meta {:type :transaction-step})
          (rt/wrap-userdata "editor.tx.clear(...)")))))

(def ^:private remove-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string :child unresolved-editor-lookup-coercer))

(defn make-ext-remove-fn [project]
  (rt/varargs-lua-fn ext-remove [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property child]} (rt/->clj rt remove-args-coercer varargs)
          workspace (project/workspace project evaluation-context)
          node-id (non-defective-unresolved-editor-lookup->node-id node project evaluation-context)
          child-node-id (unresolved-editor-lookup->node-id child project evaluation-context)
          list-kw (property->prop-kw property)]
      (when-not (attachment/defined? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is undefined" property))))
      (when-not (attachment/editable? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is read-only" property))))
      (editable-unresolved-editor-lookup->node-id node project evaluation-context)
      (when-not (some #(= child-node-id %) (attachment/get workspace node-id list-kw evaluation-context))
        (throw (LuaError. (format "%s is not in the \"%s\" list of %s" child property node))))
      (-> (attachment/remove workspace node-id list-kw child-node-id)
          (with-meta {:type :transaction-step})
          (rt/wrap-userdata "editor.tx.remove(...)")))))

(def ^:private can-reorder-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer :property coerce/string))

(defn make-ext-can-reorder-fn [project]
  (rt/varargs-lua-fn ext-can-reorder [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property]} (rt/->clj rt can-reorder-args-coercer varargs)
          editor-lookup (resolve-unresolved-editor-lookup node project evaluation-context)
          workspace (project/workspace project evaluation-context)
          list-kw (property->prop-kw property)]
      (and (not (resource/resource? editor-lookup))
           (let [node-id (editor-lookup->node-id editor-lookup)]
             (and (attachment/defined? workspace node-id list-kw evaluation-context)
                  (attachment/reorderable? workspace node-id list-kw evaluation-context)
                  (attachment/editable? workspace node-id list-kw evaluation-context)))))))

(def ^:private reorder-args-coercer
  (coerce/regex :node unresolved-editor-lookup-coercer
                :property coerce/string
                :children (coerce/vector-of unresolved-editor-lookup-coercer)))

(defn make-ext-reorder-fn [project]
  (rt/varargs-lua-fn ext-reorder [{:keys [rt evaluation-context]} varargs]
    (let [{:keys [node property children]} (rt/->clj rt reorder-args-coercer varargs)
          workspace (project/workspace project evaluation-context)
          node-id (non-defective-unresolved-editor-lookup->node-id node project evaluation-context)
          list-kw (property->prop-kw property)
          reordered-child-node-ids (mapv #(unresolved-editor-lookup->node-id % project evaluation-context) children)]
      (when-not (attachment/defined? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is undefined" property))))
      (when-not (attachment/editable? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is read-only" property))))
      (when-not (attachment/reorderable? workspace node-id list-kw evaluation-context)
        (throw (LuaError. (format "\"%s\" is not reorderable" property))))
      (editable-unresolved-editor-lookup->node-id node project evaluation-context)
      (let [current-child-node-set (set (attachment/get workspace node-id list-kw evaluation-context))]
        (when (or (not (every? current-child-node-set reordered-child-node-ids))
                  (not (= (count current-child-node-set) (count reordered-child-node-ids))))
          (throw (LuaError. "Reordered child nodes are not the same as current child nodes"))))
      (-> (attachment/reorder workspace node-id list-kw reordered-child-node-ids)
          (with-meta {:type :transaction-step})
          (rt/wrap-userdata "editor.tx.reorder(...)")))))

;; endregion
