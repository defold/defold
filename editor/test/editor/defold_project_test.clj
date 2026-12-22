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

(ns editor.defold-project-test
  (:require [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.collection :as collection]
            [editor.defold-project :as project]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.game-object :as game-object]
            [editor.gui :as gui]
            [editor.localization :as localization]
            [editor.placeholder-resource :as placeholder-resource]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.graph.types :as gt]
            [service.log :as log]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll :refer [pair]]
            [util.eduction :as e]
            [util.fn :as fn])
  (:import [clojure.lang ArityException]))

(g/defnode ANode
  (inherits resource-node/ResourceNode)
  (property value-piece g/Str)
  (property value g/Str
            (set (fn [evaluation-context self _old-value _new-value]
                   (let [input (g/node-value self :value-input evaluation-context)]
                     (g/set-property self :value-piece (str (first input)))))))
  (property source-resource resource/Resource
            (set (fn [{:keys [basis-ref] :as evaluation-context} self _old-value new-value]
                   (let [project (project/get-project @basis-ref)]
                     (:tx-data (project/connect-resource-node evaluation-context project new-value self [[:value :value-input]]))))))
  (input project-node-id g/NodeID)
  (input value-input g/Str))

(g/defnode BNode
  (inherits resource-node/ResourceNode)
  (property value g/Str)
  (output save-value g/Str (g/fnk [value] value)))

;; Resource sync reloads materialized nodes and their prerequisites while
;; leaving added resources and replacements for untouched shells unread.
(deftest resource-sync-preserves-materialization-test
  (doseq [prerequisite-change [:added :changed :unchanged]
          excluded [false true]]
    (testing (str (name prerequisite-change) ", excluded: " excluded)
      (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (when excluded
            (test-util/write-defunload-patterns! project-path ["/prerequisite.sync" "/unloaded.sync" "/added.sync"]))
          (with-clean-system
            (let [workspace (test-util/setup-workspace! project-path)
                  read-proj-paths (atom [])
                  loaded-proj-paths (atom [])]
              (g/transact
                (workspace/register-resource-type workspace
                  :ext "sync"
                  :node-type BNode
                  :read-fn (fn read-sync-resource [_read-opts resource readable]
                             (swap! read-proj-paths conj (resource/proj-path resource))
                             (read-string (slurp readable)))
                  :write-fn pr-str
                  :dependencies-fn
                  (fn sync-dependencies [_read-opts _resource source-value]
                    (-> {}
                        (dependency-classifications/add
                          :dependency
                          (:dependencies source-value))
                        (dependency-classifications/add
                          :editor-prerequisite
                          (:editor-prerequisites source-value))))
                  :load-fn (fn load-sync-resource [_load-opts {:keys [node-id resource source-value]}]
                             (swap! loaded-proj-paths conj (resource/proj-path resource))
                             (g/set-property node-id :value (:value source-value)))))
              (let [project (test-util/setup-project! workspace)]
                (doseq [proj-path ["/loaded.sync" "/unloaded.sync"]]
                  (test-util/write-file-resource! workspace proj-path {:value "initial"}))
                (when (not= :added prerequisite-change)
                  (test-util/write-file-resource! workspace "/prerequisite.sync" {:value "initial"}))
                (workspace/resource-sync! workspace)
                (is (coll/empty? @read-proj-paths))
                (is (coll/empty? @loaded-proj-paths))
                (let [node-id (project/get-resource-node project "/loaded.sync")]
                  (is (= "initial" (g/node-value node-id :value))))
                (is (= ["/loaded.sync"] @loaded-proj-paths))
                (test-util/write-file-resource! workspace "/loaded.sync"
                  {:value "updated"
                   :dependencies ["/prerequisite.sync" "/added.sync"]
                   :editor-prerequisites ["/prerequisite.sync"]})
                (doseq [proj-path ["/unloaded.sync" "/added.sync"]]
                  (test-util/write-file-resource! workspace proj-path {:value "updated"}))
                (when (not= :unchanged prerequisite-change)
                  (test-util/write-file-resource! workspace "/prerequisite.sync" {:value "updated"}))
                (reset! read-proj-paths [])
                (reset! loaded-proj-paths [])
                (binding [project/report-defunload-issues! (fn/make-call-logger)]
                  (workspace/resource-sync! workspace))
                (is (= #{"/loaded.sync" "/prerequisite.sync"}
                       (set @read-proj-paths)))
                (is (= ["/prerequisite.sync" "/loaded.sync"] @loaded-proj-paths))
                (let [node-id (project/get-resource-node project "/loaded.sync")]
                  (is (= "updated" (g/node-value node-id :value))))
                (doseq [proj-path ["/unloaded.sync" "/added.sync"]]
                  (let [node-id (project/get-resource-node project proj-path)]
                    (is (not (resource-node/loaded? node-id)))
                    (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
                    (is (= "updated" (g/node-value node-id :value)))
                    (is (resource-node/loaded? node-id))))))))))))

