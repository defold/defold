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

(ns editor.outline
  (:require [clojure.set :as set]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.core :as core]
            [editor.id :as id]
            [editor.localization :as localization]
            [editor.resource :as resource]
            [internal.cache :as c]
            [internal.graph.types :as gt]
            [internal.util :as util]
            [schema.core :as s]
            [service.log :as log]
            [util.coll :as coll]
            [util.defonce :as defonce])
  (:import [com.defold.editor.localization MessagePattern]
           [internal.graph.types Arc]))

(set! *warn-on-reflection* true)

(defn- req-satisfied? [req node]
  (g/node-instance*? (:node-type req) node))

(defn- find-req [node reqs]
  (when reqs
    (first (filter #(req-satisfied? % node) reqs))))

(defn- serialize
  [fragment]
  (g/write-graph fragment (core/write-handlers)))

(defn- match-reqs [root-nodes target-item]
  (when-let [all-reqs (:child-reqs target-item)]
    (loop [root-nodes root-nodes
           matched-reqs []]
      (if-let [node (first root-nodes)]
        (if-let [match (find-req node all-reqs)]
          (recur (rest root-nodes) (conj matched-reqs match))
          nil)
        (when (seq matched-reqs)
          [target-item matched-reqs])))))

(defn- valid-link? [value]
  (resource/resource? value))

(g/deftype OutlineData {:node-id                              s/Int
                        :node-outline-key                     (s/maybe s/Str)
                        :label                                (s/conditional
                                                                string? s/Str
                                                                localization/message-pattern? MessagePattern)
                        :icon                                 s/Str
                        (s/optional-key :link)                (s/maybe (s/pred valid-link?))
                        (s/optional-key :children)            [s/Any]
                        (s/optional-key :child-reqs)          [s/Any]
                        (s/optional-key :properties)          (g/value-type-schema g/Properties)
                        (s/optional-key :outline-error?)      s/Bool
                        (s/optional-key :outline-overridden?) s/Bool
                        (s/optional-key :outline-reference?)  s/Bool
                        (s/optional-key :outline-show-link?)  s/Bool
                        s/Keyword                             s/Any})

(g/defnode OutlineNode
  (input source-outline OutlineData)
  (input child-outlines OutlineData :array)
  (output node-outline OutlineData :abstract))

(defonce/record OutlineEntrySelection [node-id key-path])

(defn entry-selection? [selection]
  (instance? OutlineEntrySelection selection))

(defn selection-path
  "Extends an outline selection path within a node.

  A different node starts a new path."
  [parent-path {:keys [node-id node-outline-key]}]
  (if (and (coll/not-empty parent-path)
           (= node-id (first parent-path)))
    (cond-> parent-path node-outline-key (conj node-outline-key))
    [node-id]))

(defn selection-id
  "Returns the selection identity for an outline path.

  Ordinary entries select their node. Shared-id entries select a path within
  that node."
  [path]
  (if (= 1 (count path))
    (first path)
    (->OutlineEntrySelection (first path) (subvec path 1))))

(defn selection-node-id
  "Returns the graph node referenced by a node or outline-entry selection."
  [selection]
  (if (entry-selection? selection)
    (:node-id selection)
    selection))

;; An OutlineEntry represents one occurrence of an item in the outline. Its
;; paths identify where it appears, even when the same node appears elsewhere.
;; The parent field points to the entry one level up in the outline.
;;
;; For a sprite (3) inside a game object (2) in a collection (1), the entry
;; looks like this.
;;   item = original OutlineData for "sprite"
;;   parent = OutlineEntry for "go"
;;   item-id-path = [1 2 3]
;;   node-outline-key-path = [1 "go" "sprite"]
(defonce/record OutlineEntry [item parent item-id-path node-outline-key-path])

;; An OutlineTreeItem holds an entry and a vector of its immediate children.
;; Each child is also an OutlineTreeItem. The view starts at the root and
;; follows the children to build the visible outline.
;;
;;   OutlineTreeItem for "go"
;;     entry = OutlineEntry for "go"
;;     children = [OutlineTreeItem for "sprite"]
(defonce/record OutlineTreeItem [^OutlineEntry entry children])

(definline tree-item-entry
  ^OutlineEntry [^OutlineTreeItem tree-item]
  `(.-entry ~(with-meta tree-item {:tag `OutlineTreeItem})))

(definline tree-item-children [^OutlineTreeItem tree-item]
  `(.-children ~(with-meta tree-item {:tag `OutlineTreeItem})))

