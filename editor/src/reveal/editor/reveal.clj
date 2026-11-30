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

(ns editor.reveal
  (:require [cljfx.fx.button :as fx.button]
            [cljfx.fx.h-box :as fx.h-box]
            [cljfx.fx.label :as fx.label]
            [cljfx.fx.v-box :as fx.v-box]
            [clojure.core.async :as a]
            [clojure.core.async.impl.channels]
            [clojure.core.cache :as cache]
            [clojure.main :as m]
            [clojure.string :as str]
            [dynamo.graph :as g]
            [editor.buffers :as buffers]
            [editor.code.data]
            [editor.gl.vertex2]
            [editor.math :as math]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [internal.cache]
            [internal.graph :as ig]
            [internal.graph.types :as gt]
            [internal.system :as is]
            [util.coll :as coll]
            [util.eduction :as e]
            [util.fn :as fn]
            [vlaaad.reveal :as r])
  (:import [clojure.core.async.impl.channels ManyToManyChannel]
           [clojure.core.cache BasicCache]
           [clojure.lang IRef]
           [com.defold.util Endpoint]
           [editor.code.data Cursor CursorRange]
           [editor.gl.vertex2 VertexBuffer]
           [editor.resource FileResource ZipResource]
           [editor.workspace BuildResource]
           [internal.cache RetainingLRUCache]
           [internal.graph.types Arc Graph]
           [java.util.concurrent.atomic AtomicLong]
           [javafx.beans.value ChangeListener ObservableValue]
           [javafx.scene Parent]
           [javax.vecmath Color3f Color4f Matrix3d Matrix3f Matrix4d Matrix4f Point2d Point2f Point3d Point3f Point4d Point4f Quat4d Quat4f Tuple2d Tuple2f Tuple3d Tuple3f Tuple4d Tuple4f Vector2d Vector2f Vector3d Vector3f Vector4d Vector4f]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

(defn- workspace []
  0)

(defn- as-endpoint [value annotation]
  (if (gt/endpoint? value)
    value
    (let [[node-id label] (::node-id+label annotation)]
      (when (and (g/node-id? node-id)
                 (keyword? label))
        (g/endpoint node-id label)))))

(defn- as-node-id [value annotation]
  (cond
    (g/node-id? value)
    value

    (gt/endpoint? value)
    (g/endpoint-node-id value)

    :else
    (let [[node-id] (::node-id+label annotation)]
      (when (g/node-id? node-id)
        node-id))))

(defn- as-node-id+label [value annotation]
  (if (gt/endpoint? value)
    [(g/endpoint-node-id value)
     (g/endpoint-label value)]
    (let [[node-id label :as node-id+label] (::node-id+label annotation)]
      (when (and (g/node-id? node-id)
                 (keyword? label))
        node-id+label))))

(defn- inspection-cache [{:keys [cache-atom local-atom]}]
  ;; Reuse the persistent entry map to avoid copying the entire system cache.
  (let [cache (some-> cache-atom deref)

        entries
        (condp instance? cache
          RetainingLRUCache (.cache ^RetainingLRUCache cache)
          BasicCache (.cache ^BasicCache cache)
          (into {} cache))]
    (cache/basic-cache-factory (into entries @local-atom))))

(defn- make-inspection-system [evaluation-context]
  ;; A tree can outlive its evaluation-context. Its own system keeps
  ;; materialized children available for later expansions.
  (let [source-system (or @g/*the-system* g/fake-system)
        cloned-system (g/clone-system source-system)

        system
        (assoc cloned-system
          :on-system-thread? fn/constantly-true
          ::source-node-id-generator (is/node-id-generator source-system)
          ::first-private-node-id (.get ^AtomicLong (is/node-id-generator cloned-system)))]
    (atom
      (if-not evaluation-context
        system
        (let [{:keys [basis-ref] :as evaluation-context}
              (g/live-run-evaluation-context evaluation-context)]
          (assoc system
            :graph @basis-ref
            :cache (inspection-cache evaluation-context)))))))

(defn- inspection-system [annotation]
  (or (::inspection-system annotation)
      (make-inspection-system (::evaluation-context annotation))))

(defn- node-value-or-err [system node-id label]
  (try
    (locking system
      (binding [g/*the-system* system]
        [(g/node-value node-id label) nil]))
    (catch Exception e
      [nil e])))

(defn- node-value-or-err->sf [[v e]]
  (if e
    (let [{:clojure.error/keys [cause class]} (-> e Throwable->map m/ex-triage)]
      (r/as e (r/raw-string (or cause class) {:fill :error})))
    (r/stream v)))

(defn- node-id-sf [basis node-id]
  (let [type-sym (symbol (:k (g/node-type* basis node-id)))]
    (r/horizontal
      (r/raw-string
        (if (g/node-instance? basis resource-node/ResourceNode node-id)
          (or (resource/proj-path (resource-node/resource basis node-id))
              "[in-memory]")
          "")
        {:fill :string})
      (r/raw-string (str "#" node-id) {:fill :scalar})
      (r/raw-string (str "@" type-sym) {:fill :object}))))

(declare label-tree-node)

(defn- node-children-fn [system node-id]
  (fn []
    (let [basis (is/basis @system)
          node-type-def @(g/node-type* basis node-id)
          override-original (g/override-original basis node-id)
          children (->> [:input :property :output]
                        (mapcat (fn [k] (keys (get node-type-def k))))
                        distinct
                        sort
                        (map
                          (fn [label]
                            (label-tree-node system node-id label))))]
      (cond->> children
        override-original
        (cons {:value override-original
               :annotation {::inspection-system system}
               :render (r/horizontal
                         (r/raw-string "override-original" {:fill :symbol})
                         r/separator
                         (node-id-sf basis override-original))
               :children (node-children-fn system override-original)})))))

(defn- label-tree-node [system node-id label]
  (let [[v e :as v-or-e] (node-value-or-err system node-id label)
        basis (is/basis @system)
        inputs (g/inputs basis node-id label)
        outputs (g/outputs basis node-id label)
        related-node (fn [relation rel-node-id related-label]
                       (let [[v e :as v-or-e]
                             (node-value-or-err system rel-node-id related-label)]
                         {:value (or e v)
                          :annotation {::inspection-system system
                                       ::node-id+label [rel-node-id related-label]}
                          :render (r/horizontal
                                    (r/raw-string relation {:fill :util})
                                    (r/stream related-label)
                                    (r/raw-string " of " {:fill :util})
                                    (node-id-sf (is/basis @system) rel-node-id)
                                    (r/raw-string ": " {:fill :util})
                                    (node-value-or-err->sf v-or-e))
                          :children (node-children-fn system rel-node-id)}))]
    (cond->
      {:value (or e v)
       :annotation {::inspection-system system
                    ::node-id+label [node-id label]}
       :render (r/horizontal
                 (r/stream label)
                 r/separator
                 (node-value-or-err->sf v-or-e))}
      (or (coll/not-empty inputs) (coll/not-empty outputs))
      (assoc :children #(concat
                          (map (fn [arc]
                                 (related-node "<- " (gt/source-id arc) (gt/source-label arc)))
                               inputs)
                          (map (fn [arc]
                                 (related-node "-> " (gt/target-id arc) (gt/target-label arc)))
                               outputs))))))

(defn- node-tree [system node-id]
  {:value node-id
   :annotation {::inspection-system system}
   :render (node-id-sf (is/basis @system) node-id)
   :children (node-children-fn system node-id)})

(defn root-tree-node [evaluation-context node-id]
  (let [inspection-system (make-inspection-system evaluation-context)]
    (node-tree inspection-system node-id)))

(r/defaction ::defold:node-tree [x ann]
  (when-some [node-id (as-node-id x ann)]
    (let [system (inspection-system ann)]
      (when (g/node-by-id (is/basis @system) node-id)
        (fn []
          {:fx/type r/tree-view
           :branch? :children
           :render #(:render % (:value %))
           :valuate :value
           :annotate :annotation
           :children #((:children %))
           :root (node-tree system node-id)})))))

(defn- render-endpoint [basis root-endpoint endpoint]
  (let [node-id (g/endpoint-node-id endpoint)
        label (g/endpoint-label endpoint)
        cached (contains? (g/cached-outputs (g/node-type* basis node-id)) label)]
    (r/horizontal
      (r/raw-string (str label) {:fill (if cached :object :keyword)})
      (r/raw-string " of " {:fill :util})
      (if (and (not= endpoint root-endpoint)
               (= node-id (g/endpoint-node-id root-endpoint)))
        (r/raw-string "self" {:fill :string})
        (node-id-sf basis node-id)))))

(r/defaction ::defold:predecessors [x ann]
  (when-let [root-endpoint (as-endpoint x ann)]
    (let [system (inspection-system ann)
          basis (is/basis @system)

          endpoint-predecessors
          (fn/memoize
            (fn endpoint-predecessors [endpoint]
              (coll/not-empty
                (g/immediate-predecessor-endpoints
                  basis
                  (g/endpoint-node-id endpoint)
                  (g/endpoint-label endpoint)))))]
      (when (endpoint-predecessors root-endpoint)
        (fn []
          {:fx/type r/tree-view
           :render #(render-endpoint basis root-endpoint %)
           :annotate (constantly {::inspection-system system})
           :branch? endpoint-predecessors
           :children (comp sort endpoint-predecessors)
           :root root-endpoint})))))

(defn- endpoint-successors [basis endpoint]
  (ig/successors basis (g/endpoint-node-id endpoint) (g/endpoint-label endpoint)))

(r/defaction ::defold:successors [x ann]
  (when-some [endpoint (as-endpoint x ann)]
    (let [system (inspection-system ann)
          basis (is/basis @system)]
      (when (endpoint-successors basis endpoint)
        (fn []
          {:fx/type r/tree-view
           :render #(render-endpoint basis endpoint %)
           :annotate (constantly {::inspection-system system})
           :branch? (comp seq #(endpoint-successors basis %))
           :children (comp sort #(endpoint-successors basis %))
           :root endpoint})))))

(defn node-id-in-context
  ([node-id]
   (node-id-in-context node-id nil))
  ([node-id evaluation-context]
   (let [inspection-system (make-inspection-system evaluation-context)]
     (r/stream node-id {::inspection-system inspection-system}))))

(defn- de-duplicating-observable [ref f]
  (reify IRef
    (deref [_] (f @ref))
    (addWatch [this key callback]
      (add-watch ref [this key] (fn [_ _ old new]
                                  (let [old (f old)
                                        new (f new)]
                                    (when-not (= old new)
                                      (callback key this old new))))))
    (removeWatch [this key]
      (remove-watch ref [this key]))))

(defn watch-all [node-id label]
  {:fx/type r/ref-watch-all-view
   :ref (de-duplicating-observable
          g/*the-system*
          (fn [sys]
            (binding [g/*the-system* (atom (g/clone-system sys))]
              (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
                (g/node-value node-id label evaluation-context)))))})

(r/defaction ::defold:watch [x ann]
  (when-let [[node-id label] (as-node-id+label x ann)]
    (when-let [live-system @g/*the-system*]
      (let [{::keys [source-node-id-generator first-private-node-id]}
            (some-> ann ::inspection-system deref)]
        ;; The live graph can assign a private id to an unrelated node.
        (when (or (nil? source-node-id-generator)
                  (and (identical? source-node-id-generator (is/node-id-generator live-system))
                       (< (long node-id) (long first-private-node-id))
                       (g/node-by-id (is/basis live-system) node-id)))
          #(watch-all node-id label))))))

(defn- stream-arc-contents [arc]
  (apply
    r/horizontal
    (r/stream (gt/source-id arc))
    r/separator
    (r/stream (gt/source-label arc))
    r/separator
    (r/stream (gt/target-id arc))
    r/separator
    (r/stream (gt/target-label arc))
    (when-let [other (seq (dissoc arc :source-id :source-label :target-id :target-label))]
      [r/separator
       (->> other
            (eduction (map r/horizontally))
            (r/horizontally))])))

(r/defstream Arc [arc]
  (r/horizontal
    (r/raw-string "#g/arc [" {:fill :object})
    (stream-arc-contents arc)
    (r/raw-string "]" {:fill :object})))

(r/defstream Endpoint [endpoint]
  (r/horizontal
    (r/raw-string "#g/endpoint [" {:fill :object})
    (r/stream (g/endpoint-node-id endpoint))
    r/separator
    (r/stream (g/endpoint-label endpoint))
    (r/raw-string "]" {:fill :object})))

(r/defstream Graph [graph]
  (r/horizontal
    (r/raw-string "#g/graph {" {:fill :object})
    (r/stream :tx-id)
    r/separator
    (r/stream (gt/tx-id graph))
    r/separator
    (r/stream :nodes)
    r/separator
    (r/stream (count (gt/nodes graph)))
    r/separator
    (r/stream :arcs)
    r/separator
    (r/stream (gt/graph-arc-count graph))
    (r/raw-string "}" {:fill :object})))

(defn- read-file-resource [str-expr]
  `(workspace/resolve-workspace-resource (workspace) ~str-expr))

(r/defstream FileResource [resource]
  (r/horizontal
    (r/raw-string "#resource/file" {:fill :object})
    r/separator
    (r/stream (resource/proj-path resource))))

(defn- read-zip-resource [str-expr]
  `(workspace/find-resource (workspace) ~str-expr))

(r/defstream ZipResource [resource]
  (r/horizontal
    (r/raw-string "#resource/zip" {:fill :object})
    r/separator
    (r/stream (resource/proj-path resource))))

(r/defstream BuildResource [resource]
  (r/horizontal
    (r/raw-string "#resource/build" {:fill :object})
    r/separator
    (r/stream (resource/proj-path resource))))

(defn- stream-cursor-contents [{:keys [row col] :as cursor}]
  (apply
    r/horizontal
    (r/stream row)
    r/separator
    (r/stream col)
    (when-let [other (seq (dissoc cursor :row :col))]
      [r/separator
       (->> other
            (eduction (map r/horizontally))
            (r/horizontally))])))

(r/defstream Cursor [{:keys [row col] :as cursor}]
  (r/horizontal
    (r/raw-string "#code/cursor [" {:fill :object})
    (stream-cursor-contents cursor)
    (r/raw-string "]" {:fill :object})))

(r/defstream CursorRange [{:keys [from to] :as range}]
  (r/horizontal
    (r/raw-string "#code/range [" {:fill :object})
    (apply
      r/horizontal
      (r/as from
            (r/horizontal
              (r/raw-string "[" {:fill :object})
              (stream-cursor-contents from)
              (r/raw-string "]" {:fill :object})))
      r/separator
      (r/as to
            (r/horizontal
              (r/raw-string "[" {:fill :object})
              (stream-cursor-contents to)
              (r/raw-string "]" {:fill :object})))
      (when-let [rest (seq (dissoc range :from :to))]
        [r/separator (->> rest (eduction (map r/horizontally)) (r/horizontally))]))
    (r/raw-string "]" {:fill :object})))

(r/defaction ::javafx:children [x]
  (when (instance? Parent x)
    (constantly {:fx/type r/tree-view
                 :render (fn [^Parent node]
                           (r/horizontal
                             (r/raw-string (.getName (class node)) {:fill :object})
                             (r/raw-string (format "@%08x" (System/identityHashCode node))
                                           {:fill :util})
                             (r/raw-string (str (when-let [id (.getId node)]
                                                  (str "#" id))
                                                (when-let [style-classes (seq (.getStyleClass node))]
                                                  (str/join (map #(str "." %) style-classes)))
                                                (when-let [pseudo-classes (seq (.getPseudoClassStates node))]
                                                  (str/join (map #(str ":" %) pseudo-classes))))
                                           {:fill :string})))
                 :root x
                 :branch? #(and (instance? Parent %)
                                (seq (.getChildrenUnmodifiable ^Parent %)))
                 :children #(vec (.getChildrenUnmodifiable ^Parent %))})))

(r/defaction ::javafx:watch:latest [x]
  (when (instance? ObservableValue x)
    (fn []
      (let [^ObservableValue x x
            watches (atom {})
            ref (reify IRef
                  (deref [_]
                    (.getValue x))
                  (addWatch [this k f]
                    (let [^ChangeListener listener (fn [_ old new]
                                                     (f this k old new))
                          old-watches (first (swap-vals! watches assoc k listener))]
                      (when-let [^ChangeListener old-listener (old-watches k)]
                        (.removeListener x old-listener))
                      (.addListener x listener)))
                  (removeWatch [_ k]
                    (let [old-watches (first (swap-vals! watches dissoc k))]
                      (when-let [^ChangeListener old-listener (old-watches k)]
                        (.removeListener x old-listener)))))]
        {:fx/type r/ref-watch-latest-view
         :ref ref}))))

(r/defstream ManyToManyChannel [ch]
  (r/horizontal
    (r/raw-string "(a/chan " {:fill :object})
    (r/raw-string (format "#_0x%08x" (System/identityHashCode ch)) {:fill :util})
    (r/raw-string ")" {:fill :object})))

(r/defaction ::lsp:watch [x]
  (when (= :editor.lsp/running-lsps (:type (meta x)))
    (fn []
      {:fx/type r/observable-view
       :ref x
       :fn (fn [in->state]
             {:fx/type fx.v-box/lifecycle
              :children (for [[in state] in->state]
                          {:fx/type fx.v-box/lifecycle
                           :v-box/vgrow :always
                           :children [{:fx/type fx.h-box/lifecycle
                                       :alignment :center-left
                                       :padding 10
                                       :spacing 5
                                       :children [{:fx/type fx.label/lifecycle
                                                   :max-width ##Inf
                                                   :h-box/hgrow :always
                                                   :text (format "LSP server #0x%08x" (System/identityHashCode in))}
                                                  {:fx/type fx.button/lifecycle
                                                   :focus-traversable false
                                                   :text "Shutdown"
                                                   :on-action (fn [_] (a/close! in))}]}
                                      {:fx/type r/value-view
                                       :v-box/vgrow :always
                                       :value state}]})})})))

(defn- bytes-to-primitive-vec [^bytes bytes byte-order data-type]
  (let [primitive-type (buffers/primitive-type-kw data-type)]
    (-> (buffers/wrap-byte-array bytes byte-order)
        (buffers/as-typed-buffer primitive-type)
        (buffers/reducible)
        (coll/into-> (vector-of primitive-type)))))

(defn- bytes-to-primitive-vec-action [value byte-order primitive-type]
  (when (bytes? value)
    #(bytes-to-primitive-vec value byte-order primitive-type)))

(r/defaction ::bytes:to-big-endian-shorts [x]
  (bytes-to-primitive-vec-action x :byte-order/big-endian :short))

(r/defaction ::bytes:to-big-endian-ints [x]
  (bytes-to-primitive-vec-action x :byte-order/big-endian :int))

(r/defaction ::bytes:to-big-endian-longs [x]
  (bytes-to-primitive-vec-action x :byte-order/big-endian :long))

(r/defaction ::bytes:to-big-endian-floats [x]
  (bytes-to-primitive-vec-action x :byte-order/big-endian :float))

(r/defaction ::bytes:to-big-endian-doubles [x]
  (bytes-to-primitive-vec-action x :byte-order/big-endian :double))

(r/defaction ::bytes:to-little-endian-shorts [x]
  (bytes-to-primitive-vec-action x :byte-order/little-endian :short))

(r/defaction ::bytes:to-little-endian-ints [x]
  (bytes-to-primitive-vec-action x :byte-order/little-endian :int))

(r/defaction ::bytes:to-little-endian-longs [x]
  (bytes-to-primitive-vec-action x :byte-order/little-endian :long))

(r/defaction ::bytes:to-little-endian-floats [x]
  (bytes-to-primitive-vec-action x :byte-order/little-endian :float))

(r/defaction ::bytes:to-little-endian-doubles [x]
  (bytes-to-primitive-vec-action x :byte-order/little-endian :double))

(r/defstream VertexBuffer [^VertexBuffer vertex-buffer]
  (let [vertex-description (.vertex-description vertex-buffer)
        usage (.usage vertex-buffer)
        buf (.buf vertex-buffer)
        buf-items-per-vertex (.buf-items-per-vertex vertex-buffer)
        version (.version vertex-buffer)]
    (r/type-tagged
      'vtx/VertexBuffer {:fill :object}
      (r/horizontal
        (r/raw-string "{" {:fill :object})
        (r/entries
          {:usage usage
           :version version
           :buf-items-per-vertex buf-items-per-vertex
           :buf buf
           :vertex-description vertex-description})
        (r/raw-string "}" {:fill :object})))))

(defn- vecmath-matrix-sf [matrix]
  (let [row-col-strs (math/vecmath-matrix-pprint-strings matrix)]
    (r/type-tagged
      (symbol "v" (.getSimpleName (class matrix))) {:fill :object}
      (r/horizontal
        (r/raw-string "[" {:fill :object})
        (apply
          r/vertical
          (coll/into-> row-col-strs :eduction
            (map (fn [col-strs]
                   (apply
                     r/horizontal
                     (coll/into-> col-strs :eduction
                       (map (fn [col-str]
                              (let [style (if (math/zero-vecmath-matrix-col-str? col-str)
                                            {:fill :util}
                                            {:fill :scalar})]
                                (r/raw-string col-str style))))
                       (interpose r/separator)))))))
        (r/raw-string "]" {:fill :object})))))

(r/defstream Matrix3d [^Matrix3d matrix]
  (vecmath-matrix-sf matrix))

(r/defstream Matrix3f [^Matrix3f matrix]
  (vecmath-matrix-sf matrix))

(r/defstream Matrix4d [^Matrix4d matrix]
  (vecmath-matrix-sf matrix))

(r/defstream Matrix4f [^Matrix4f matrix]
  (vecmath-matrix-sf matrix))

(defn- vecmath-tuple-sf [^Class tuple-class & component-values]
  (r/type-tagged
    (symbol "v" (.getSimpleName tuple-class)) {:fill :object}
    (apply
      r/horizontal
      (r/raw-string "[" {:fill :object})
      (-> component-values
          (coll/into-> :eduction
            (map r/stream)
            (interpose r/separator))
          (e/conj (r/raw-string "]" {:fill :object}))))))

(r/defstream Tuple2d [^Tuple2d tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple)))

(r/defstream Tuple2f [^Tuple2f tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple)))

(r/defstream Tuple3d [^Tuple3d tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple) (.getZ tuple)))

(r/defstream Tuple3f [^Tuple3f tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple) (.getZ tuple)))

(r/defstream Tuple4d [^Tuple4d tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple) (.getZ tuple) (.getW tuple)))

(r/defstream Tuple4f [^Tuple4f tuple]
  (vecmath-tuple-sf (class tuple) (.getX tuple) (.getY tuple) (.getZ tuple) (.getW tuple)))

(defn- read-color-3f [[x y z]]
  `(Color3f. ~x ~y ~z))

(defn- read-color-4f [[x y z w]]
  `(Color4f. ~x ~y ~z ~w))

(defn- read-matrix-3d [[m00 m01 m02 m10 m11 m12 m20 m21 m22]]
  `(Matrix3d. ~m00 ~m01 ~m02 ~m10 ~m11 ~m12 ~m20 ~m21 ~m22))

(defn- read-matrix-3f [[m00 m01 m02 m10 m11 m12 m20 m21 m22]]
  `(Matrix3f. ~m00 ~m01 ~m02 ~m10 ~m11 ~m12 ~m20 ~m21 ~m22))

(defn- read-matrix-4d [[m00 m01 m02 m03 m10 m11 m12 m13 m20 m21 m22 m23 m30 m31 m32 m33]]
  `(Matrix4d. ~m00 ~m01 ~m02 ~m03 ~m10 ~m11 ~m12 ~m13 ~m20 ~m21 ~m22 ~m23 ~m30 ~m31 ~m32 ~m33))

(defn- read-matrix-4f [[m00 m01 m02 m03 m10 m11 m12 m13 m20 m21 m22 m23 m30 m31 m32 m33]]
  `(Matrix4f. ~m00 ~m01 ~m02 ~m03 ~m10 ~m11 ~m12 ~m13 ~m20 ~m21 ~m22 ~m23 ~m30 ~m31 ~m32 ~m33))

(defn- read-point-2d [[x y]]
  `(Point2d. ~x ~y))

(defn- read-point-2f [[x y]]
  `(Point2f. ~x ~y))

(defn- read-point-3d [[x y z]]
  `(Point3d. ~x ~y ~z))

(defn- read-point-3f [[x y z]]
  `(Point3f. ~x ~y ~z))

(defn- read-point-4d [[x y z w]]
  `(Point4d. ~x ~y ~z ~w))

(defn- read-point-4f [[x y z w]]
  `(Point4f. ~x ~y ~z ~w))

(defn- read-quat-4d [[x y z w]]
  `(Quat4d. ~x ~y ~z ~w))

(defn- read-quat-4f [[x y z w]]
  `(Quat4f. ~x ~y ~z ~w))

(defn- read-vector-2d [[x y]]
  `(Vector2d. ~x ~y))

(defn- read-vector-2f [[x y]]
  `(Vector2f. ~x ~y))

(defn- read-vector-3d [[x y z]]
  `(Vector3d. ~x ~y ~z))

(defn- read-vector-3f [[x y z]]
  `(Vector3f. ~x ~y ~z))

(defn- read-vector-4d [[x y z w]]
  `(Vector4d. ~x ~y ~z ~w))

(defn- read-vector-4f [[x y z w]]
  `(Vector4f. ~x ~y ~z ~w))

(comment
  ;; A map containing simple values for manual testing.
  (sorted-map
    :arc (assoc (gt/->Arc 12345 :source-label 54321 :target-label) :ex/arc "ex")
    :color-3f (Color3f. 0.0 0.1 0.2)
    :color-4f (Color4f. 0.0 0.1 0.2 0.3)
    :cursor (assoc (Cursor. 5 80) :ex/cursor "ex")
    :cursor-range (assoc (CursorRange. (assoc (Cursor. 4 0) :ex/from-cursor "ex")
                                       (assoc (Cursor. 5 80) :ex/to-cursor "ex")) :ex/cursor-range "ex")
    :endpoint (g/endpoint 12345 :label)
    :matrix-3d (Matrix3d. 0.0 0.1 0.2
                          1.0 1.1 1.2
                          2.0 2.1 2.2)
    :matrix-3f (Matrix3f. 0.0 0.1 0.2
                          1.0 1.1 1.2
                          2.0 2.1 2.2)
    :matrix-4d (Matrix4d. 0.0 0.1 0.2 0.3
                          1.0 1.1 1.2 1.3
                          2.0 2.1 2.2 2.3
                          3.0 3.1 3.2 3.3)
    :matrix-4f (Matrix4f. 0.0 0.1 0.2 0.3
                          1.0 1.1 1.2 1.3
                          2.0 2.1 2.2 2.3
                          3.0 3.1 3.2 3.3)
    :point-2d (Point2d. 0.0 0.1)
    :point-2f (Point2f. 0.0 0.1)
    :point-3d (Point3d. 0.0 0.1 0.2)
    :point-3f (Point3f. 0.0 0.1 0.2)
    :point-4d (Point4d. 0.0 0.1 0.2 0.3)
    :point-4f (Point4f. 0.0 0.1 0.2 0.3)
    :quat-4d (Quat4d. 0.0 0.1 0.2 0.3)
    :quat-4f (Quat4f. 0.0 0.1 0.2 0.3)
    :vector-2d (Vector2d. 0.0 0.1)
    :vector-2f (Vector2f. 0.0 0.1)
    :vector-3d (Vector3d. 0.0 0.1 0.2)
    :vector-3f (Vector3f. 0.0 0.1 0.2)
    :vector-4d (Vector4d. 0.0 0.1 0.2 0.3)
    :vector-4f (Vector4f. 0.0 0.1 0.2 0.3)))