;; Reload must refresh the tx-cached :load-opts and :nodes-by-resource-path
;; if a connect-fn populated them before all resource shells were connected.
(deftest reload-replaces-tx-cached-load-opts-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              project (test-util/setup-project! workspace)]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "reference"
              :node-type ANode
              :read-fn (fn read-reference [_read-opts _owner-resource readable] (slurp readable))
              :write-fn identity
              :connect-fn (fn connect-reference [project _self _resource]
                            (g/callback-ec
                              (fn cache-load-opts [evaluation-context]
                                (project/evaluation-context-load-opts! project evaluation-context :tx-cache/reuse))))
              :load-fn (fn load-reference [{:keys [resolve-resource-fn]} {:keys [node-id owner-resource source-value]}]
                         (if (resource/proj-path? source-value)
                           (g/set-property node-id :source-resource (resolve-resource-fn owner-resource source-value))
                           (g/set-property node-id :value source-value)))))
          (test-util/write-file-resource! workspace "/consumer.reference" "initial")
          (workspace/resource-sync! workspace)
          (let [consumer (project/get-resource-node project "/consumer.reference")]
            (is (= "initial" (g/node-value consumer :value))))
          (test-util/write-file-resource! workspace "/consumer.reference" "/source.reference")
          (test-util/write-file-resource! workspace "/source.reference" "source value")
          (workspace/resource-sync! workspace)
          (let [consumer (project/get-resource-node project "/consumer.reference")]
            (is (= "source value" (g/node-value consumer :value-input)))))))))

;; get-resource-node must find a node added after a lookup for the same
;; resource missed earlier in the transaction.
(deftest get-resource-node-retries-cached-miss-test
  (with-clean-system
    (let [workspace (test-util/setup-workspace! "test/resources/empty_project")
          project (test-util/setup-project! workspace)
          missing-resource (workspace/resolve-workspace-resource workspace "/missing.png")
          [resource-node-id] (g/take-node-ids 1)]
      (g/transact
        [(g/callback-ec
           (fn before-creation [evaluation-context]
             (project/evaluation-context-load-opts! project evaluation-context :tx-cache/reuse)
             (is (nil? (project/get-resource-node project missing-resource evaluation-context)))))
         (project/make-resource-nodes-tx-data project [[resource-node-id missing-resource]])
         (g/callback-ec
           (fn after-creation [evaluation-context]
             (is (= resource-node-id (project/get-resource-node project missing-resource evaluation-context)))))]))))

;; Pending creation recorded during dependency tracing must stay in the dry
;; run. Otherwise the real connection can reuse a pending node-id and omit
;; the transaction steps that create the missing resource's node. For an
;; existing excluded resource, both tracing and the real connection can use
;; its shell's node-id without reading the file.
(deftest connect-resource-node-isolates-dependency-tracing-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/write-defunload-patterns! project-path ["/unloaded.trace"])
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              reads (atom 0)]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "trace"
              :node-type BNode
              :read-fn (fn read-resource [_read-opts _resource readable]
                         (swap! reads inc)
                         (slurp readable))
              :write-fn identity
              :load-fn (fn load-resource [_load-opts {:keys [node-id source-value]}]
                         (g/set-property node-id :value source-value))))
          (test-util/write-file-resource! workspace "/unloaded.trace" "loaded value")
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                consumer (g/make-node! ANode)]
            (doseq [proj-path ["/missing.trace" "/unloaded.trace"]]
              (let [resource (workspace/resolve-workspace-resource workspace proj-path)]
                (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
                  ;; Cache the real :nodes-by-resource-path map before the dry
                  ;; run. A cold lookup would return a nil placeholder, making
                  ;; even /unloaded.trace appear missing. Warming the map
                  ;; ensures the test exercises pending creation for the
                  ;; missing resource and a connection to the existing shell.
                  (g/tx-cached-node-value! project :nodes-by-resource-path evaluation-context :tx-cache/reuse)
                  (let [dry-evaluation-context (g/dry-run-evaluation-context evaluation-context)
                        {:keys [node-id]} (project/connect-resource-node
                                            dry-evaluation-context project resource consumer [[:value :value-input]])]
                    (if (= "/missing.trace" proj-path)
                      (is (= node-id (get-in @(:tx-data-context-atom dry-evaluation-context) [:created-resource-nodes resource])))
                      (is (not (resource-node/loaded? @(:basis-ref dry-evaluation-context) node-id)))))
                  (is (coll/empty? @(:tx-data-context-atom evaluation-context)))
                  (is (zero? @reads))
                  (let [{:keys [node-id tx-data]}
                        (project/connect-resource-node evaluation-context project resource consumer [[:value :value-input]])]
                    (g/transact tx-data)
                    (is (= node-id (project/get-resource-node project resource)))
                    (if (= "/missing.trace" proj-path)
                      (is (g/error? (g/node-value node-id :value)))
                      (do
                        (is (zero? @reads))
                        (is (not (resource-node/loaded? node-id)))
                        (is (= "loaded value" (g/node-value node-id :value)))
                        (is (= "loaded value" (g/node-value consumer :value-input)))
                        (is (= 1 @reads))))))))))))))