(definline entry-item [^OutlineEntry entry]
  `(.-item ~(with-meta entry {:tag `OutlineEntry})))

(definline entry-parent
  ^OutlineEntry [^OutlineEntry entry]
  `(.-parent ~(with-meta entry {:tag `OutlineEntry})))

(definline entry-item-id-path [^OutlineEntry entry]
  `(.-item-id-path ~(with-meta entry {:tag `OutlineEntry})))

(definline entry-node-outline-key-path [^OutlineEntry entry]
  `(.-node-outline-key-path ~(with-meta entry {:tag `OutlineEntry})))

(defn make-outline-entry
  ^OutlineEntry [parent {:keys [node-id node-outline-key] :as item}]
  (let [parent-item-id-path (if (nil? parent) [] (entry-item-id-path parent))
        parent-selection-id (peek parent-item-id-path)

        parent-selection-path
        (if (entry-selection? parent-selection-id)
          (into [(:node-id parent-selection-id)] (:key-path parent-selection-id))
          [parent-selection-id])

        item-selection-id
        (selection-id (selection-path parent-selection-path item))

        node-outline-key-path
        (if parent
          (cond-> (entry-node-outline-key-path parent)
            node-outline-key (conj node-outline-key))
          [node-id])]
    (->OutlineEntry item
                    parent
                    (conj parent-item-id-path item-selection-id)
                    node-outline-key-path)))

(defn entry-selection-id [entry]
  (peek (entry-item-id-path entry)))