;; Progress tracing must isolate the save callback's transaction cache before
;; it wraps node-value, so the real save does not reuse a nil placeholder.
(deftest save-data-tracing-isolates-transaction-context-test
  (with-clean-system
    (let [workspace (test-util/setup-workspace! "test/resources/empty_project")
          project (test-util/setup-project! workspace)]
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (g/materialize-node! (project/get-resource-node project "/game.project" evaluation-context) evaluation-context)
        (let [save-data-fn (fn save-data [project evaluation-context]
                             (g/tx-cached-value! evaluation-context [::save-data]
                               (project/all-save-data project evaluation-context)
                               :tx-cache/reuse))
              save-data (project/save-data-with-progress project evaluation-context save-data-fn progress/null-render-progress!)]
          (is (coll/any? #(= "/game.project" (resource/proj-path (:resource %))) save-data))
          (is (identical? save-data (::save-data @(:tx-data-context-atom evaluation-context)))))))))

;; An empty migration-info map selects all direct editor-prerequisite
;; referencers. Other dependencies and transitive referencers stay unloaded.
(deftest migration-info-selects-direct-prerequisite-referencers-test
  (test-util/with-temp-project-content {}
    (g/transact
      (workspace/register-resource-type workspace
        :ext "migration"
        :node-type BNode
        :read-fn (fn read-resource [_read-opts _resource readable]
                   (slurp readable))
        :write-fn identity
        :load-fn (fn load-resource [_load-opts {:keys [node-id source-value]}]
                   (g/set-property node-id :value source-value))
        :potential-dependencies {:editor-prerequisite #{"migration"}
                                 :dependency #{"migration"}
                                 :editor-dependency #{"migration"}}
        :dependencies-fn
        (fn dependencies [_read-opts _resource source-value]
          (case source-value
            "direct" {"/target.migration" #{:editor-prerequisite}}
            "both" {"/target.migration" #{:dependency :editor-prerequisite}}
            "indirect" {"/direct.migration" #{:editor-prerequisite}}
            "dependency" {"/target.migration" #{:dependency}}
            "editor-dependency" {"/target.migration" #{:editor-dependency}}
            {}))
        :migration-info-fn
        (fn migration-info [source-value save-value]
          (when (and (= "legacy" source-value) (= "updated" save-value))
            {}))))
    (test-util/write-file-resource! workspace "/target.migration" "legacy")
    (doseq [name ["direct" "both" "indirect" "dependency" "editor-dependency"]]
      (test-util/write-file-resource! workspace (str "/" name ".migration") name))
    (workspace/resource-sync! workspace)
    (let [nodes (g/node-value project :nodes-by-resource-path)]
      (test-util/prop! (nodes "/target.migration") :value "updated")
      (test-util/save-project! project)
      (doseq [proj-path ["/direct.migration" "/both.migration"]]
        (is (resource-node/loaded? (nodes proj-path)) proj-path))
      (doseq [proj-path ["/indirect.migration" "/dependency.migration" "/editor-dependency.migration"]]
        (is (not (resource-node/loaded? (nodes proj-path))) proj-path)))))

(g/defnode CachedSaveValueNode
  (inherits resource-node/ResourceNode)
  (output save-value g/Any :cached (g/constantly nil)))

(defn- register-resource-types [workspace types]
  (for [type types]
    (apply workspace/register-resource-type workspace (flatten (vec type)))))

(deftest loading
  (with-clean-system
    (test-util/with-ui-run-later-rebound
      (let [load-fn-call-count (atom 0)
            seen-read-opts (atom [])
            seen-load-opts (atom [])
            sanitized-owner-resources (atom [])

            read-a
            (fn read-a [read-opts _owner-resource readable]
              (swap! seen-read-opts conj read-opts)
              (read-string (slurp readable)))

            sanitize-a
            (fn sanitize-a [read-opts owner-resource source-value]
              (is (resource/resource? owner-resource))
              (is (coll/any? #(identical? read-opts %) @seen-read-opts))
              (swap! sanitized-owner-resources conj owner-resource)
              (update source-value :b #((:resolve-proj-path-fn read-opts) owner-resource %)))

            dependencies-a
            (fn dependencies-a [_read-opts _owner-resource source-value]
              {(:b source-value) #{:dependency :editor-prerequisite}})

            connect-a
            (fn connect-a [project self _resource]
              (g/connect project :_node-id self :project-node-id))

            load-a
            (fn load-a [{:keys [project] :as load-opts} {:keys [owner-resource resource source-value] self :node-id :as node-load-info}]
              (is (identical? owner-resource resource))
              (swap! load-fn-call-count inc)
              (swap! seen-load-opts conj load-opts)
              (is (= {:b "/b.type_b"} source-value))
              (is (= (resource/resource->sha256-hex resource) (:disk-sha256 node-load-info)))
              (is (= {(:b source-value) #{:dependency :editor-prerequisite}}
                     (:dependency-classifications node-load-info)))
              (let [source-resource (workspace/resolve-resource owner-resource (:b source-value))]
                (e/concat
                  (g/callback-ec
                    (fn check-connect-fn-happened [evaluation-context]
                      (is (identical? load-opts (:load-opts @(:tx-data-context-atom evaluation-context))))
                      (is (= project (g/node-value self :project-node-id evaluation-context)))))
                  (g/set-property self :value-piece "set incorrectly")
                  (g/set-property self :source-resource source-resource)
                  (g/set-property self :value "bogus value"))))

            load-b
            (fn load-b [load-opts {:keys [owner-resource resource] self :node-id :as node-load-info}]
              (is (identical? owner-resource resource))
              (swap! load-fn-call-count inc)
              (swap! seen-load-opts conj load-opts)
              (is (not (contains? node-load-info :source-value)))
              (is (not (contains? node-load-info :disk-sha256)))
              (let [data (read-string (slurp resource))]
                (g/set-property self :value (:value data))))

            workspace (workspace/make-workspace (.getAbsolutePath (io/file "test/resources/load_project"))
                                                {}
                                                {}
                                                test-util/localization)]
        (g/transact
          (concat
            (placeholder-resource/register-resource-types workspace)
            (register-resource-types workspace [{:ext "type_a"
                                                 :node-type ANode
                                                 :read-fn (fn [read-opts owner-resource readable]
                                                            (sanitize-a read-opts owner-resource (read-a read-opts owner-resource readable)))
                                                 :dependencies-fn dependencies-a
                                                 :connect-fn connect-a
                                                 :load-fn load-a
                                                 :label "Type A"}
                                                {:ext "type_b"
                                                 :node-type BNode
                                                 :load-fn load-b
                                                 :label "Type B"}])))
        (workspace/resource-sync! workspace)
        (let [project (test-util/setup-project! workspace)
              a1 (project/get-resource-node project "/a1.type_a")
              b (project/get-resource-node project "/b.type_b")]
          (is (zero? @load-fn-call-count))
          (is (coll/empty? @seen-read-opts))
          (g/with-auto-evaluation-context evaluation-context
            (is (= "t" (g/node-value a1 :value-piece evaluation-context)))
            (is (= 2 @load-fn-call-count))
            (is (not (resource-node/loaded? @(:basis-ref evaluation-context) (project/get-resource-node project "/a2.type_a" evaluation-context))))
            (is (= "t" (g/node-value (project/get-resource-node project "/a2.type_a" evaluation-context) :value-piece evaluation-context))))
          (is (= 3 @load-fn-call-count))
          (is (nil? (g/raw-property-value (g/now) b :source-value+disk-sha256)))
          (is (= 2 (count @seen-read-opts)))
          (is (= #{"/a1.type_a" "/a2.type_a"}
                 (into #{} (map resource/proj-path) @sanitized-owner-resources)))
          (is (coll/every? #(identical? (first @seen-read-opts) %) @seen-read-opts))
          (is (coll/every? #(ifn? (:resolve-proj-path-fn %)) @seen-read-opts))
          (is (coll/every? #(= project (:project %)) @seen-load-opts))
          (is (coll/every? #(identical? (first @seen-load-opts) %) @seen-load-opts))
          (let [expected-workspace workspace

                {:keys [code-preprocessor
                        editable->type-ext->resource-type
                        proj-path->resource-node-id
                        resolve-resource-fn
                        script-intelligence
                        workspace]}
                (first @seen-load-opts)

                owner-resource (workspace/find-resource workspace "/a1.type_a")
                target-resource (workspace/find-resource workspace "/a2.type_a")]

            (is (= expected-workspace workspace))
            (is (= (g/node-value project :nodes-by-resource-path) proj-path->resource-node-id))
            (is (= (project/code-preprocessors project) code-preprocessor))
            (is (= (project/script-intelligence project) script-intelligence))
            (doseq [editable [true false]]
              (is (= (workspace/get-resource-type-map workspace editable)
                     (editable->type-ext->resource-type editable))))
            (with-redefs [g/now (fn [] (throw (AssertionError. "Unexpected graph query")))
                          g/unsafe-basis (fn [] (throw (AssertionError. "Unexpected graph query")))
                          g/node-value (fn [& _] (throw (AssertionError. "Unexpected graph evaluation")))
                          g/raw-property-value (fn [& _] (throw (AssertionError. "Unexpected graph property read")))]
              (is (identical? target-resource (resolve-resource-fn owner-resource "a2.type_a")))
              (is (identical? target-resource (resolve-resource-fn owner-resource "/a2.type_a")))
              (is (identical? target-resource (resolve-resource-fn nil "/a2.type_a")))
              (is (thrown-with-msg?
                    Exception
                    #"Unable to resolve relative path \"a2.type_a\" without a base-proj-path."
                    (resolve-resource-fn nil "a2.type_a")))
              (is (nil? (resolve-resource-fn owner-resource nil)))
              (is (nil? (resolve-resource-fn owner-resource "")))
              (let [missing-resource (resolve-resource-fn owner-resource "missing.type_a")]
                (is (resource/file-resource? missing-resource))
                (is (= "/missing.type_a" (resource/proj-path missing-resource)))
                (is (identical? missing-resource (resolve-resource-fn owner-resource "missing.type_a"))))))
          (is (= "t" (g/node-value a1 :value-piece))))))))

;; Verifies only callback arity errors use plugin-incompatibility handling in
;; eager and deferred loading. Other illegal arguments retain their existing
;; handling or propagation.
(deftest resource-type-function-invalid-arguments
  (doseq [materialize [false true]

          function-key
          [:connect-fn
           :dependencies-fn
           :load-fn
           :read-fn]

          [failure exception-type invalid-fn]
          [[:too-few
            ArityException
            (fn too-few-arguments [] nil)]
           [:too-many
            ArityException
            (fn too-many-arguments [_a _b _c _d _e _f _g _h] nil)]
           [:illegal-argument
            IllegalArgumentException
            (fn illegal-argument [& _args]
              (throw (IllegalArgumentException. "Intentional illegal argument")))]]]

    (testing (str function-key " " failure ", materialize: " materialize)
      (let [load-project
            (fn load-project []
              (with-clean-system
                (test-util/with-ui-run-later-rebound
                  (let [applied-load-tx-counter (atom 0)
                        project-path (.getAbsolutePath (io/file "test/resources/load_project"))
                        workspace (workspace/make-workspace project-path {} {} test-util/localization)]
                    (g/transact
                      (e/concat
                        (placeholder-resource/register-resource-types workspace)
                        (workspace/register-resource-type workspace
                          (assoc {:ext "type_b"
                                  :node-type BNode
                                  :read-fn (fn read-resource [_read-opts _owner-resource readable]
                                             (read-string (slurp readable)))
                                  :load-fn (fn load-resource [_load-opts {:keys [node-id source-value]}]
                                             (e/concat
                                               (g/callback swap! applied-load-tx-counter inc)
                                               (g/set-property node-id :value (:value source-value))))
                                  :write-fn pr-str}
                            function-key invalid-fn))))
                    (workspace/resource-sync! workspace)
                    (let [project (log/without-logging (test-util/setup-project! workspace))
                          node-id (project/get-resource-node project "/b.type_b")

                          _ (when-not materialize
                              (log/without-logging
                                (let [resource (resource-node/resource node-id)
                                      node-load-infos (project/read-nodes (g/now) [(pair node-id resource)] :force-read true)]
                                  (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil))))

                          error-value (log/without-logging (g/node-value node-id :build-targets))]
                      {:defective (g/defective? node-id)
                       :error-value (g/error-value? error-value)
                       :exception-type (type (-> error-value :user-data :exception))
                       :applied-load-tx-count @applied-load-tx-counter
                       :save-data-connected (coll/any? #(= node-id (gt/source-id %))
                                                       (g/inputs (g/now) project :save-data))
                       :save-data-error (g/error-value? (g/node-value node-id :save-data))
                       :severity (:severity error-value)
                       :message (:message error-value)})))))]

        (if (and (= :illegal-argument failure)
                 (= :connect-fn function-key))
          ;; Not caught.
          (is (thrown-with-msg?
                IllegalArgumentException
                #"Intentional illegal argument"
                (load-project)))

          ;; Caught and marks the node defective.
          (is (= {:defective true
                  :error-value true
                  :exception-type exception-type
                  :applied-load-tx-count 0
                  :save-data-connected false
                  :save-data-error true
                  :severity :fatal
                  :message (if (= ArityException exception-type)
                             (localization/message
                               "error.resource-not-loaded-update-extension"
                               {"resource" "/b.type_b"})
                             (localization/message
                               "error.resource-not-loaded-with-error"
                               {"resource" "/b.type_b"
                                "error" "Intentional illegal argument"}))}
                 (load-project))))))))

;; Verifies read errors are stored for the unjammable source-value output even
;; though a failed read produces no source-value.
(deftest read-errors-are-stored-as-source-values
  (with-clean-system
    (test-util/with-ui-run-later-rebound
      (let [read-exception (ex-info "Intentional read failure" {})
            project-path (.getAbsolutePath (io/file "test/resources/load_project"))
            workspace (workspace/make-workspace project-path {} {} test-util/localization)]
        (g/transact
          (e/concat
            (placeholder-resource/register-resource-types workspace)
            (workspace/register-resource-type workspace
              :ext "type_b"
              :node-type BNode
              :read-fn (fn read-resource [_read-opts _owner-resource _readable]
                         (throw read-exception))
              :load-fn (fn load-resource [_load-opts _node-load-info] nil)
              :write-fn pr-str)))
        (workspace/resource-sync! workspace)
        (let [project (log/without-logging (test-util/setup-project! workspace))
              node-id (project/get-resource-node project "/b.type_b")]
          (log/without-logging
            (g/materialize-node! node-id))
          (let [source-value (g/node-value node-id :source-value)]
            (is (g/defective? node-id))
            (is (g/error-value? source-value))
            (is (identical? read-exception (-> source-value :user-data :exception)))))))))

;; Verifies eager loading caches defective nodes' read errors in both save
;; outputs. Evaluating jammed outputs alone would not detect missing entries.
(deftest read-errors-are-cached-for-save-outputs
  (with-clean-system
    (test-util/with-ui-run-later-rebound
      (let [project-path (.getAbsolutePath (io/file "test/resources/load_project"))
            workspace (workspace/make-workspace project-path {} {} test-util/localization)]
        (g/transact
          (e/concat
            (placeholder-resource/register-resource-types workspace)
            (workspace/register-resource-type workspace
              :ext "type_b"
              :node-type CachedSaveValueNode
              :read-fn (fn read-resource [_read-opts _owner-resource _readable]
                         (throw (ex-info "Intentional read failure" {})))
              :connect-fn (fn connect-resource [project node-id _resource]
                            (g/connect node-id :save-data project :save-data))
              :load-fn (fn load-resource [_load-opts _node-load-info] nil)
              :write-fn pr-str)))
        (workspace/resource-sync! workspace)
        (let [project (log/without-logging (test-util/setup-project! workspace))
              node-id (project/get-resource-node project "/b.type_b")
              resource (resource-node/resource node-id)

              [node-load-info :as node-load-infos]
              (log/without-logging
                (project/read-nodes (g/now) [(pair node-id resource)] :force-read true))]
          (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
          (project/cache-loaded-save-data! node-load-infos project #{})
          (let [read-error (:save-data (g/node-value node-id :_output-jammers))]
            (is (g/defective? node-id))
            (is (g/error-value? read-error))
            (is (= read-error (:read-error node-load-info)))
            (is (not (contains? node-load-info :dependency-error)))
            (is (not (contains? node-load-info :source-value)))
            (is (not (contains? node-load-info :disk-sha256)))
            (doseq [label [:save-data :save-value]]
              (testing (name label)
                (is (identical? read-error
                                (get (g/cache) (g/endpoint node-id label))))))))))))

;; A binary placeholder has neither a source value nor a digest. Bulk loading
;; must still record its successful read on the node.
(deftest binary-placeholder-load-info
  (test-util/with-temp-project-content {"/binary.unknown" (byte-array 2048)}
    (let [node-id (project/get-resource-node project "/binary.unknown")
          resource (resource-node/resource node-id)

          [node-load-info :as node-load-infos]
          (project/read-nodes (g/now) [(pair node-id resource)] :force-read true)]
      (is (nil? (get node-load-info :source-value ::missing)))
      (is (nil? (get node-load-info :disk-sha256 ::missing)))
      (is (not (contains? node-load-info :read-error)))
      (is (not (contains? node-load-info :dependency-error)))
      (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
      (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
      (is (= (pair nil nil) (g/raw-property-value (g/now) node-id :source-value+disk-sha256))))))

;; Retain game object, collection and GUI scene outlines, but allow child
;; outlines to be evicted. The supplied basis may predate a node deletion.
(deftest retain-node-outline-test
  (with-clean-system
    (doseq [[node-type retain] [[collection/CollectionNode true]
                                [game-object/GameObjectNode true]
                                [gui/GuiSceneNode true]
                                [gui/BoxNode false]]]
      (let [node-id (g/make-node! node-type)
            endpoint (g/endpoint node-id :node-outline)
            basis (g/now)]
        (testing (name (g/node-type-kw basis node-id))
          (is (= retain (project/cache-retain? endpoint)))
          (is (not (project/cache-retain? (g/endpoint node-id :scene))))
          (g/delete-node! node-id)
          (is (= retain (project/cache-retain? basis endpoint)))
          (is (not (project/cache-retain? endpoint))))))))

(deftest embedded-load-owner-resource
  (doseq [editability [:editable :non-editable]]
    (testing (name editability)
      (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (when (= :non-editable editability)
            (test-util/set-non-editable-directories! project-path ["/nested"]))
          (with-clean-system
            (test-util/with-ui-run-later-rebound
              (let [workspace (test-util/setup-workspace! project-path)
                    loaded (atom [])
                    prototype-desc {:embedded-components
                                    [{:id "probe"
                                      :type "ownerprobe"
                                      :data {:path "target.type_b"}}]}]
                (g/transact
                  (workspace/register-resource-type workspace
                    :ext "ownerprobe"
                    :editable (= :editable editability)
                    :node-type BNode
                    :read-fn (fn [_read-opts _owner-resource readable]
                               (read-string (slurp readable)))
                    :write-fn pr-str
                    :load-fn (fn [load-opts {:keys [owner-resource resource source-value] :as node-load-info}]
                               (swap! loaded conj [load-opts node-load-info])
                               (is (resource/memory-resource? resource))
                               (is (= (:data resource) source-value))
                               (is (not (contains? node-load-info :disk-sha256)))
                               (is (= "/nested/target.type_b"
                                      (resource/proj-path (workspace/resolve-resource owner-resource (:path source-value)))))
                               nil)))
                (test-util/write-file-resource! workspace "/nested/standalone.go" prototype-desc)
                (test-util/write-file-resource! workspace "/nested/container.collection"
                  {:name "container"
                   :embedded-instances [{:id "embedded" :data prototype-desc}]})
                (workspace/resource-sync! workspace)
                (let [project (test-util/setup-project! workspace)]
                  (is (coll/empty? @loaded))
                  (g/with-auto-evaluation-context evaluation-context
                    (doseq [proj-path ["/nested/standalone.go" "/nested/container.collection"]]
                      (g/node-value (project/get-resource-node project proj-path evaluation-context) :save-value evaluation-context)))
                  (is (= 2 (count @loaded)))
                  (is (= #{"/nested/standalone.go" "/nested/container.collection"}
                         (into #{} (map (comp resource/proj-path :owner-resource second)) @loaded)))
                  (is (coll/every? #(= project (:project (first %))) @loaded))
                  (is (coll/every? #(identical? (ffirst @loaded) (first %)) @loaded)))))))))))

;; Verifies prerequisite-only loading and transactional disk state, guarding
;; against materialization retaining the old graph user-data storage.
(deftest materialization-follows-only-prerequisites
  (doseq [[classifications follow-prerequisites]
          [[#{:dependency} false]
           [#{:editor-dependency} false]
           [#{:dependency :editor-prerequisite} true]
           [#{:editor-prerequisite} true]]]
    (testing (str classifications)
      (with-clean-system
        (test-util/with-ui-run-later-rebound
          (let [workspace (workspace/make-workspace (.getAbsolutePath (io/file "test/resources/load_project")) {} {} test-util/localization)
                loaded (atom [])

                load-fn
                (fn load-resource [_load-opts {:keys [node-id resource source-value]}]
                  (swap! loaded conj (resource/proj-path resource))
                  (g/set-property node-id :value (or (:value source-value) "a")))]
            (g/transact
              [(placeholder-resource/register-resource-types workspace)
               (workspace/register-resource-type workspace
                 :ext "type_a"
                 :node-type BNode
                 :read-fn (fn [_read-opts _resource readable] (read-string (slurp readable)))
                 :write-fn pr-str
                 :dependencies-fn (fn dependencies [_read-opts _resource source-value]
                                    {(:b source-value) classifications})
                 :load-fn load-fn)
               (workspace/register-resource-type workspace
                 :ext "type_b"
                 :node-type BNode
                 :read-fn (fn [_read-opts _resource readable] (read-string (slurp readable)))
                 :write-fn pr-str
                 :load-fn load-fn)])
            (workspace/resource-sync! workspace)
            (let [project (test-util/setup-project! workspace)
                  a1 (project/get-resource-node project "/a1.type_a")
                  a2 (project/get-resource-node project "/a2.type_a")
                  b (project/get-resource-node project "/b.type_b")
                  evaluation-context (g/make-evaluation-context)
                  competing-evaluation-context (g/make-evaluation-context)]
              (is (coll/empty? @loaded))
              (is (= [] (g/node-value project :save-data evaluation-context)))
              (is (= [] (g/node-value project :dirty-save-data evaluation-context)))
              (is (coll/empty? @loaded))
              (is (nil? (g/raw-property-value @(:basis-ref evaluation-context) a1 :source-value+disk-sha256)))
              (is (= "a" (g/node-value a1 :value evaluation-context)))
              (is (= (if follow-prerequisites #{"/b.type_b" "/a1.type_a"} #{"/a1.type_a"})
                     (into #{} (map (comp resource/proj-path :resource))
                           (g/node-value project :save-data evaluation-context))))
              (is (= (if follow-prerequisites ["/b.type_b" "/a1.type_a"] ["/a1.type_a"]) @loaded))
              (is (= follow-prerequisites (resource-node/loaded? @(:basis-ref evaluation-context) b)))
              (is (not (resource-node/loaded? @(:basis-ref evaluation-context) a2)))
              (is (not (resource-node/loaded? (g/now) a1)))
              (is (nil? (g/raw-property-value (g/now) a1 :source-value+disk-sha256)))
              (is (= {:b "/b.type_b"} (g/node-value a1 :source-value evaluation-context)))
              (is (= [] (g/node-value project :save-data)))
              (g/materialize-node! (if follow-prerequisites b a1) competing-evaluation-context)
              (is (= (if follow-prerequisites ["/b.type_b" "/a1.type_a"] ["/a1.type_a"]) @loaded))
              (g/update-system-from-evaluation-context! competing-evaluation-context)
              (g/update-system-from-evaluation-context! evaluation-context)
              (is (= (count @loaded) (count (g/node-value project :save-data))))
              (is (resource-node/loaded? (g/now) a1))
              (is (= {:b "/b.type_b"} (g/node-value a1 :source-value)))
              (is (string? (g/node-value a1 :disk-sha256))))))))))

(deftest materialized-disk-state-is-transactional
  ;; Verifies that materialized disk state is isolated during a dry run and
  ;; survives undo, guarding against storing it outside node properties.
  (with-clean-system
    (test-util/with-ui-run-later-rebound
      (let [workspace (workspace/make-workspace (.getAbsolutePath (io/file "test/resources/load_project")) {} {} test-util/localization)]
        (g/transact
          [(placeholder-resource/register-resource-types workspace)
           (workspace/register-resource-type workspace
             :ext "type_a"
             :node-type BNode
             :read-fn (fn [_read-opts _resource readable] (slurp readable))
             :write-fn identity
             :load-fn (fn [_load-opts {:keys [node-id source-value]}]
                        (g/set-property node-id :value source-value)))])
        (workspace/resource-sync! workspace)
        (let [project (test-util/setup-project! workspace)
              node-id (project/get-resource-node project "/a1.type_a")
              resource (resource-node/resource node-id)
              source-value (slurp resource)
              disk-sha256 (resource/resource->sha256-hex resource)
              initial-basis (g/now)]
          (g/reset-undo! :undo/global)
          (let [{:keys [basis]}
                (g/transact {:dry-run true}
                  (g/set-property node-id :value "edited"))]
            (is (= (pair source-value disk-sha256) (g/raw-property-value basis node-id :source-value+disk-sha256)))
            (is (not (resource-node/loaded? node-id)))
            (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
            (is (nil? (g/user-data node-id :source-value)))
            (is (zero? (g/undo-stack-count :undo/global))))

          (g/set-property! node-id :value "edited")
          (is (true? (g/node-value node-id :dirty)))
          (is (nil? (g/raw-property-value initial-basis node-id :source-value+disk-sha256)))
          (is (nil? (g/user-data node-id :source-value)))

          (g/undo! :undo/global)
          (is (= source-value (g/node-value node-id :save-value)))
          (is (= source-value (g/node-value node-id :source-value)))
          (is (= disk-sha256 (g/node-value node-id :disk-sha256)))
          (is (false? (g/node-value node-id :dirty))))))))

;; Verifies that a batch's disk state is initialized before any resource load
;; operation invokes setters, without materializing other nodes.
;; The batch load also preserves undo history.
(deftest loading-initializes-disk-state-before-setters
  (with-clean-system
    (test-util/with-ui-run-later-rebound
      (let [workspace (workspace/make-workspace (.getAbsolutePath (io/file "test/resources/load_project")) {} {} test-util/localization)]
        (g/transact
          [(placeholder-resource/register-resource-types workspace)
           (workspace/register-resource-type workspace
             :ext "type_a"
             :node-type BNode
             :read-fn (fn [_read-opts _resource readable] (slurp readable))
             :write-fn identity
             :load-fn (fn [{:keys [project]} {:keys [node-id source-value]}]
                        [(g/set-property node-id :value source-value)
                         (g/callback-ec
                           (fn [{:keys [basis-ref] :as evaluation-context}]
                             (doseq [proj-path ["/a1.type_a" "/a2.type_a"]]
                               (let [node-id (project/get-resource-node project proj-path evaluation-context)
                                     resource (resource-node/resource @basis-ref node-id)]
                                 (is (= (slurp resource) (g/node-value node-id :source-value evaluation-context)))
                                 (is (= (resource/resource->sha256-hex resource) (g/node-value node-id :disk-sha256 evaluation-context)))))))]))])
        (workspace/resource-sync! workspace)
        (let [project (test-util/setup-project! workspace)

              node-id+resource-pairs
              (mapv (fn [proj-path]
                      (pair
                        (project/get-resource-node project proj-path)
                        (workspace/find-resource workspace proj-path)))
                    ["/a1.type_a" "/a2.type_a"])

              node-load-infos
              (project/read-nodes (g/now) node-id+resource-pairs :force-read true)

              undo-stack-count (g/undo-stack-count :undo/global)]
          (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
          (is (= undo-stack-count (g/undo-stack-count :undo/global)))
          (doseq [[node-id _resource] node-id+resource-pairs]
            (is (false? (g/node-value node-id :dirty))))
          (is (not (resource-node/loaded? (project/get-resource-node project "/b.type_b")))))))))

(deftest loading-preserves-read-errors-in-disk-state
  ;; Verifies that eager loading and materialization retain the read error as
  ;; source-value instead of dropping it because no save-value was read.
  (doseq [materialize [false true]]
    (testing (str "materialize: " materialize)
      (with-clean-system
        (test-util/with-ui-run-later-rebound
          (let [workspace (workspace/make-workspace (.getAbsolutePath (io/file "test/resources/load_project")) {} {} test-util/localization)]
            (g/transact
              [(placeholder-resource/register-resource-types workspace)
               (workspace/register-resource-type workspace
                 :ext "type_a"
                 :node-type BNode
                 :read-fn (fn [_read-opts _resource _readable]
                            (throw (ex-info "Cannot read resource" {})))
                 :write-fn pr-str
                 :load-fn (fn [_load-opts _node-load-info]
                            (is false "A resource with a read error must not be loaded.")))])
            (workspace/resource-sync! workspace)
            (let [project (test-util/setup-project! workspace)
                  node-id (project/get-resource-node project "/a1.type_a")
                  resource (resource-node/resource node-id)]
              (log/without-logging
                (if materialize
                  (g/with-auto-evaluation-context evaluation-context
                    (g/materialize-node! node-id evaluation-context)
                    (is (g/error-value? (g/node-value node-id :source-value evaluation-context)))
                    (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256))))
                  (let [node-load-infos (project/read-nodes (g/now) [(pair node-id resource)] :force-read true)]
                    (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil))))
              (is (resource-node/loaded? node-id))
              (let [read-error
                    (g/raw-property-value (g/now) node-id :source-value+disk-sha256)]
                (is (g/error-value? read-error))
                (is (= read-error
                       (g/node-value node-id :source-value)
                       (g/node-value node-id :disk-sha256)))
                (is (= (assoc read-error :_label :save-data)
                       (g/node-value node-id :save-data)))))))))))