(defn- make-entry-tree-impl [parent item]
  (let [entry (make-outline-entry parent item)]
    (->OutlineTreeItem entry (mapv #(make-entry-tree-impl entry %) (:children item)))))

(defn make-entry-tree [outline]
  (make-entry-tree-impl nil outline))

(defn- find-target-item
  "Returns the compatible item, its requirements, and the row it came from."
  [entry root-nodes]
  (loop [entry entry]
    (when entry
      (let [item (entry-item entry)]
        (if-let [match (or (match-reqs root-nodes item)
                           (match-reqs root-nodes (:alt-outline item)))]
          (conj match entry)
          (recur (entry-parent entry)))))))

(defn selection-candidates
  "Collects occurrences of the selected items in outline source order."
  [entry-tree selection]
  (if (or (nil? entry-tree) (coll/empty? selection))
    {}
    (let [selected-ids (set selection)]
      (util/group-into
        {} [] entry-selection-id
        (coll/into-> [entry-tree] :eduction
          (coll/tree-xf tree-item-children tree-item-children)
          (map tree-item-entry)
          (filter #(contains? selected-ids (entry-selection-id %))))))))

(defn selection-entries
  "Resolves the selected entries from their candidate occurrences.

  Preferred item paths retain selected occurrences of entries appearing more
  than once. Missing occurrences fall back to the first matching entry."
  [candidates-by-id selection preferred-item-paths]
  (coll/into-> selection []
    (distinct)
    (mapcat (fn selected-occurrences [id]
              (let [candidates (get candidates-by-id id)

                    preferred
                    (filterv #(contains? preferred-item-paths (entry-item-id-path %)) candidates)]
                (or (coll/not-empty preferred)
                    (some-> (get candidates 0) vector)))))))

(defn selection-roots
  "Excludes selected descendants and duplicate occurrences from a selection."
  [entries]
  (let [selected-paths
        (coll/into-> entries #{}
          (map entry-item-id-path))]
    (coll/into-> entries []
      (filter (fn selection-root [entry]
                (loop [ancestor (entry-parent entry)]
                  (if (nil? ancestor)
                    true
                    (when-not (contains? selected-paths (entry-item-id-path ancestor))
                      (recur (entry-parent ancestor)))))))
      (util/distinct-by entry-selection-id))))

(defn- claim-outline-impl [outline old-node-id new-node-id]
  (if (not= old-node-id (:node-id outline))
    outline
    (cond-> (assoc outline :node-id new-node-id)
      (:children outline)
      (update :children
              (fn claim-outline-children [children]
                (if (coll/not-any? #(= old-node-id (:node-id %)) children)
                  children
                  (with-meta
                    (mapv #(claim-outline-impl % old-node-id new-node-id) children)
                    (meta children))))))))

(defn claim-outline
  "Rebases an outline and its shared-node entries onto a new owner.

  Ordinary child graph nodes keep their identities and subtrees."
  [outline new-node-id]
  (claim-outline-impl outline (:node-id outline) new-node-id))

(defn selection-id->outline
  "Returns a map from selection identities to available outline entries."
  [root]
  (letfn [(collect [result parent-path item]
            (let [path (selection-path parent-path item)]
              (reduce #(collect %1 path %2)
                      (assoc result (selection-id path) item)
                      (:children item))))]
    (collect {} [] root)))

(defn- outline-attachments
  [node-id]
  (letfn [(collect [attachments parent-id item]
            (let [child-id (:node-id item)

                  attachments
                  (cond-> attachments
                    (not= parent-id child-id) (conj [parent-id child-id]))]
              (reduce #(collect %1 child-id %2) attachments (:children item))))]
    ;; Shared-id entries group UI items without introducing graph attachments.
    ;; Traverse their children directly instead of reading the same node again.
    (collect [] node-id (g/node-value node-id :node-outline))))

(defn- add-attachments
  [fragment root-ids]
  (let [{:keys [node-id->serial-id]} fragment

        original-attachments
        (coll/into-> root-ids []
          (mapcat outline-attachments))

        tx-attach-arcs
        (coll/into-> original-attachments #{}
          (mapcat (fn [[parent-id child-id]]
                    (let [parent-outline (g/node-value parent-id :node-outline)
                          child-nodes [(g/node-by-id child-id)]

                          [item [req]]
                          (or (match-reqs child-nodes parent-outline)
                              (match-reqs child-nodes (:alt-outline parent-outline)))]
                      (when-let [tx-attach-fn (:tx-attach-fn req)]
                        (let [target-id (g/override-root (:node-id item))
                              tx-data (tx-attach-fn target-id child-id)]
                          (eduction
                            (keep (fn [arc]
                                    (let [source-serial-id
                                          (node-id->serial-id (gt/source-id arc))

                                          target-serial-id
                                          (node-id->serial-id (gt/target-id arc))]
                                      (when (and source-serial-id target-serial-id)
                                        [source-serial-id (gt/source-label arc)
                                         target-serial-id (gt/target-label arc)]))))
                            (g/tx-data-added-arcs tx-data))))))))

        attachments
        (coll/into-> original-attachments []
          (keep (fn [[parent-id child-id]]
                  (let [parent-serial-id (node-id->serial-id parent-id)
                        child-serial-id (node-id->serial-id child-id)]
                    (when (and parent-serial-id child-serial-id)
                      [parent-serial-id child-serial-id])))))]
    (-> fragment
        (assoc :attachments attachments)
        (update :arcs (partial filterv #(not (contains? tx-attach-arcs %)))))))

(defn- default-copy-traverse [basis ^Arc arc]
  (let [src-node-id (.source-id arc)
        tgt-node-id (.target-id arc)
        tgt-label (.target-label arc)]
    (or (= :copied-nodes tgt-label)
        (and (or (= :child-outlines tgt-label)
                 (= :source-outline tgt-label))
             (g/node-instance? basis OutlineNode tgt-node-id)
             (let [src-node (g/node-by-id basis src-node-id)]
               (not (and (g/node-instance*? resource/ResourceNode src-node)
                         (some? (resource/path (resource/node-resource basis src-node))))))))))

(defn copy
  ([project source-entries]
   (copy project source-entries default-copy-traverse))
  ([project source-entries traverse?]
   (let [root-ids
         (coll/into-> source-entries []
           (map #(-> % entry-item :node-id))
           (distinct))

         fragment
         (-> (g/copy root-ids {:traverse? traverse?
                               :external-refs {project :project}
                               :external-labels {project #{:collision-groups
                                                           :display-height
                                                           :display-width
                                                           :default-tex-params
                                                           :settings}}})
             (add-attachments root-ids))]

     (serialize fragment))))

(defn- read-only? [entry]
  (-> entry entry-item (:read-only false)))

(defn- root? [entry]
  (nil? (entry-parent entry)))

(defn delete? [entries]
  (and (coll/not-any? read-only? entries)
       (coll/not-any? root? entries)))

(defn cut? [source-entries]
  (and (delete? source-entries)
       (loop [source-entries source-entries
              common-node-types nil]
         (if-let [entry (first source-entries)]
           (let [root-nodes [(g/node-by-id (-> entry entry-item :node-id))]
                 parent (entry-parent entry)
                 [_ reqs] (find-target-item parent root-nodes)
                 node-types (set (map :node-type reqs))

                 common-node-types
                 (if common-node-types
                   (set/intersection common-node-types node-types)
                   node-types)]
             (if (and reqs (seq common-node-types))
               (recur (rest source-entries) common-node-types)
               false))
           true))))

(defn cut!
  ([project source-entries]
   (cut! project source-entries []))
  ([project source-entries extra-tx-data]
   (let [data (copy project source-entries)

         root-ids
         (coll/into-> source-entries []
           (map #(-> % entry-item :node-id))
           (distinct))]
     (g/transact
       (concat
         (g/operation-label (localization/message "operation.cut"))
         (for [id root-ids]
           (g/delete-node (g/override-root id)))
         extra-tx-data))
     data)))

(defn- deserialize
  [text]
  (g/read-graph text (core/read-handlers)))

(defn- paste [project fragment]
  (g/paste fragment {:external-refs {:project project}}))

(defn- nodes-by-id
  [paste-data]
  (->> (:tx-data paste-data)
       (g/tx-data-added-nodes)
       (coll/pair-map-by g/node-id identity)))

(defn- root-nodes [paste-data]
  (let [id->node (nodes-by-id paste-data)]
    (mapv (partial get id->node) (:root-node-ids paste-data))))

(defn- attach-pasted-nodes!
  [op-label op-seq item reqs root-node-ids]
  (assert (= (count reqs) (count root-node-ids)))
  (let [target (g/override-root (:node-id item))]
    ;; The tx-attach-fn will often look at the scope and assign unique names for
    ;; the pasted nodes. Performing individual transactions here means they will
    ;; get to see the names of the nodes that were pasted alongside them.
    (dorun
      (map (fn [node req]
             (when-let [tx-attach-fn (:tx-attach-fn req)]
               (g/transact
                 (concat
                   (g/operation-label op-label)
                   (g/operation-sequence op-seq)
                   (tx-attach-fn target node)))))
           root-node-ids
           reqs))))

(defn- do-paste!
  [op-label op-seq {:keys [paste-data attachments item requirements]} select-fn]
  (let [serial-id->node-id (:serial-id->node-id paste-data)
        id->node (nodes-by-id paste-data)
        root-nodes (root-nodes paste-data)]
    (g/transact
      (concat
        (g/operation-label op-label)
        (g/operation-sequence op-seq)
        (:tx-data paste-data)))
    (attach-pasted-nodes! op-label op-seq item requirements (:root-node-ids paste-data))
    (doseq [[parent-serial-id child-serial-id] attachments]
      (let [parent-id (serial-id->node-id parent-serial-id)
            parent-outline (g/node-value parent-id :node-outline)
            child-id (serial-id->node-id child-serial-id)
            child-node (id->node child-id)

            [item reqs]
            (or (match-reqs [child-node] parent-outline)
                (match-reqs [child-node] (:alt-outline parent-outline)))]
        (attach-pasted-nodes! op-label op-seq item reqs [child-id])))
    (when select-fn
      (g/transact
        (concat
          (g/operation-label op-label)
          (g/operation-sequence op-seq)
          (select-fn (mapv :_node-id root-nodes)))))))

(defn- prepare-paste [project entry data]
  (let [fragment (deserialize data)
        paste-data (paste project fragment)]
    (when-let [[item requirements target-entry] (find-target-item entry (root-nodes paste-data))]
      {:paste-data paste-data
       :attachments (:attachments fragment)
       :item item
       :requirements requirements
       :target-entry target-entry})))

(defn paste! [project entry data select-fn]
  (when-let [prepared (prepare-paste project entry data)]
    (do-paste! (localization/message "operation.paste") (gensym) prepared select-fn)))

(defn paste? [project entry data]
  (try
    (some? (prepare-paste project entry data))
    (catch Exception e
      (log/warn :exception e)
      ; TODO - ignore
      false)))

(defn drag? [entries]
  (delete? entries))

(defn- prepare-drop [project source-entries hovered-entry data]
  (let [basis (g/now)

        ;; Compare override roots since the same node can appear under
        ;; multiple instances of a collection.
        root-node-id
        (fn root-node-id [entry]
          (g/override-root basis (-> entry entry-item :node-id)))

        source-node-ids (coll/into-> source-entries #{} (map root-node-id))

        ;; Block dropping a row onto itself or inside its own subtree.
        inside-source
        (loop [entry hovered-entry]
          (when entry
            (or (contains? source-node-ids (root-node-id entry))
                (recur (entry-parent entry)))))]
    (when-not inside-source
      (when-let [{:keys [item target-entry] :as prepared} (prepare-paste project hovered-entry data)]
        ;; The receiving row may be an ancestor of the hovered row.
        (let [target-node-id (g/override-root basis (:node-id item))
              target-key-path (:key-path (entry-selection-id target-entry))]
          (when (coll/not-any?
                  (fn dropping-into-source-parent? [source-entry]
                    (when-let [parent (entry-parent source-entry)]
                      (let [parent-item (entry-item parent)]
                        (or (and (= target-key-path (:key-path (entry-selection-id parent)))
                                 (= target-node-id (root-node-id parent)))
                            (= target-node-id (some->> parent-item :alt-outline :node-id (g/override-root basis)))))))
                  source-entries)
            prepared))))))

(defn drop? [project source-entries hovered-entry data]
  (some? (prepare-drop project source-entries hovered-entry data)))

(defn drop! [project source-entries hovered-entry data select-fn]
  (when-let [prepared (prepare-drop project source-entries hovered-entry data)]
    (let [op-label (localization/message "operation.drop")
          op-seq (gensym)]
      (g/transact
        (concat
          (g/operation-label op-label)
          (g/operation-sequence op-seq)
          (for [source-entry source-entries]
            (g/delete-node (g/override-root (-> source-entry entry-item :node-id))))))
      (do-paste! op-label op-seq prepared select-fn))))

(defn- trim-digits
  ^String [^String id]
  (loop [index (.length id)]
    (if (zero? index)
      ""
      (if (Character/isDigit (.charAt id (unchecked-dec index)))
        (recur (unchecked-dec index))
        (subs id 0 index)))))

(defn name-resource-pairs [taken-ids resources]
  (let [names (id/resolve-all (map resource/base-name resources) taken-ids)]
    (map vector names resources)))

(defn gen-node-outline-keys [prefixes]
  (loop [prefixes prefixes
         counts-by-prefix {}
         node-outline-keys []]
    (if-some [prefix (first prefixes)]
      (let [^long count (get counts-by-prefix prefix 0)]
        (assert (string? (coll/not-empty prefix)))
        (recur (next prefixes)
               (assoc counts-by-prefix prefix (inc count))
               (conj node-outline-keys (str prefix count))))
      node-outline-keys)))

(defn taken-node-outline-keys
  ([parent-outline-node]
   (g/with-auto-evaluation-context evaluation-context
     (taken-node-outline-keys parent-outline-node evaluation-context)))
  ([parent-outline-node evaluation-context]
   (coll/into-> (:children (g/node-value parent-outline-node :node-outline evaluation-context)) #{}
     (keep :node-outline-key))))

(defn next-node-outline-key [template-node-outline-key taken-node-outline-keys]
  ;; Contrary to resolve-id, we want to return the next id following the highest
  ;; existing id. We don't want added nodes to reuse freed slots.
  (let [prefix (trim-digits template-node-outline-key)

        next-index
        (inc (coll/reduce-> taken-node-outline-keys -1
               (filter #(string/starts-with? % prefix))
               (map #(subs % (count prefix)))
               (map #(Long/parseUnsignedLong %))
               max))]
    (str prefix next-index)))
