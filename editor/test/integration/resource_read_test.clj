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

(ns integration.resource-read-test
  (:require [clojure.edn :as edn]
            [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.build :as build]
            [editor.data :as data]
            [editor.defold-project :as project]
            [editor.defold-project-search :as project-search]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.fs :as fs]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-io :as resource-io]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :as test-support :refer [with-clean-system]]
            [util.coll :as coll :refer [pair]]
            [util.fn :as fn])
  (:import [clojure.lang ExceptionInfo]
           [internal.node NodeImpl ShellNode]
           [java.io InputStream]
           [java.util.concurrent CountDownLatch TimeUnit]))

(set! *warn-on-reflection* true)

;; Materialization and shared tracing reuse source data for save outputs, while
;; tentative evaluations and later edits must not publish stale cached values.
(deftest materialization-caches-save-data-test
  (test-util/with-temp-project-content
    {"/cached.atlas" {:images [{:image "/builtins/graphics/particle_blob.png"}]}}
    (let [node-id (test-util/resource-node project "/cached.atlas")
          save-value-endpoint (g/endpoint node-id :save-value)
          save-data-endpoint (g/endpoint node-id :save-data)]
      (g/with-evaluation-context [first-evaluation-context (g/make-evaluation-context)]
        (g/with-evaluation-context [second-evaluation-context (g/make-evaluation-context)]
          (g/materialize-node! node-id first-evaluation-context)
          (g/materialize-node! node-id (g/dry-run-evaluation-context second-evaluation-context))
          (let [source-value
                (g/node-value node-id :source-value first-evaluation-context)]
            (doseq [evaluation-context [first-evaluation-context second-evaluation-context]]
              (is (identical? source-value (g/node-value node-id :save-value evaluation-context)))
              (is (= (resource-node/make-save-data node-id (resource-node/resource @(:basis-ref evaluation-context) node-id) source-value false)
                     (g/node-value node-id :save-data evaluation-context)))))
          (is (not (contains? (g/cache) save-value-endpoint)))
          (is (not (contains? (g/cache) save-data-endpoint)))
          (g/update-system-from-evaluation-context! first-evaluation-context)
          (is (contains? (g/cache) save-value-endpoint))
          (is (contains? (g/cache) save-data-endpoint))
          (g/set-property! node-id :margin 17)
          (g/update-system-from-evaluation-context! second-evaluation-context)
          (is (not (contains? (g/cache) save-value-endpoint)))
          (is (not (contains? (g/cache) save-data-endpoint)))
          (is (= 17 (:margin (g/node-value node-id :save-value))))
          (is (true? (:dirty (g/node-value node-id :save-data)))))))))

;; Sharing a materialization must retain source-derived save entries for every
;; newly replayed prerequisite, even if the producer is discarded.
(deftest shared-materialization-caches-prerequisite-save-data-test
  (doseq [dry-run [false true]]
    (test-util/with-temp-project-content
      {"/template.gui" {:nodes [{:id "box" :type :type-box}]}
       "/nested.gui" {:nodes [{:id "template" :type :type-template :template "/template.gui"}]}
       "/parent.gui" {:nodes [{:id "nested" :type :type-template :template "/nested.gui"}
                              {:id "template" :type :type-template :template "/template.gui"}]}}
      (let [resource-node-ids (mapv #(test-util/resource-node project %) ["/template.gui" "/nested.gui" "/parent.gui"])
            parent-node-id (peek resource-node-ids)]
        (g/with-evaluation-context [producer (g/make-evaluation-context)]
          (g/with-evaluation-context [consumer (g/make-evaluation-context)]
            (g/materialize-node! parent-node-id producer)
            (g/close-evaluation-context! producer)
            (g/materialize-node! parent-node-id (cond-> consumer dry-run g/dry-run-evaluation-context))
            (g/update-system-from-evaluation-context! consumer)
            (doseq [node-id resource-node-ids]
              (let [source-value (g/node-value node-id :source-value)]
                (is (identical? source-value (get (g/cache) (g/endpoint node-id :save-value))))
                (is (= (resource-node/make-save-data node-id (resource-node/resource (g/now) node-id) source-value false)
                       (get (g/cache) (g/endpoint node-id :save-data))))))))))))

;; Reusing a materialization must replay declared defunloaded prerequisites and
;; the parent's save caches, even when the original evaluation is discarded.
(deftest shared-materialization-loads-defunloaded-prerequisites-test
  (doseq [dry-run [false true]]
    (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
      (with-open [_ (test-util/make-directory-deleter project-path)]
        (test-util/write-defunload-patterns! project-path ["/unloaded"])
        (with-clean-system
          (let [workspace (test-util/setup-workspace! project-path)]
            (test-util/write-file-resource! workspace "/unloaded/leaf.gui"
              {:nodes [{:id "box" :type :type-box}]})
            (test-util/write-file-resource! workspace "/unloaded/nested.gui"
              {:nodes [{:id "leaf" :type :type-template :template "/unloaded/leaf.gui"}]})
            (test-util/write-file-resource! workspace "/parent.gui"
              {:nodes [{:id "nested" :type :type-template :template "/unloaded/nested.gui"}]})
            (workspace/resource-sync! workspace)
            (let [project (test-util/setup-project! workspace)
                  proj-paths ["/unloaded/leaf.gui" "/unloaded/nested.gui" "/parent.gui"]
                  node-ids (mapv #(test-util/resource-node project %) proj-paths)
                  parent-node-id (peek node-ids)]
              (binding [project/report-defunload-issues! (fn/make-call-logger)
                        project/node-load-info-tx-data (fn/make-call-logger project/node-load-info-tx-data)]
                (g/with-evaluation-context [producer (g/make-evaluation-context)]
                  (g/with-evaluation-context [consumer (g/make-evaluation-context)]
                    (g/materialize-node! parent-node-id producer)
                    (g/close-evaluation-context! producer)
                    (g/materialize-node! parent-node-id (cond-> consumer dry-run g/dry-run-evaluation-context))
                    (doseq [node-id node-ids]
                      (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
                      (is (not (resource-node/loaded? node-id)))
                      (is (resource-node/loaded? @(:basis-ref consumer) node-id))
                      (is (not (g/defective? @(:basis-ref consumer) node-id))))
                    (g/update-system-from-evaluation-context! consumer)
                    (doseq [node-id node-ids]
                      (is (resource-node/loaded? node-id)))
                    (doseq [node-id (pop node-ids)]
                      (is (not (g/connected? (g/now) node-id :save-data project :save-data))))
                    (let [source-value
                          (g/node-value parent-node-id :source-value)]
                      (is (identical? source-value (get (g/cache) (g/endpoint parent-node-id :save-value))))
                      (is (= (resource-node/make-save-data parent-node-id (resource-node/resource parent-node-id) source-value false)
                             (get (g/cache) (g/endpoint parent-node-id :save-data)))))))
                (is (= proj-paths
                       (mapv (comp resource/proj-path :resource first)
                             (fn/call-logger-calls project/node-load-info-tx-data))))
                (let [report-calls (fn/call-logger-calls project/report-defunload-issues!)]
                  (is (= 3 (count report-calls)))
                  (is (= (set (pop proj-paths))
                         (coll/into-> report-calls #{}
                           (mapcat #(nth % 2))))))))))))))

;; A parent's migration must invalidate prerequisite source entries during
;; shared replay, while unrelated prerequisite entries remain cached.
(deftest shared-materialization-invalidates-migrated-prerequisite-save-data-test
  (doseq [prerequisite-proj-path [nil "/scaled.label" "/parent.go"]]
    (test-util/with-temp-project-content
      {"/scaled.label" {:font "/builtins/fonts/default.font"
                        :material "/builtins/fonts/label.material"
                        :size [128.0 32.0 0.0 0.0]
                        :text "Scaled"
                        :scale [2.0 3.0 4.0 0.0]}
       "/plain.label" {:font "/builtins/fonts/default.font"
                       :material "/builtins/fonts/label.material"
                       :size [128.0 32.0 0.0 0.0]
                       :text "Plain"}
       "/parent.go" {:components [{:id "scaled" :component "/scaled.label"}
                                  {:id "plain" :component "/plain.label"}]}
       "/root.collection" {:name "root"
                           :instances [{:id "parent" :prototype "/parent.go"}]}}
      (let [scaled-label-node-id (test-util/resource-node project "/scaled.label")
            plain-label-node-id (test-util/resource-node project "/plain.label")
            parent-node-id (test-util/resource-node project "/parent.go")
            root-node-id (test-util/resource-node project "/root.collection")]
        (g/with-evaluation-context [producer (g/make-evaluation-context)]
          (g/with-evaluation-context [consumer (g/make-evaluation-context)]
            (g/materialize-node! root-node-id producer)
            (g/close-evaluation-context! producer)
            (when prerequisite-proj-path
              (g/materialize-node! (test-util/resource-node project prerequisite-proj-path) consumer)
              (is (= (= "/scaled.label" prerequisite-proj-path)
                     (contains? @(:local-atom consumer) (g/endpoint scaled-label-node-id :save-value)))))
            (g/materialize-node! root-node-id consumer)
            (g/update-system-from-evaluation-context! consumer)
            (doseq [node-id [scaled-label-node-id parent-node-id]
                    label [:save-value :save-data]]
              (is (not (contains? (g/cache) (g/endpoint node-id label)))))
            (doseq [node-id [plain-label-node-id root-node-id]
                    label [:save-value :save-data]]
              (is (contains? (g/cache) (g/endpoint node-id label))))
            (is (not (contains? (g/node-value scaled-label-node-id :save-value) :scale)))
            (is (= [2.0 3.0 4.0]
                   (get-in (g/node-value parent-node-id :save-value) [:components 0 :scale])))
            (doseq [node-id [scaled-label-node-id parent-node-id]]
              (is (true? (:dirty (g/node-value node-id :save-data)))))))))))

;; Project settings must be initialized before loading dependent resources so
;; their freshly cached source values survive the first build's loading pass.
(deftest build-load-preserves-cached-save-data-test
  (test-util/with-temp-project-content
    {"/game.project" [{:path ["bootstrap" "main_collection"] :value "/main.collection"}]
     "/main.collection" {:name "main"
                         :instances [{:id "gui" :prototype "/gui.go"}]}
     "/gui.go" {:components [{:id "gui" :component "/test.gui"}]}
     "/texture.atlas" {:images [{:image "/builtins/graphics/particle_blob.png"}]}
     "/template.gui" {:textures [{:name "texture" :texture "/texture.atlas"}]
                      :nodes [{:id "box" :type :type-box :texture "texture/particle_blob"}]}
     "/test.gui" {:nodes [{:id "template" :type :type-template :template "/template.gui"}]}}
    (let [proj-path->node-id (g/node-value project :nodes-by-resource-path)]
      (is (not (resource-node/loaded? (proj-path->node-id "/game.project"))))
      (build/load-build-resources! project ["/game.project"] progress/null-render-progress! fn/constantly-false)
      (doseq [proj-path ["/main.collection" "/gui.go" "/template.gui" "/test.gui"]
              label [:save-value :save-data]]
        (is (contains? (g/cache) (g/endpoint (proj-path->node-id proj-path) label)) (str [proj-path label]))))))

(g/defnode NodesByResourcePathProbe
  (inherits resource/ResourceNode)
  (property reads g/Any :non-materializing)
  (output node-id+resource g/Any :non-materializing :unjammable
          (g/fnk [_node-id resource reads]
            (swap! reads inc)
            (pair _node-id resource))))

;; Loading the second atlas should reuse :nodes-by-resource-path even though
;; each atlas resolves the missing image path to a separate resource object.
(deftest build-load-reuses-nodes-by-resource-path-test
  (let [image-proj-paths ["/builtins/graphics/particle_blob.png" "/missing.png"]
        atlas {:images (mapv (fn [proj-path]
                               {:image proj-path})
                             image-proj-paths)}]
    (test-util/with-temp-project-content {"/first.atlas" atlas "/second.atlas" atlas}
      (build/load-build-resources! project ["/first.atlas"] progress/null-render-progress! fn/constantly-false)
      (let [reads (atom 0)
            probe (g/make-node! NodesByResourcePathProbe
                    :resource (workspace/file-resource workspace "/probe")
                    :reads reads)]
        (g/transact
          (g/connect probe :node-id+resource project :node-id+resources))
        (let [proj-path->node-id (g/node-value project :nodes-by-resource-path)
              atlas-node (proj-path->node-id "/second.atlas")
              initial-reads @reads]
          (is (= probe (proj-path->node-id "/probe")))
          (is (g/node-id? (proj-path->node-id "/missing.png")))
          (is (pos? initial-reads))
          (build/load-build-resources! project ["/second.atlas"] progress/null-render-progress! fn/constantly-false)
          (is (resource-node/loaded? atlas-node))
          (is (= image-proj-paths (mapv :image (:images (g/node-value atlas-node :save-value)))))
          (is (= initial-reads @reads)))))))

;; Build dependency tracing can create nodes for missing resources. Its caller
;; must see and commit the updated resource lookup map, not the pre-trace cache.
(deftest build-tracing-updates-resource-lookup-cache-test
  (with-clean-system
    (let [workspace (test-util/setup-workspace! "test/resources/empty_project")
          project (test-util/setup-project! workspace)
          evaluation-context (g/make-evaluation-context)
          initial-resource-nodes (g/node-value project :nodes-by-resource-path evaluation-context)]
      (build/node-build-targets (initial-resource-nodes "/game.project")
                                (build/make-node-id->resource-path project evaluation-context)
                                progress/null-render-progress!
                                fn/constantly-false
                                evaluation-context)
      (let [basis @(:basis-ref evaluation-context)
            expected-resource-nodes
            (coll/into-> (g/inputs basis project :node-id+resources) {}
              (map (fn [{:keys [source-id]}]
                     (pair (resource/proj-path (resource-node/resource basis source-id)) source-id))))]
        (is (< (count initial-resource-nodes) (count expected-resource-nodes)))
        (is (= expected-resource-nodes (g/node-value project :nodes-by-resource-path evaluation-context)))
        (doseq [[proj-path node-id] expected-resource-nodes
                :when (not (contains? initial-resource-nodes proj-path))]
          (is (= node-id (project/get-resource-node project (resource-node/resource basis node-id) evaluation-context))))
        (g/update-system-from-evaluation-context! evaluation-context)
        (is (= expected-resource-nodes (g/node-value project :nodes-by-resource-path)))))))

;; Embedded collision objects in game objects and collections must connect to
;; the project and invalidate its cached collision groups when materialized.
(deftest embedded-resource-connections-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              prototype-desc (fn prototype-desc [group]
                               {:embedded-components
                                [{:id "collision"
                                  :type "collisionobject"
                                  :data {:type :collision-object-type-static
                                         :mass 0.0
                                         :friction 0.1
                                         :restitution 0.5
                                         :group group}}]})]
          (test-util/write-file-resource! workspace "/embedded.go"
            (prototype-desc "embedded"))
          (test-util/write-file-resource! workspace "/nested.collection"
            {:name "nested"
             :embedded-instances [{:id "go" :data (prototype-desc "nested")}]})
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                initial-groups (g/node-value project :collision-groups)]
            (is (coll/not-any? initial-groups ["embedded" "nested"]))
            (doseq [[proj-path expected-groups]
                    [["/embedded.go" #{"embedded"}]
                     ["/nested.collection" #{"embedded" "nested"}]]]
              (let [owner (test-util/resource-node project proj-path)]
                (is (not (g/error? (g/node-value owner :save-value))))
                (is (= (into initial-groups expected-groups)
                       (g/node-value project :collision-groups)))))
            (let [connections (filterv #(= :group (:source-label %))
                                       (g/inputs (g/now) project :collision-groups))]
              (is (= 2 (count connections)))
              (doseq [{:keys [source-id]} connections]
                (g/set-property! source-id :group "changed"))
              (is (= (conj initial-groups "changed")
                     (g/node-value project :collision-groups))))))))))

(defn- read-node-load-infos-without-graph-queries [read-opts resources]
  (let [resource-count (count resources)
        node-ids (g/take-node-ids resource-count)
        node-id+resource-pairs (mapv pair node-ids resources)]
    (test-util/with-graph-queries-blocked :disallow-unsafe-basis
      (project/read-node-load-infos read-opts node-id+resource-pairs resource-count progress/null-render-progress!))))

(deftest embedded-readers-use-resource-type-snapshot-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/set-non-editable-directories! project-path ["/non-editable"])
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              prototype-desc {:embedded-components
                              [{:id "gui"
                                :type "gui"
                                :data {:script "nested.gui_script"
                                       :nodes [{:id "box" :type :type-box}]}}
                               {:id "light"
                                :type "point_light"
                                :data {:data {"intensity" 2.0}}}]}
              cases [["go" prototype-desc [:embedded-components]]
                     ["collection"
                      {:name "test" :embedded-instances [{:id "go" :data prototype-desc}]}
                      [:embedded-instances 0 :data :embedded-components]]]]
          (doseq [directory ["editable" "non-editable"]
                  [ext save-value] cases]
            (test-util/write-file-resource! workspace (str "/" directory "/test." ext) save-value))
          (workspace/resource-sync! workspace)
          (let [basis (g/now)
                read-opts (workspace/make-read-opts basis workspace)
                proj-path->resource (:proj-path->resource read-opts)]
            (doseq [directory ["editable" "non-editable"]
                    :let [resources (mapv #(proj-path->resource (str "/" directory "/test." (first %))) cases)
                          node-load-infos (read-node-load-infos-without-graph-queries read-opts resources)]
                    [[ext _ data-path] node-load-info] (mapv pair cases node-load-infos)]
              (testing (str directory "/test." ext)
                (let [{:keys [dependency-classifications dependency-error read-error source-value]}
                      node-load-info

                      components (get-in source-value data-path)]
                  (is (= nil read-error dependency-error))
                  (is (= :type-box (get-in components [0 :data :nodes 0 :type])))
                  (is (= 2.0 (get-in components [1 :data :data "intensity"])))
                  (is (= #{:dependency}
                         (get dependency-classifications (str "/" directory "/nested.gui_script"))))
                  (is (= #{:editor-dependency}
                         (get dependency-classifications "/builtins/fonts/default.font"))))))))))))

;; Both the shell and the batch reader must retain all classifications when
;; fixed editor dependencies overlap with collection and component references.
(deftest overlapping-dependency-classifications-test
  (test-util/with-temp-project-content
    {}
    (g/transact
      (workspace/register-resource-type workspace
        :ext "classified"
        :tags #{:component}
        :potential-dependencies {:editor-prerequisite #{"go"}}
        :node-type resource-node/ResourceNode
        :stateless? false
        :read-fn (fn read-fn [_read-opts _resource input]
                   (edn/read-string (slurp input)))
        :write-fn pr-str
        :editor-dependencies ["/nested/target.go" "/nested/other.go"]
        :dependencies-fn
        (fn dependencies-fn [{:keys [resolve-proj-path-fn]} owner-resource {:keys [path]}]
          {(resolve-proj-path-fn owner-resource path) #{:editor-prerequisite}})))
    (test-util/write-file-resource! workspace "/nested/container.collection"
      {:name "container"
       :instances [{:id "target" :prototype "/nested/target.go"}]
       :embedded-instances [{:id "embedded"
                             :data {:embedded-components [{:id "component"
                                                           :type "classified"
                                                           :data {:path "other.go"}}]}}]})
    (workspace/resource-sync! workspace)
    (let [node-id
          (test-util/resource-node project "/nested/container.collection")

          resource (resource-node/resource node-id)
          read-opts (workspace/make-read-opts (g/now) workspace)

          node-load-info
          (project/read-node-load-info read-opts node-id resource)

          expected
          {"/nested/target.go" #{:dependency :editor-dependency :editor-prerequisite}
           "/nested/other.go" #{:editor-dependency :editor-prerequisite}}]
      (is (= expected (:dependency-classifications node-load-info)))
      (is (= expected (g/node-value node-id :dependency-classifications)))
      (is (g/shell-node? (g/node-by-id node-id)))
      (g/with-auto-evaluation-context evaluation-context
        (doseq [selected-classifications [#{:editor-prerequisite}
                                          #{:dependency :editor-dependency}
                                          dependency-classifications/all]]
          (let [proj-paths
                (resource-node/referenced-proj-paths selected-classifications node-id resource evaluation-context)]
            (is (= {"/nested/target.go" 1 "/nested/other.go" 1}
                   (frequencies proj-paths)))))))))

;; Registered templates produce truthy source-value entries without graph
;; queries, as required by disk-state initialization.
(deftest templates-read-without-graph-queries-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/set-non-editable-directories! project-path ["/non-editable"])
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              basis (g/now)

              {:keys [editable->type-ext->resource-type template-resource-fn]}
              (workspace/make-read-opts basis workspace)

              proj-paths
              (coll/into-> editable->type-ext->resource-type []
                (coll/mapcat
                  (fn [[editable resource-types]]
                    (let [directory (if editable "/editable/" "/non-editable/")]
                      (coll/into-> resource-types :eduction
                        (filter (comp :read-fn val))
                        (keep (fn [[ext resource-type]]
                                (when-let [template (template-resource-fn resource-type false)]
                                  (let [proj-path
                                        (str directory "template." ext)

                                        file
                                        (io/file project-path (subs proj-path 1))]
                                    (with-open [^InputStream input-stream (io/input-stream template)]
                                      (test-support/write-until-new-mtime file (.readAllBytes input-stream)))
                                    proj-path)))))))))]
          (workspace/resource-sync! workspace)
          (let [basis (g/now)

                {:keys [proj-path->resource] :as read-opts}
                (workspace/make-read-opts basis workspace)

                resources (mapv proj-path->resource proj-paths)

                node-load-infos
                (read-node-load-infos-without-graph-queries read-opts resources)]
            (is (= (count proj-paths) (count node-load-infos)))
            (doseq [[proj-path node-load-info] (mapv pair proj-paths node-load-infos)]
              (testing proj-path
                (is (= nil
                       (:read-error node-load-info)
                       (:dependency-error node-load-info)))
                (is (:source-value node-load-info))
                (is (string? (:disk-sha256 node-load-info)))))))))))

(deftest data-default-template-read-without-graph-queries-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              template-file (io/file project-path "extension.graphfree")
              user-template-file (io/file project-path "templates/default.graphfree")
              source-file (io/file project-path "source.graphfree")]
          (g/transact
            (data/register-data-resource-type workspace
              :ext "graphfree"
              :stateless? false
              :node-type resource-node/ResourceNode
              :template "/extension.graphfree"
              :dependencies-fn
              (fn dependencies-fn [{:keys [resolve-proj-path-fn]} owner-resource source-value]
                (let [path (get-in source-value [:data "dependency"])]
                  {(resolve-proj-path-fn owner-resource path) #{:dependency}}))))
          (let [resource-type (workspace/get-resource-type workspace "graphfree")
                write-fn (:write-fn resource-type)
                default-data {"default" "extension" "kept" true "dependency" "dependency.graphfree"}]
            (test-support/write-until-new-mtime template-file (write-fn {:data default-data}))
            (test-support/write-until-new-mtime user-template-file (write-fn {:data {"default" "user"}}))
            (test-support/write-until-new-mtime source-file (write-fn {:data {"value" "read"}}))
            (workspace/resource-sync! workspace)
            (let [basis (g/now)
                  read-opts (workspace/make-read-opts basis workspace)
                  template-resource-fn (:template-resource-fn read-opts)
                  resources [((:proj-path->resource read-opts) "/source.graphfree")]]
              (test-util/with-graph-queries-blocked :disallow-unsafe-basis
                (is (= "/templates/default.graphfree"
                       (resource/proj-path (template-resource-fn resource-type true))))
                (is (= "/extension.graphfree"
                       (resource/proj-path (template-resource-fn resource-type false)))))
              (let [node-load-info (first (read-node-load-infos-without-graph-queries read-opts resources))]
                (is (= {:data (assoc default-data "value" "read")} (:source-value node-load-info)))
                (is (= {"/dependency.graphfree" #{:dependency}} (:dependency-classifications node-load-info))))
              (test-support/write-until-new-mtime template-file "invalid template")
              (test-support/write-until-new-mtime source-file "")
              (let [node-load-info (first (read-node-load-infos-without-graph-queries read-opts resources))]
                (is (= {:data default-data} (:source-value node-load-info)))
                (is (= {"/dependency.graphfree" #{:dependency}} (:dependency-classifications node-load-info)))))))))))

(g/defnode PrerequisiteResource
  (inherits resource-node/ResourceNode)
  (property value g/Int (default 0))
  (output result g/Int :cached (g/fnk [value] value)))

(defn- test-dependencies-fn [_read-opts _resource {:keys [dependencies editor-prerequisites fail]}]
  (when fail
    (throw (ex-info "Failed to discover dependencies." {})))
  (-> {}
      (dependency-classifications/add :dependency dependencies)
      (dependency-classifications/add :editor-prerequisite editor-prerequisites)))

(defn- call-with-prerequisite-project [contents dependencies-fn test-fn]
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              load-fn-calls (atom [])]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "prereq"
              :potential-dependencies {:dependency #{"prereq"}
                                       :editor-prerequisite #{"prereq"}}
              :node-type PrerequisiteResource
              :textual? true
              :auto-connect-save-data? false
              :read-fn (fn read-fn [_read-opts _resource input]
                         (edn/read-string (slurp input)))
              :write-fn pr-str
              :dependencies-fn dependencies-fn
              :load-fn (fn load-fn [_load-opts {:keys [node-id resource source-value]}]
                         (swap! load-fn-calls conj (resource/proj-path resource))
                         (g/set-property node-id :value (:value source-value 1)))))
          (doseq [[proj-path source-value] contents]
            (test-util/write-file-resource! workspace proj-path source-value))
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)]
            (test-fn project workspace load-fn-calls)))))))

;; Prerequisites must materialize before their consumer. Reload dependencies
;; only order nodes already selected for loading, while shells and their own
;; prerequisites remain unloaded.
(deftest reload-distinguishes-prerequisites-and-dependencies-test
  (doseq [dependency-materialized [false true]
          dependency-changed [false true]]
    (testing (str "dependency materialized: " dependency-materialized
                  ", changed: " dependency-changed)
      (call-with-prerequisite-project
        {"/a-consumer.prereq" {:value 1
                               :dependencies ["/z-dependency.prereq"]
                               :editor-prerequisites ["/initial.prereq"]}
         "/initial.prereq" {:value 2}
         "/replacement.prereq" {:value 3 :editor-prerequisites ["/replacement-leaf.prereq"]}
         "/replacement-leaf.prereq" {:value 4}
         "/shell.prereq" {:value 5 :editor-prerequisites ["/shell-prerequisite.prereq"]}
         "/shell-prerequisite.prereq" {:value 6}
         "/z-dependency.prereq" {:value 7}}
        test-dependencies-fn
        (fn check-reload [project workspace load-fn-calls]
          (let [old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path)]
            (is (= 1 (g/node-value (old-node-ids-by-proj-path "/a-consumer.prereq") :result)))
            (is (= ["/initial.prereq" "/a-consumer.prereq"] @load-fn-calls))
            (doseq [proj-path ["/z-dependency.prereq" "/replacement.prereq" "/replacement-leaf.prereq"
                               "/shell.prereq" "/shell-prerequisite.prereq"]]
              (is (instance? ShellNode (g/node-by-id (g/now) (old-node-ids-by-proj-path proj-path)))))
            (when dependency-materialized
              (is (= 7 (g/node-value (old-node-ids-by-proj-path "/z-dependency.prereq") :result))))

            (test-util/write-file-resource! workspace "/a-consumer.prereq"
              {:value 11
               :dependencies ["/z-dependency.prereq"]
               :editor-prerequisites ["/replacement.prereq"]})
            (test-util/write-file-resource! workspace "/shell.prereq"
              {:value 15 :editor-prerequisites ["/shell-prerequisite.prereq"]})
            (when dependency-changed
              (test-util/write-file-resource! workspace "/z-dependency.prereq" {:value 17}))
            (reset! load-fn-calls [])
            (workspace/resource-sync! workspace)

            (let [node-ids-by-proj-path (g/node-value project :nodes-by-resource-path)
                  dependency-node-id (node-ids-by-proj-path "/z-dependency.prereq")

                  prerequisite-load-order
                  ["/replacement-leaf.prereq" "/replacement.prereq" "/a-consumer.prereq"]

                  expected-loaded-proj-paths
                  (cond-> (set prerequisite-load-order)
                    (and dependency-materialized dependency-changed)
                    (conj "/z-dependency.prereq"))]
              (is (= expected-loaded-proj-paths (set @load-fn-calls)))
              (is (= (count expected-loaded-proj-paths) (count @load-fn-calls)))
              (is (= prerequisite-load-order (filterv (set prerequisite-load-order) @load-fn-calls)))
              (when (and dependency-materialized dependency-changed)
                (is (= ["/z-dependency.prereq" "/a-consumer.prereq"]
                       (filterv #{"/z-dependency.prereq" "/a-consumer.prereq"} @load-fn-calls))))
              (is (= dependency-changed
                     (not= (old-node-ids-by-proj-path "/z-dependency.prereq") dependency-node-id)))
              (is (= dependency-materialized (resource-node/loaded? dependency-node-id)))
              (is (= (not dependency-materialized)
                     (instance? ShellNode (g/node-by-id (g/now) dependency-node-id))))
              (doseq [proj-path ["/a-consumer.prereq" "/shell.prereq"]]
                (is (not= (old-node-ids-by-proj-path proj-path) (node-ids-by-proj-path proj-path))))
              (doseq [proj-path ["/shell.prereq" "/shell-prerequisite.prereq"]]
                (let [node-id (node-ids-by-proj-path proj-path)]
                  (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
                  (is (not (resource-node/loaded? node-id)))))
              (is (= 11 (g/node-value (node-ids-by-proj-path "/a-consumer.prereq") :result))))))))))

;; When a file disappears before resource-sync, both outputs return the
;; file-not-found error and the shell records the failed attempt.
(deftest missing-file-shell-read-test
  (test-util/with-temp-project-content
    {"/missing.atlas" {}}
    (let [node-id (test-util/resource-node project "/missing.atlas")]
      (io/delete-file (test-util/file workspace "/missing.atlas"))
      (let [error (g/node-value node-id :source-value)]
        (is (resource-io/file-not-found-error? error))
        (is (= error (g/node-value node-id :disk-sha256)))
        (is (= error (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
        (is (g/shell-node? (g/node-by-id node-id)))))))

;; A changed consumer reads its prerequisite at the destination of a move in
;; the same resource-sync. A loaded prerequisite can reuse its earlier load.
(deftest reload-with-renamed-prerequisite-test
  (doseq [previously-loaded [false true]]
    (call-with-prerequisite-project
      {"/consumer.prereq" {:value 1}
       "/before.prereq" {:value 42}}
      test-dependencies-fn
      (fn check-reload [project workspace load-fn-calls]
        (let [prerequisite (test-util/resource-node project "/before.prereq")
              source (test-util/file workspace "/before.prereq")
              target (test-util/file workspace "/after.prereq")]
          (is (= 1 (g/node-value (test-util/resource-node project "/consumer.prereq") :result)))
          (when previously-loaded
            (is (= 42 (g/node-value prerequisite :result))))
          (reset! load-fn-calls [])
          (fs/move-file! source target)
          (test-util/write-file-resource! workspace "/consumer.prereq"
            {:value 2 :editor-prerequisites ["/after.prereq"]})
          (workspace/resource-sync! workspace [[source target]])
          (is (= (if previously-loaded
                   ["/consumer.prereq"]
                   ["/after.prereq" "/consumer.prereq"])
                 @load-fn-calls))
          (is (= prerequisite (test-util/resource-node project "/after.prereq")))
          (is (= 2 (g/node-value (test-util/resource-node project "/consumer.prereq") :result)))
          (is (= 42 (g/node-value prerequisite :result))))))))

;; Cancelling a build load keeps completed dependencies in the system. Retrying
;; loads the remaining shells once across shared, cyclic and missing references.
(deftest cancel-and-resume-build-load-test
  (call-with-prerequisite-project
    {"/root.prereq" {:dependencies ["/left.prereq" "/right.prereq" "/missing.prereq"]
                     :editor-prerequisites ["/prerequisite.prereq"]}
     "/left.prereq" {:dependencies ["/shared.prereq"]}
     "/right.prereq" {:dependencies ["/shared.prereq"]}
     "/shared.prereq" {:dependencies ["/root.prereq"]}
     "/prerequisite.prereq" {}
     "/unrelated.prereq" {}}
    test-dependencies-fn
    (fn check-build-load [project _workspace load-fn-calls]
      (let [proj-path->node-id (g/node-value project :nodes-by-resource-path)
            reports (atom [])
            render-load-progress! #(swap! reports conj %)]
        (is (thrown-with-msg?
              ExceptionInfo #"Build cancelled"
              (build/load-build-resources! project ["/root.prereq"] render-load-progress!
                                           #(pos? (count @load-fn-calls)))))
        (is (= ["/shared.prereq"] @load-fn-calls))
        (is (resource-node/loaded? (proj-path->node-id "/shared.prereq")))
        (is (not (resource-node/loaded? (proj-path->node-id "/left.prereq"))))
        (is (= progress/done (peek @reports)))

        (reset! reports [])
        (build/load-build-resources! project ["/root.prereq"] render-load-progress! fn/constantly-false)
        (let [load-progress (filterv #(pos? (:size %)) (pop @reports))
              expected-proj-paths ["/left.prereq" "/right.prereq" "/prerequisite.prereq" "/root.prereq"]]
          (is (= (mapv #(localization/message "progress.loading-resource" {"resource" %})
                       expected-proj-paths)
                 (mapv progress/message
                       (subvec load-progress 0 (count expected-proj-paths)))))
          (is (= (into ["/shared.prereq"] expected-proj-paths) @load-fn-calls)))
        (is (not (resource-node/loaded? (proj-path->node-id "/unrelated.prereq"))))
        (is (= progress/done (peek @reports)))))))

;; A shell read leaves the node unmaterialized. Once the same evaluation
;; context materializes it, the nil save-value supersedes the retained source.
(deftest evaluate-or-read-save-value-test
  (call-with-prerequisite-project
    {"/value.prereq" {:value 42}}
    test-dependencies-fn
    (fn check-save-value [project _workspace _load-fn-calls]
      (g/with-auto-evaluation-context evaluation-context
        (let [{:keys [basis-ref]} evaluation-context

              node-id
              (project/get-resource-node project "/value.prereq" evaluation-context)]
          (is (= {:value 42} (resource-io/evaluate-or-read-save-value! node-id evaluation-context)))
          (is (= {:value 42}
                 (resource-io/evaluate-or-read-save-value! node-id (g/dry-run-evaluation-context evaluation-context))))
          (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
          (is (= 42 (g/node-value node-id :result evaluation-context)))
          (is (= {:value 42} (g/node-value node-id :source-value evaluation-context)))
          (is (nil? (resource-io/evaluate-or-read-save-value! node-id evaluation-context))))))))

;; Select only direct referencers, then load their own editor prerequisites
;; recursively even when the query only selects ordinary dependencies.
(deftest materialize-resource-referencers-test
  (call-with-prerequisite-project
    {"/target.prereq" {}
     "/direct.prereq" {:dependencies ["/target.prereq" "/other.prereq"]
                       :editor-prerequisites ["/middle.prereq"]}
     "/middle.prereq" {:editor-prerequisites ["/leaf.prereq"]}
     "/leaf.prereq" {}
     "/other.prereq" {}
     "/indirect.prereq" {:dependencies ["/direct.prereq"]}
     "/unselected.prereq" {:editor-prerequisites ["/target.prereq"]}
     "/broken.prereq" {:fail true}}
    test-dependencies-fn
    (fn check-direct-referencers [project workspace load-fn-calls]
      (let [target (test-util/resource workspace "/target.prereq")]
        (g/with-auto-evaluation-context evaluation-context
          (resource-node/materialize-resource-referencers!
            #{} project [target] evaluation-context)
          (resource-node/materialize-resource-referencers!
            #{:dependency} project [] evaluation-context)
          (is (= [] @load-fn-calls))
          (resource-node/materialize-resource-referencers!
            #{:dependency} project [target] evaluation-context))
        (is (= ["/leaf.prereq" "/middle.prereq" "/direct.prereq"] @load-fn-calls))))))

;; Apply the selection at every step. Only a selection that includes both
;; dependencies and prerequisites can follow the entire mixed chain, including
;; the cycle back to the dependency.
(deftest materialize-transitive-resource-referencers-test
  (call-with-prerequisite-project
    {"/target.prereq" {:value 42}
     "/direct.prereq" {:editor-prerequisites ["/target.prereq"]}
     "/transitive.prereq" {:editor-prerequisites ["/direct.prereq"]}
     "/dependency-only.prereq" {:dependencies ["/target.prereq" "/mixed-chain.prereq"]}
     "/mixed-chain.prereq" {:editor-prerequisites ["/dependency-only.prereq"]}
     "/unrelated.prereq" {:value 1}
     "/broken.prereq" {:fail true}}
    test-dependencies-fn
    (fn check-materialized-referencers [project _workspace load-fn-calls]
      (let [target-resource
            (resource-node/resource (test-util/resource-node project "/target.prereq"))

            materialize-referencers!
            (fn materialize-referencers! [selected-classifications]
              (g/with-auto-evaluation-context evaluation-context
                (resource-node/materialize-transitive-resource-referencers!
                  selected-classifications project [target-resource] evaluation-context)))]
        (materialize-referencers! #{})
        (is (= [] @load-fn-calls))
        (materialize-referencers! #{:editor-prerequisite})
        (is (= ["/target.prereq" "/direct.prereq" "/transitive.prereq"] @load-fn-calls))
        (doseq [proj-path ["/dependency-only.prereq" "/mixed-chain.prereq" "/unrelated.prereq" "/broken.prereq"]]
          (is (not (resource-node/loaded? (test-util/resource-node project proj-path)))))
        (materialize-referencers! #{:editor-prerequisite})
        (is (= ["/target.prereq" "/direct.prereq" "/transitive.prereq"] @load-fn-calls))
        (materialize-referencers! #{:dependency})
        (is (= ["/target.prereq" "/direct.prereq" "/transitive.prereq" "/dependency-only.prereq"]
               @load-fn-calls))
        (materialize-referencers! dependency-classifications/all)
        (is (= ["/target.prereq" "/direct.prereq" "/transitive.prereq" "/dependency-only.prereq" "/mixed-chain.prereq"]
               @load-fn-calls))))))

(g/defnode CachedReadResource
  (inherits resource-node/ResourceNode)
  (property value g/Any)
  (output save-value g/Any (g/fnk [value] value)))

(g/defnode ResourceWithDependencyClassifications
  (inherits CachedReadResource)
  (output dependency-classifications g/Any :cached :non-materializing
          (g/fnk [non-materializing-save-value] non-materializing-save-value)))

;; A collection with an embedded game object can reference the script directly.
;; A collection referencing a separate game object stays a shell, and unrelated
;; file types remain unread even if they can report other prerequisites.
(deftest prerequisite-referencer-filter-test
  (test-util/with-temp-project-content
    {"/target.script" ""
     "/referencer.go" {:components [{:id "script" :component "/target.script"}]}
     "/container.collection" {:name "container"
                              :instances [{:id "go" :prototype "/referencer.go"}]}
     "/embedded.collection" {:name "embedded"
                             :embedded-instances [{:id "go"
                                                   :data {:components [{:id "script" :component "/target.script"}]}}]}
     "/unused.script" "return {}"
     "/unused.atlas" {}
     "/unused.font" {:font "/unused.fnt" :material "/unused.material"}}
    (let [target (test-util/resource workspace "/target.script")]
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-resource-referencers!
          #{:editor-prerequisite} project [target] evaluation-context))
      (doseq [proj-path ["/target.script" "/referencer.go" "/embedded.collection"]]
        (is (resource-node/loaded? (test-util/resource-node project proj-path)) proj-path))
      (is (not (resource-node/loaded? (test-util/resource-node project "/container.collection"))))
      (doseq [proj-path ["/unused.script" "/unused.atlas" "/unused.font"]]
        (let [node-id (test-util/resource-node project proj-path)]
          (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256))
              proj-path))))))

;; Prerequisite scans for sprites and GUIs skip game objects and collections
;; while preserving GUI templates and ordinary component dependencies.
(deftest non-overridable-component-referencers-test
  (test-util/with-temp-project-content
    {"/target.sprite" {:default-animation "idle"}
     "/template.gui" {:nodes [{:id "box" :type :type-box}]}
     "/parent.gui" {:nodes [{:id "template" :type :type-template :template "/template.gui"}]}
     "/referencer.go" {:components [{:id "sprite" :component "/target.sprite"}
                                    {:id "gui" :component "/parent.gui"}]}
     "/container.collection" {:name "container"
                              :instances [{:id "go" :prototype "/referencer.go"}]}}
    (let [sprite (test-util/resource workspace "/target.sprite")
          template (test-util/resource workspace "/template.gui")
          containers ["/referencer.go" "/container.collection"]]
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-resource-referencers!
          #{:editor-prerequisite} project [sprite template] evaluation-context))
      (is (resource-node/loaded? (test-util/resource-node project "/parent.gui")))
      (doseq [proj-path containers]
        (let [node-id (test-util/resource-node project proj-path)]
          (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256))
              proj-path)))
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-resource-referencers!
          #{:dependency} project [sprite] evaluation-context))
      (is (resource-node/loaded? (test-util/resource-node project "/referencer.go")))
      (is (not (resource-node/loaded? (test-util/resource-node project "/container.collection")))))))

;; Later plugin registrations must update resource kinds, component exts and
;; embedded references. Follow mixed classifications across different types
;; without reading types with no declarations.
(deftest potential-dependencies-test
  (test-util/with-temp-project-content {}
    (let [reads (atom #{})

          register-type
          (fn register-type [ext options]
            (workspace/register-resource-type workspace
              (merge
                {:ext ext
                 :node-type CachedReadResource
                 :read-fn (fn read-fn [_read-opts resource input]
                            (swap! reads conj (resource/proj-path resource))
                            (edn/read-string (slurp input)))
                 :write-fn pr-str
                 :load-fn (fn load-fn [_load-opts {:keys [node-id source-value]}]
                            (g/set-property node-id :value source-value))}
                options)))

          potential-dependencies
          (fn potential-dependencies []
            (g/valid-node-value workspace :potential-dependencies-by-ext))]
      (g/transact
        [(register-type "newatlas" {})
         (register-type "unused" {:tags #{:overridable-properties}
                                  :dependencies-fn (constantly {})})
         (register-type "consumer"
                        {:node-type ResourceWithDependencyClassifications
                         :potential-dependencies {:dependency #{:atlas "literal"}}})])
      (is (not (contains? (get-in (potential-dependencies) ["consumer" :dependency]) "newatlas")))
      (g/transact
        [(workspace/register-resource-kind-extension workspace :atlas "newatlas")
         (register-type "overridable" {:tags #{:component :overridable-properties}})
         (register-type "component"
                        {:tags #{:component}
                         :editor-dependencies ["/direct.consumer"]
                         :potential-dependencies {:editor-prerequisite #{"custom"}}})])
      (let [by-ext (potential-dependencies)
            {:keys [dependency editor-prerequisite]} (by-ext "go")]
        (is (= {} (by-ext "unused")))
        (is (= #{"literal" "atlas" "tilesource" "newatlas"}
               (get-in by-ext ["consumer" :dependency])))
        (is (= #{"consumer"} (get-in by-ext ["component" :editor-dependency])))
        (is (contains? dependency "component"))
        (is (contains? dependency "overridable"))
        (is (not (contains? dependency "unused")))
        (is (contains? editor-prerequisite "overridable"))
        (is (not (contains? editor-prerequisite "component")))
        (is (not (contains? editor-prerequisite "unused")))
        ;; Referenced labels can migrate their legacy scale to the game object.
        (is (contains? editor-prerequisite "label"))
        (is (contains? (get-in by-ext ["collection" :editor-prerequisite]) "custom")))
      (test-util/write-file-resource! workspace "/target.newatlas" {})
      (test-util/write-file-resource! workspace "/direct.consumer"
        {"/target.newatlas" #{:dependency}})
      (test-util/write-file-resource! workspace "/indirect.component" {})
      (test-util/write-file-resource! workspace "/unrelated.unused" {})
      (workspace/resource-sync! workspace)
      (let [target (test-util/resource workspace "/target.newatlas")
            indirect (test-util/resource-node project "/indirect.component")]
        (g/with-auto-evaluation-context evaluation-context
          (resource-node/materialize-transitive-resource-referencers!
            #{:dependency} project [target] evaluation-context))
        (is (= #{"/direct.consumer"} @reads))
        (is (not (resource-node/loaded? indirect)))
        (g/with-auto-evaluation-context evaluation-context
          (resource-node/materialize-resource-referencers!
            #{:dependency :editor-dependency} project [target] evaluation-context))
        (is (= #{"/direct.consumer"} @reads))
        (is (not (resource-node/loaded? indirect)))
        (g/with-auto-evaluation-context evaluation-context
          (resource-node/materialize-transitive-resource-referencers!
            #{:dependency :editor-dependency} project [target] evaluation-context))
        (is (= #{"/direct.consumer" "/indirect.component"} @reads))
        (is (resource-node/loaded? indirect))))))

;; Nodes can define their own dependency classifications without a callback.
;; A cold materialization uses that output and shares the read with the loader.
(deftest custom-dependency-classifications-test
  (let [project-path
        (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)

              dependency-classifications
              {"/dependency.custompaths" #{:editor-dependency}
               "/prerequisite.custompaths" #{:editor-prerequisite}}

              reads (atom [])
              loads (atom [])]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "custompaths"
              :potential-dependencies {:editor-dependency #{"custompaths"}
                                       :editor-prerequisite #{"custompaths"}}
              :node-type ResourceWithDependencyClassifications
              :read-fn (fn read-fn [_read-opts resource input]
                         (swap! reads conj (resource/proj-path resource))
                         (edn/read-string (slurp input)))
              :write-fn pr-str
              :load-fn (fn load-fn [_load-opts {:keys [node-id resource source-value]}]
                         (swap! loads conj (resource/proj-path resource))
                         (g/set-property node-id :value source-value))))
          (doseq [[proj-path value] {"/cold.custompaths" dependency-classifications
                                     "/prerequisite.custompaths" {}
                                     "/dependency.custompaths" {}}]
            (test-util/write-file-resource! workspace proj-path value))
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                node-id (test-util/resource-node project "/cold.custompaths")
                resource (resource-node/resource node-id)]
            (g/materialize-node! node-id)
            (is (= ["/cold.custompaths" "/prerequisite.custompaths"] @reads))
            (is (= ["/prerequisite.custompaths" "/cold.custompaths"] @loads))
            (is (g/shell-node? (g/node-by-id (test-util/resource-node project "/dependency.custompaths"))))
            (g/with-auto-evaluation-context evaluation-context
              (let [referenced-proj-paths
                    (fn referenced-proj-paths [selected-classifications]
                      (into #{}
                            (resource-node/referenced-proj-paths
                              selected-classifications node-id resource evaluation-context)))]
                (is (= #{} (referenced-proj-paths #{})))
                (is (= #{"/prerequisite.custompaths"}
                       (referenced-proj-paths #{:editor-prerequisite})))
                (is (= #{"/dependency.custompaths"}
                       (referenced-proj-paths #{:editor-dependency})))
                (is (= #{"/dependency.custompaths" "/prerequisite.custompaths"}
                       (referenced-proj-paths dependency-classifications/all)))))))))))

;; Initializing a proxy's properties and connections must keep the dependency
;; scan cached. Its loaded state and the project's save data really change,
;; and editing the proxy must still invalidate the scan.
(deftest materialization-preserves-dependency-classifications-test
  (test-util/with-temp-project-content
    {"/level.collectionproxy" {:collection "/a.collection" :exclude true}
     "/a.collection" {:name "a"}
     "/b.collection" {:name "b"}}
    (let [node-id (test-util/resource-node project "/level.collectionproxy")
          classifications (g/node-value node-id :dependency-classifications)
          counters (g/invalidate-counters)]
      (is (= {"/a.collection" #{:dependency}} classifications))
      (is (false? (g/node-value node-id :loaded)))
      (is (g/shell-node? (g/node-by-id node-id)))
      (g/materialize-node! node-id)
      (is (true? (g/node-value node-id :loaded)))
      (is (identical? classifications (get (g/cache) (g/endpoint node-id :dependency-classifications))))
      (let [invalidated? (g/endpoint-invalidated-pred counters)]
        (is (not (invalidated? (g/endpoint node-id :exclude))))
        (is (invalidated? (g/endpoint node-id :loaded)))
        (is (invalidated? (g/endpoint project :save-data))))
      (g/set-property! node-id :collection (workspace/find-resource workspace "/b.collection"))
      (is (= {"/b.collection" #{:dependency}}
             (g/node-value node-id :dependency-classifications))))))

;; Unrelated file changes preserve the combined cache. Editing the source
;; discovers its new references using the current workspace snapshot.
(deftest cached-dependency-classifications-test
  (let [project-path
        (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              calls (atom [])]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "pathcache"
              :node-type CachedReadResource
              :read-fn (fn read-fn [_read-opts _resource input]
                         (edn/read-string (slurp input)))
              :write-fn pr-str
              :dependencies-fn
              (fn dependencies-fn [{:keys [existing-proj-path-fn]} _resource proj-paths]
                (swap! calls conj proj-paths)
                (coll/into-> proj-paths {}
                  (keep existing-proj-path-fn)
                  (coll/pair-map-by identity (constantly #{:dependency :editor-prerequisite}))))
              :load-fn (fn load-fn [_load-opts {:keys [node-id source-value]}]
                         (g/set-property node-id :value source-value))))
          (test-util/write-file-resource! workspace "/refs.pathcache" ["/optional.txt"])
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                node-id (test-util/resource-node project "/refs.pathcache")]
            (dotimes [_ 2]
              (is (= {} (g/node-value node-id :dependency-classifications))))
            (is (= [["/optional.txt"]] @calls))
            (is (g/shell-node? (g/node-by-id node-id)))

            (test-util/write-file-resource! workspace "/unrelated.txt" "")
            (workspace/resource-sync! workspace)
            (is (= {} (g/node-value node-id :dependency-classifications)))
            (is (= [["/optional.txt"]] @calls))
            (is (g/shell-node? (g/node-by-id node-id)))

            (io/delete-file (test-util/file workspace "/unrelated.txt"))
            (workspace/resource-sync! workspace)
            (is (= {} (g/node-value node-id :dependency-classifications)))
            (is (= [["/optional.txt"]] @calls))

            (let [calls-before-load @calls]
              (g/materialize-node! node-id)
              (is (= calls-before-load @calls)))
            (test-util/write-file-resource! workspace "/new-target.txt" "")
            (workspace/resource-sync! workspace)
            (g/set-property! node-id :value ["/new-target.txt"])
            (is (= {"/new-target.txt" #{:dependency :editor-prerequisite}}
                   (g/node-value node-id :dependency-classifications)))))))))

;; Bulk reads reuse cached source-value and disk-sha256 for requested shells and
;; recursive prerequisites, but replacement node IDs must read changed files.
(deftest bulk-reads-reuse-cached-shell-reads-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              reads (atom {})

              contents
              {"/requested.bulkcache" {:editor-prerequisites ["/prerequisite.bulkcache"]}
               "/prerequisite.bulkcache" {}
               "/unread.bulkcache" false
               "/changed.bulkcache" {:value "before"}}]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "bulkcache"
              :node-type CachedReadResource
              :textual? true
              :auto-connect-save-data? false
              :read-fn (fn read-fn [_read-opts resource input]
                         (swap! reads update (resource/proj-path resource) (fnil inc 0))
                         (edn/read-string (slurp input)))
              :write-fn pr-str
              :search-fn resource-node/default-ddf-resource-search-fn
              :dependencies-fn
              (fn dependencies-fn [_read-opts _resource source-value]
                (dependency-classifications/add
                  {}
                  :editor-prerequisite
                  (:editor-prerequisites source-value)))
              :load-fn (fn load-fn [_load-opts {:keys [node-id source-value]}]
                         (g/set-property node-id :value source-value))))
          (doseq [[proj-path source-value] contents]
            (test-util/write-file-resource! workspace proj-path source-value))
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)]
            (doseq [proj-path ["/requested.bulkcache" "/prerequisite.bulkcache" "/changed.bulkcache"]]
              (let [node-id (test-util/resource-node project proj-path)
                    resource (resource-node/resource node-id)]
                (g/with-auto-evaluation-context evaluation-context
                  (is (= (contents proj-path)
                         (project-search/search-value node-id resource evaluation-context))))))
            (g/let-ec [{:keys [basis-ref]} evaluation-context
                       nodes-by-resource-path (g/node-value project :nodes-by-resource-path evaluation-context)
                       node-id+resource-pairs (mapv (fn [proj-path]
                                                      (let [node-id (nodes-by-resource-path proj-path)]
                                                        (pair node-id (resource-node/resource @basis-ref node-id))))
                                                    ["/requested.bulkcache" "/unread.bulkcache"])
                       node-load-infos (project/read-nodes @basis-ref node-id+resource-pairs
                                         :old-node-ids-by-proj-path nodes-by-resource-path)]
              (is (= (dissoc contents "/changed.bulkcache")
                     (coll/into-> node-load-infos {}
                       (map (fn [{:keys [resource source-value]}]
                              (pair (resource/proj-path resource) source-value))))))
              (doseq [{:keys [node-id resource disk-sha256] :as node-load-info} node-load-infos]
                (is (not (contains? node-load-info :read-error)))
                (is (not (contains? node-load-info :dependency-error)))
                (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
                (is (= (resource/resource->sha256-hex resource) disk-sha256))
                (is (= 1 (@reads (resource/proj-path resource)))))
              (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
              (doseq [{:keys [node-id source-value disk-sha256]} node-load-infos]
                (is (= (pair source-value disk-sha256)
                       (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
                (is (= source-value (g/node-value node-id :save-value)))))
            (let [node-id (test-util/resource-node project "/changed.bulkcache")]
              (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
              (test-util/write-file-resource! workspace "/changed.bulkcache" {:value "after"})
              (workspace/resource-sync! workspace)
              (let [replacement-node-id (test-util/resource-node project "/changed.bulkcache")]
                (is (not= node-id replacement-node-id))
                (is (= {:value "after"} (g/node-value replacement-node-id :save-value)))
                (is (= 2 (@reads "/changed.bulkcache")))))))))))

;; Reading either disk output initializes the shell's disk state.
;; Materialization reuses the result even for a nil source value or read error.
(deftest shell-disk-state-outputs-test
  (doseq [editable [false true]]
    (testing (str "editable: " editable)
      (let [project-path
            (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (when-not editable
            (test-util/set-non-editable-directories! project-path ["/resources"]))
          (with-clean-system
            (let [workspace (test-util/setup-workspace! project-path)
                  reads (atom {})
                  valid-proj-path "/resources/valid.diskstate"
                  nil-proj-path "/resources/nil.diskstate"
                  broken-proj-path "/resources/broken.diskstate"]
              (g/transact
                (workspace/register-resource-type workspace
                  :ext "diskstate"
                  :editable editable
                  :node-type CachedReadResource
                  :auto-connect-save-data? false
                  :read-fn (fn read-fn [_read-opts resource input]
                             (swap! reads update (resource/proj-path resource) (fnil inc 0))
                             (edn/read-string (slurp input)))
                  :write-fn pr-str
                  :load-fn (fn load-fn [_load-opts {:keys [node-id source-value] :as node-load-info}]
                             (is (contains? node-load-info :source-value))
                             (g/set-property node-id :value source-value))))
              (test-util/write-file-resource! workspace valid-proj-path {:value "needle"})
              (test-util/write-file-resource! workspace nil-proj-path nil)
              (test-util/write-file-resource! workspace broken-proj-path "{")
              (workspace/resource-sync! workspace)
              (let [project (test-util/setup-project! workspace)]
                (is (= {} @reads))
                (let [node-id (test-util/resource-node project valid-proj-path)]
                  (is (nil? (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
                  (is (= (resource/resource->sha256-hex (resource-node/resource node-id))
                         (g/node-value node-id :disk-sha256)))
                  (is (= {:value "needle"} (g/node-value node-id :source-value)))
                  (is (g/shell-node? (g/node-by-id node-id)))
                  (is (= {:value "needle"} (g/node-value node-id :save-value)))
                  (is (= (when editable {:value "needle"}) (g/node-value node-id :source-value)))
                  (is (= 1 (@reads valid-proj-path))))
                (testing "A reader returning nil still has a reusable disk digest"
                  (let [node-id (test-util/resource-node project nil-proj-path)]
                    (is (nil? (g/node-value node-id :source-value)))
                    (is (= 1 (@reads nil-proj-path)))
                    (is (g/shell-node? (g/node-by-id node-id)))
                    (g/materialize-node! node-id)
                    (is (nil? (g/node-value node-id :source-value)))
                    (is (= (resource/resource->sha256-hex (resource-node/resource node-id))
                           (g/node-value node-id :disk-sha256)))
                    (is (= 1 (@reads nil-proj-path)))))
                (testing "A cached read failure is reused until resource-sync picks up a repair"
                  (let [node-id
                        (test-util/resource-node project broken-proj-path)

                        read-error
                        (log/without-logging (g/node-value node-id :disk-sha256))]
                    (is (g/error-value? read-error))
                    (is (= read-error (g/node-value node-id :source-value)))
                    (g/materialize-node! node-id)
                    (is (= read-error (g/raw-property-value (g/now) node-id :source-value+disk-sha256)))
                    (is (= 1 (@reads broken-proj-path)))
                    (test-util/write-file-resource! workspace broken-proj-path {:value "repaired"})
                    (workspace/resource-sync! workspace)
                    (let [repaired-node-id
                          (test-util/resource-node project broken-proj-path)]
                      (is (not= node-id repaired-node-id))
                      (is (= {:value "repaired"} (g/node-value repaired-node-id :save-value)))
                      (is (= 2 (@reads broken-proj-path))))))))))))))

(g/defnode FailingLoadResource
  (inherits CachedReadResource)
  (input children g/Any :array :cascade-delete)
  (property fail-loading g/Bool
            (set (fn fail-loading [_evaluation-context _self _old-value value]
                   (when value
                     (throw (ex-info "Failed while applying load steps." {})))))))

;; A failing load setter must leave a defective NodeImpl without partial
;; properties, child nodes or connections. Failed non-editable resources retain
;; source-value for fallback search. Successful loads clear it.
;; Both bulk and individual loads reuse the ShellNode's cached read.
(deftest applying-load-steps-failure-test
  (doseq [bulk [false true]]
    (testing (str "bulk: " bulk)
      (let [project-path
            (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (test-util/set-non-editable-directories! project-path ["/resources"])
          (with-clean-system
            (let [workspace (test-util/setup-workspace! project-path)
                  source-value {:value "cached source-value"}
                  reads (atom 0)
                  load-calls (atom 0)
                  partial-child (atom nil)]
              (g/transact
                (workspace/register-resource-type workspace
                  :ext "loadfailure"
                  :editable false
                  :node-type FailingLoadResource
                  :auto-connect-save-data? false
                  :read-fn (fn read-fn [_read-opts _resource input]
                             (swap! reads inc)
                             (edn/read-string (slurp input)))
                  :write-fn pr-str
                  :load-fn
                  (fn load-fn [_load-opts {:keys [node-id]}]
                    (swap! load-calls inc)
                    (g/make-nodes [child CachedReadResource]
                      (g/set-property node-id :value :partial)
                      (g/connect child :save-value node-id :children)
                      (g/callback-ec
                        (fn observe-partial-load [evaluation-context]
                          (let [basis @(:basis-ref evaluation-context)]
                            (is (= source-value (g/node-value node-id :source-value evaluation-context)))
                            (is (= :partial (g/node-value node-id :value evaluation-context)))
                            (is (some? (g/node-by-id basis child)))
                            (is (= child
                                   (g/node-feeding-into
                                     basis node-id :children)))
                            (reset! partial-child child))))
                      (g/set-property node-id :fail-loading true)))))
              (test-util/write-file-resource!
                workspace "/resources/broken.loadfailure" source-value)
              (workspace/resource-sync! workspace)
              (let [project (test-util/setup-project! workspace)
                    node-id (test-util/resource-node project "/resources/broken.loadfailure")
                    resource (resource-node/resource node-id)
                    disk-sha256 (resource/resource->sha256-hex resource)
                    check-failed-load
                    (fn check-failed-load [basis]
                      (is (instance? NodeImpl (g/node-by-id basis node-id)))
                      (is (g/defective? basis node-id))
                      (is (resource-node/loaded? basis node-id))
                      (is (= [source-value disk-sha256]
                             (g/raw-property-value basis node-id :source-value+disk-sha256)))
                      (is (nil? (g/raw-property-value basis node-id :value)))
                      (is (nil? (g/raw-property-value
                                  basis node-id :fail-loading)))
                      (is (coll/empty? (g/inputs basis node-id :children)))
                      (is (some? @partial-child))
                      (is (nil? (g/node-by-id basis @partial-child))))]
                ;; Prerequisite discovery caches the read without loading it.
                (g/with-auto-evaluation-context evaluation-context
                  (resource-node/materialize-resource-referencers!
                    #{:editor-prerequisite} project [resource] evaluation-context))
                (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
                (is (= source-value (g/node-value node-id :source-value)))
                (is (= disk-sha256 (g/node-value node-id :disk-sha256)))
                (is (= 1 @reads))
                (is (zero? @load-calls))
                (log/without-logging
                  (if bulk
                    (let [node-load-infos
                          (project/read-nodes (g/now) [(pair node-id resource)]
                            :force-read true)]
                      (project/load-nodes! project nil node-load-infos nil
                                           progress/null-render-progress!
                                           nil nil))
                    (g/with-auto-evaluation-context evaluation-context
                      (g/materialize-node! node-id evaluation-context)
                      (check-failed-load @(:basis-ref evaluation-context))
                      (is (instance? ShellNode
                                     (g/node-by-id (g/now) node-id))))))
                (check-failed-load (g/now))
                (let [error (g/node-value node-id :save-value)]
                  (is (g/error-value? error))
                  (is (= "Failed while applying load steps."
                         (:cause (Throwable->map
                                   (get-in error [:user-data :exception]))))))
                (is (= source-value (g/node-value node-id :source-value)))
                (is (= 1 @load-calls))
                (g/with-auto-evaluation-context evaluation-context
                  (is (= source-value
                         (project-search/search-value node-id resource evaluation-context))))
                (is (= 1 @reads))))))))))

;; Scans retain successful reads, including empty collections, on shells for
;; later scans and materialization. Reloads must discard stale data.
(deftest prerequisite-scans-cache-shell-reads-test
  (doseq [editable [false true]]
    (testing (str "editable: " editable)
      (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (when-not editable
            (test-util/set-non-editable-directories! project-path ["/resources"]))
          (with-clean-system
            (let [workspace (test-util/setup-workspace! project-path)
                  reads (atom {})
                  load-infos (atom {})
                  contents {"/resources/target.readcache" {:value 1}
                            "/resources/referencer.readcache" {:editor-prerequisites ["/resources/target.readcache"]}
                            "/resources/unrelated.readcache" {:dependencies ["/resources/target.readcache"]}
                            "/resources/changed.readcache" {:value 1}
                            "/resources/empty-map.readcache" {}
                            "/resources/empty-vector.readcache" []
                            "/resources/read-error.readcache" {:read-error true}
                            "/resources/prerequisite-error.readcache" {:prerequisite-error true}
                            "/resources/missing.readcache" {:editor-prerequisites ["/resources/absent.readcache"]}}]
              (g/transact
                (workspace/register-resource-type workspace
                  :ext "readcache"
                  :potential-dependencies {:dependency #{"readcache"}
                                           :editor-prerequisite #{"readcache"}}
                  :editable editable
                  :node-type CachedReadResource
                  :auto-connect-save-data? false
                  :read-fn (fn read-fn [_read-opts resource input]
                             (swap! reads update (resource/proj-path resource) (fnil inc 0))
                             (let [source-value (edn/read-string (slurp input))]
                               (if-not (:read-error source-value)
                                 source-value
                                 (throw (ex-info "Failed to read resource." {})))))
                  :write-fn pr-str

                  :dependencies-fn
                  (fn dependencies-fn [_read-opts _resource source-value]
                    (when (:prerequisite-error source-value)
                      (throw (ex-info "Failed to discover dependencies." {})))
                    (-> {}
                        (dependency-classifications/add
                          :dependency
                          (:dependencies source-value))
                        (dependency-classifications/add
                          :editor-prerequisite
                          (:editor-prerequisites source-value))))

                  :load-fn (fn load-fn [_load-opts {:keys [node-id resource source-value] :as node-load-info}]
                             (swap! load-infos assoc (resource/proj-path resource) node-load-info)
                             (g/set-property node-id :value source-value))))
              (doseq [[proj-path source-value] contents]
                (test-util/write-file-resource! workspace proj-path source-value))
              (workspace/resource-sync! workspace)
              (let [project (test-util/setup-project! workspace)
                    target-resource (test-util/resource workspace "/resources/target.readcache")]
                (is (= {} @reads))
                (dotimes [_ 2]
                  (log/without-logging
                    (g/with-auto-evaluation-context evaluation-context
                      (resource-node/materialize-resource-referencers!
                        #{:editor-prerequisite} project [target-resource] evaluation-context)))
                  (is (= #{"/resources/target.readcache" "/resources/referencer.readcache"}
                         (into #{} (coll/keys @load-infos))))
                  (doseq [[proj-path source-value] contents]
                    (testing proj-path
                      (let [node-id (test-util/resource-node project proj-path)
                            node (g/node-by-id (g/now) node-id)]
                        (is (= 1 (@reads proj-path)))
                        (when-not (contains? @load-infos proj-path)
                          (is (not (resource-node/loaded? node-id)))
                          (if (:read-error source-value)
                            (is (g/error-value? (:source-value+disk-sha256 node)))
                            (is (= [source-value (resource/resource->sha256-hex (resource-node/resource node-id))]
                                   (:source-value+disk-sha256 node)))))))))
                (testing "Timestamp changes preserve the shell and its cached read"
                  (let [node-id (test-util/resource-node project "/resources/unrelated.readcache")]
                    (test-support/touch-until-new-mtime (io/as-file (resource-node/resource node-id)))
                    (workspace/resource-sync! workspace)
                    (is (= node-id (test-util/resource-node project "/resources/unrelated.readcache")))
                    (is (not (resource-node/loaded? node-id)))
                    (is (= 1 (@reads "/resources/unrelated.readcache")))))
                (testing "Materialization reconstructs load info from the cached disk state"
                  (doseq [[proj-path source-value] contents
                          :when (and (not (:read-error source-value))
                                     (not= "/resources/changed.readcache" proj-path))]
                    (let [node-id (test-util/resource-node project proj-path)
                          blocked (or (:prerequisite-error source-value)
                                      (= "/resources/missing.readcache" proj-path))]
                      (if blocked
                        (is (g/error-value? (g/node-value node-id :save-value)))
                        (do
                          (is (= source-value (g/node-value node-id :save-value)))
                          (is (= source-value (:source-value (@load-infos proj-path))))
                          (is (= (case proj-path
                                   "/resources/referencer.readcache" {"/resources/target.readcache" #{:editor-prerequisite}}
                                   "/resources/unrelated.readcache" {"/resources/target.readcache" #{:dependency}}
                                   {})
                                 (:dependency-classifications (@load-infos proj-path))))))
                      (is (= (when (or editable blocked) source-value)
                             (g/node-value node-id :source-value)))
                      (is (= 1 (@reads proj-path))))))
                (testing "Changed content replaces the cached source-value"
                  (let [node-id (test-util/resource-node project "/resources/changed.readcache")]
                    (is (not (resource-node/loaded? node-id)))
                    (test-util/write-file-resource! workspace "/resources/changed.readcache" {:value 2})
                    (workspace/resource-sync! workspace)
                    (is (not= node-id (test-util/resource-node project "/resources/changed.readcache")))
                    (is (= {:value 2} (g/node-value (test-util/resource-node project "/resources/changed.readcache") :save-value)))
                    (is (= 2 (@reads "/resources/changed.readcache")))))))))))))

;; Transitive discovery uses the current prerequisites of loaded resources,
;; so unsaved reference edits determine which containers are discovered.
(deftest materialize-resource-referencers-uses-live-references-test
  (test-util/with-temp-project-content
    {"/original.script" []
     "/replacement.script" []
     "/referencer.go" {:components [{:id "script" :component "/original.script"}]}
     "/container.collection" {:name "container"
                              :instances [{:id "referencer" :prototype "/referencer.go"}]}}
    (let [component-node-id (test-util/resource-outline-node-id project "/referencer.go" "script")
          container-node-id (test-util/resource-node project "/container.collection")
          original-resource (test-util/resource workspace "/original.script")
          replacement-resource (test-util/resource workspace "/replacement.script")]
      (test-util/prop! component-node-id :path {:resource replacement-resource :overrides []})
      (is (not (resource-node/loaded? container-node-id)))
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-transitive-resource-referencers!
          #{:editor-prerequisite} project [original-resource] evaluation-context))
      (is (not (resource-node/loaded? container-node-id)))
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-resource-referencers!
          #{:editor-prerequisite} project [replacement-resource] evaluation-context))
      (is (not (resource-node/loaded? container-node-id)))
      (g/with-auto-evaluation-context evaluation-context
        (resource-node/materialize-transitive-resource-referencers!
          #{:editor-prerequisite} project [replacement-resource] evaluation-context))
      (is (resource-node/loaded? container-node-id)))))

;; A trailing slash must neither hide valid dependencies nor allow an existing
;; prototype to satisfy the broken reference during a batch read.
(deftest malformed-prototype-reference-test
  (test-util/with-temp-project-content
    {"/levels/main.collection" {:name "main"
                                :instances [{:id "broken" :prototype "/levels/player.go/"}
                                            {:id "player" :prototype "player.go"}]}
     "/levels/player.go" {}}
    (let [basis (g/now)
          read-opts (workspace/make-read-opts basis workspace)
          node-id (test-util/resource-node project "/levels/main.collection")
          resource (resource-node/resource basis node-id)

          expected
          {"/levels/player.go/" #{:dependency :editor-prerequisite}
           "/levels/player.go" #{:dependency :editor-prerequisite}}

          node-load-info
          (project/read-node-load-info read-opts node-id resource)]
      (is (= expected (:dependency-classifications node-load-info)))
      (is (= expected (g/node-value node-id :dependency-classifications)))
      (let [node-load-infos
            (project/read-nodes basis [(pair node-id resource)]
              :old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path))

            by-node-id (coll/pair-map-by :node-id identity node-load-infos)
            player-node-id (test-util/resource-node project "/levels/player.go")

            error-data
            (get-in (by-node-id node-id) [:dependency-error :user-data])

            exception-data (ex-data (:exception error-data))]
        (is (= {} (:dependency-classifications (by-node-id player-node-id))))
        (is (= :prerequisite-failed (:ex-type exception-data)))
        (is (= "/levels/player.go/" (:prerequisite-proj-path exception-data)))
        (is (= expected (:dependency-classifications error-data)))))))

;; Reject malformed scanner results, including legacy vectors and the retired
;; prerequisite classification. A malformed reference that only affects load
;; order must still allow loading.
(deftest invalid-dependency-classifications-test
  (let [invalid
        {"/legacy.prereq" {:result ["/target.prereq"]}
         "/legacy-classification.prereq" {:result {"/target.prereq" #{:prerequisite}}}
         "/relative.prereq" {:result {"target.prereq" #{:dependency}}}
         "/empty.prereq" {:dependencies [""]}
         "/non-string.prereq" {:dependencies [42]}
         "/non-set.prereq" {:result {"/target.prereq" [:dependency]}}
         "/empty-set.prereq" {:result {"/target.prereq" #{}}}
         "/unknown.prereq" {:result {"/target.prereq" #{:unknown}}}}]
    (call-with-prerequisite-project
      (assoc invalid "/valid.prereq" {:dependencies ["/objects/" "/target.prereq"]
                                      :value 42})
      (fn dependencies-fn [read-opts resource source-value]
        (or (:result source-value)
            (test-dependencies-fn read-opts resource source-value)))
      (fn check-invalid-classifications [project _workspace load-fn-calls]
        (doseq [[proj-path _] invalid]
          (testing proj-path
            (let [node-id (test-util/resource-node project proj-path)
                  error (g/node-value node-id :dependency-classifications)]
              (is (g/error-value? error))
              (is (instance? IllegalArgumentException (get-in error [:user-data :exception])))
              (is (g/error-value? (g/node-value node-id :result))))))
        (let [node-id (test-util/resource-node project "/valid.prereq")]
          (is (= {"/objects/" #{:dependency} "/target.prereq" #{:dependency}}
                 (g/node-value node-id :dependency-classifications)))
          (is (= 42 (g/node-value node-id :result))))
        (is (= ["/valid.prereq"] @load-fn-calls))))))

;; Validate each scanner's result before fixed editor dependencies or an
;; enclosing game object can hide a nil result or an empty classification set.
(deftest invalid-merged-dependency-classifications-test
  (test-util/with-temp-project-content {}
    (doseq [[ext editor-dependencies] [["fixed" ["/fixed.go"]] ["embedded" nil]]]
      (g/transact
        (workspace/register-resource-type workspace
          :ext ext
          :node-type resource-node/ResourceNode
          :stateless? false
          :read-fn (fn read-fn [_read-opts _resource input]
                     (edn/read-string (slurp input)))
          :write-fn pr-str
          :editor-dependencies editor-dependencies
          :dependencies-fn (fn dependencies-fn [_read-opts _resource source-value]
                             (:result source-value)))))
    (test-util/write-file-resource! workspace "/bad.fixed" {})
    (test-util/write-file-resource! workspace "/empty-set.fixed" {:result {"/fixed.go" #{}}})
    (test-util/write-file-resource! workspace "/bad.go"
      {:embedded-components [{:id "broken" :type "embedded" :data {}}]})
    (test-util/write-file-resource! workspace "/good.go" {})
    (workspace/resource-sync! workspace)
    (let [read-opts (workspace/make-read-opts (g/now) workspace)

          resources
          (mapv (:proj-path->resource read-opts) ["/bad.fixed" "/empty-set.fixed" "/bad.go" "/good.go"])

          [fixed empty-set embedded good]
          (read-node-load-infos-without-graph-queries read-opts resources)

          exception-keys [:dependency-error :user-data :exception]]
      (is (instance? IllegalArgumentException (get-in fixed exception-keys)))
      (is (instance? IllegalArgumentException (get-in empty-set exception-keys)))
      (is (instance? IllegalArgumentException (ex-cause (get-in embedded exception-keys))))
      (is (= {} (:dependency-classifications good))))))

;; Prerequisite discovery failures must prevent both the resource and its
;; dependents from loading.
(deftest prerequisite-read-failure-blocks-dependent-load-operation-test
  (call-with-prerequisite-project
    {"/broken.prereq" {:fail true}
     "/dependent.prereq" {:editor-prerequisites ["/broken.prereq"]}
     "/independent.prereq" {:value 42}}
    test-dependencies-fn
    (fn [project workspace load-fn-calls]
      (let [broken (test-util/resource-node project "/broken.prereq")
            dependent (test-util/resource-node project "/dependent.prereq")
            independent (test-util/resource-node project "/independent.prereq")]
        (is (g/error-value? (g/node-value dependent :result)))
        (is (= {:fail true} (g/node-value broken :source-value)))
        (is (= {:editor-prerequisites ["/broken.prereq"]} (g/node-value dependent :source-value)))
        (is (= [] @load-fn-calls))
        (let [basis (g/now)
              read-opts (workspace/make-read-opts basis workspace)
              resource (resource-node/resource basis broken)
              node-load-info (project/read-node-load-info read-opts broken resource)]
          (is (g/error-value? (:dependency-error node-load-info)))
          (is (nil? (:read-error node-load-info)))
          (is (= {:fail true} (:source-value node-load-info)))
          (is (= (resource/resource->sha256-hex resource) (:disk-sha256 node-load-info)))
          (is (not (contains? node-load-info :dependency-classifications))))
        (is (= 42 (g/node-value independent :result)))
        (is (= ["/independent.prereq"] @load-fn-calls))))))

;; Successful reads retain their hashes so timestamp-only changes keep blocked
;; nodes.
(deftest blocked-resource-unchanged-content-retains-node-test
  (call-with-prerequisite-project
    {"/broken.prereq" {:fail true}
     "/dependent.prereq" {:editor-prerequisites ["/broken.prereq"]}}
    test-dependencies-fn
    (fn [project workspace load-fn-calls]
      (is (g/error-value? (g/node-value (test-util/resource-node project "/dependent.prereq") :result)))
      (doseq [proj-path ["/dependent.prereq" "/broken.prereq"]]
        (let [node-id (test-util/resource-node project proj-path)
              resource (resource-node/resource node-id)]
          (is (= (resource/resource->sha256-hex resource) (g/node-value node-id :disk-sha256)))
          (test-support/touch-until-new-mtime (io/as-file resource))
          (workspace/resource-sync! workspace)
          (is (= node-id (test-util/resource-node project proj-path)))
          (is (g/error-value? (g/node-value node-id :result)))))
      (is (= [] @load-fn-calls)))))

;; Resource cycles become read errors with paths, including when different
;; threads own the promises.
(deftest cyclic-resource-prerequisites-test
  (doseq [concurrent [false true]]
    (let [entered (when concurrent (CountDownLatch. 2))]
      (call-with-prerequisite-project
        {"/a.prereq" {:editor-prerequisites ["/b.prereq"]}
         "/b.prereq" {:editor-prerequisites ["/a.prereq"]}}
        (fn dependencies-fn [read-opts resource source-value]
          (when entered
            (.countDown ^CountDownLatch entered)
            (when-not (.await ^CountDownLatch entered 10 TimeUnit/SECONDS)
              (throw (ex-info "Timed out starting prerequisite reads." {}))))
          (test-dependencies-fn read-opts resource source-value))
        (fn [project _workspace load-fn-calls]
          (let [node-ids (mapv #(test-util/resource-node project %) ["/a.prereq" "/b.prereq"])
                evaluation-contexts (mapv (fn [_] (g/make-evaluation-context)) node-ids)
                results (when concurrent
                          (mapv (fn [node-id evaluation-context]
                                  (future (g/node-value node-id :result evaluation-context)))
                                node-ids
                                evaluation-contexts))]
            (try
              (doseq [[index node-id] (map-indexed vector node-ids)]
                (is (g/error-value? (if concurrent
                                      (deref (results index) 10000 ::timeout)
                                      (g/node-value node-id :result (evaluation-contexts index))))))
              (doseq [evaluation-context evaluation-contexts]
                (g/update-system-from-evaluation-context! evaluation-context))
              (is (= [] @load-fn-calls))
              (doseq [[node-id prerequisite] (mapv vector node-ids ["/b.prereq" "/a.prereq"])]
                (is (= {:editor-prerequisites [prerequisite]} (g/node-value node-id :source-value))))
              (let [exceptions (mapv #(get-in (g/node-value % :result) [:user-data :exception]) node-ids)
                    cycle-exception (coll/first-where #(= :prerequisite-cycle (:ex-type (ex-data %))) exceptions)]
                (is (some? cycle-exception))
                (is (re-find #"/a.prereq" (ex-message cycle-exception)))
                (is (re-find #"/b.prereq" (ex-message cycle-exception))))
              (finally
                (doseq [result results]
                  (future-cancel result))))))))))

;; Embedded prerequisite discovery failures must reach the owner instead of
;; becoming warnings.
(deftest embedded-prerequisite-read-failure-blocks-load-operation-test
  (call-with-prerequisite-project
    {"/embedded.go" {:embedded-components [{:id "broken" :type "prereq" :data {:fail true}}]}}
    test-dependencies-fn
    (fn [project _workspace load-fn-calls]
      (let [node-id (test-util/resource-node project "/embedded.go")
            save-value (g/node-value node-id :save-value)
            source-value (g/node-value node-id :source-value)]
        (is (= "broken" (get-in source-value [:embedded-components 0 :id])))
        (is (g/error-value? save-value))
        (is (= [] @load-fn-calls))
        (is (= "broken"
               (:embedded-component-id (ex-data (get-in save-value [:user-data :exception])))))))))

;; Bulk reloads must reject cycles and failed prerequisites before invoking any
;; affected loader.
(deftest bulk-read-prerequisite-errors-test
  (call-with-prerequisite-project
    {"/a.prereq" {:editor-prerequisites ["/b.prereq"]}
     "/b.prereq" {:editor-prerequisites ["/a.prereq"]}
     "/dependent.prereq" {:editor-prerequisites ["/a.prereq"]}
     "/broken.prereq" {:fail true}
     "/broken-dependent.prereq" {:editor-prerequisites ["/broken.prereq"]}
     "/independent.prereq" {:value 42}}
    test-dependencies-fn
    (fn [project _workspace load-fn-calls]
      (g/let-ec [{:keys [basis-ref]} evaluation-context
                 old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path evaluation-context)

                 new-node-id+resource-pairs
                 (coll/into-> old-node-ids-by-proj-path []
                   (filter (fn [[proj-path _]]
                             (.endsWith ^String proj-path ".prereq")))
                   (map (fn [[_ node-id]]
                          (let [resource (resource-node/resource @basis-ref node-id)]
                            (pair node-id resource)))))

                 node-load-infos (project/read-nodes @basis-ref new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)
                 node-load-infos-by-proj-path (coll/pair-map-by (comp resource/proj-path :resource) node-load-infos)]
        (doseq [[proj-path {:keys [resource read-error dependency-error source-value disk-sha256]}] node-load-infos-by-proj-path]
          (is (nil? read-error))
          (if (= "/independent.prereq" proj-path)
            (is (nil? dependency-error))
            (do
              (is (g/error-value? dependency-error))
              (is (= (edn/read-string (slurp resource)) source-value))
              (is (= (resource/resource->sha256-hex resource) disk-sha256)))))
        (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
        (is (= ["/independent.prereq"] @load-fn-calls))
        (is (= 42 (g/node-value (old-node-ids-by-proj-path "/independent.prereq") :result)))
        (let [basis (g/now)
              dependent (old-node-ids-by-proj-path "/broken-dependent.prereq")
              dependent-resource (resource-node/resource basis dependent)
              new-node-id+resource-pairs [(pair dependent dependent-resource)]
              ;; The broken prerequisite is now loaded, so it is outside this batch.
              node-load-infos (project/read-nodes basis new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)]
          (is (= 1 (count node-load-infos)))
          (is (g/error-value? (:dependency-error (first node-load-infos)))))))))

;; A bulk load must order prerequisites before their consumers even when
;; no dependency classification supplies that order.
(deftest bulk-read-prerequisite-order-test
  (call-with-prerequisite-project
    {"/a.prereq" {:editor-prerequisites ["/b.prereq" "/c.prereq"]}
     "/b.prereq" {:editor-prerequisites ["/d.prereq"]}
     "/c.prereq" {:editor-prerequisites ["/d.prereq"]}
     "/d.prereq" {:value 42}}
    test-dependencies-fn
    (fn [project _workspace load-fn-calls]
      (g/let-ec [{:keys [basis-ref]} evaluation-context
                 old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path evaluation-context)

                 new-node-id+resource-pairs
                 (mapv (fn [proj-path]
                         (let [node-id (old-node-ids-by-proj-path proj-path)
                               resource (resource-node/resource @basis-ref node-id)]
                           (pair node-id resource)))
                       ["/a.prereq" "/b.prereq" "/c.prereq" "/d.prereq"])

                 node-load-infos (project/read-nodes @basis-ref new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)
                 order (coll/into-> node-load-infos {}
                         (map-indexed (fn [index info]
                                        (pair (resource/proj-path (:resource info)) index))))]
        (is (coll/every? #(nil? (:dependency-error %)) node-load-infos))
        (is (= 4 (count node-load-infos)))
        (is (< (order "/d.prereq") (order "/b.prereq") (order "/a.prereq")))
        (is (< (order "/d.prereq") (order "/c.prereq") (order "/a.prereq")))
        (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)
        (is (= 4 (count @load-fn-calls)))))))

;; Recover unchanged transitive dependents when a prerequisite appears.
;; Adding an ordinary dependency must not retry a blocked resource.
(deftest missing-prerequisite-recovery-test
  (doseq [bulk [false true]]
    (call-with-prerequisite-project
      {"/root.prereq" {:editor-prerequisites ["/middle.prereq"]
                       :dependencies ["/optional.prereq"]
                       :value 5}
       "/middle.prereq" {:dependencies ["/missing.prereq"]
                         :editor-prerequisites ["/missing.prereq"]
                         :value 2}}
      test-dependencies-fn
      (fn [project workspace load-fn-calls]
        (let [old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path)
              root (old-node-ids-by-proj-path "/root.prereq")
              middle (old-node-ids-by-proj-path "/middle.prereq")]
          (when bulk
            (let [basis (g/now)
                  root-resource (resource-node/resource basis root)
                  new-node-id+resource-pairs [(pair root root-resource)]
                  node-load-infos (project/read-nodes basis new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)]
              (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)))
          (let [error (g/node-value root :result)]
            (is (g/error-value? error))
            (is (coll/any? #(and (= :file-not-found (get-in % [:user-data :type]))
                                 (= "/missing.prereq" (some-> (get-in % [:user-data :resource]) resource/proj-path)))
                           (into [] (coll/tree-xf :causes :causes) [error]))))
          (is (= {:editor-prerequisites ["/middle.prereq"]
                  :dependencies ["/optional.prereq"]
                  :value 5}
                 (g/node-value root :source-value)))
          (is (= {:dependencies ["/missing.prereq"]
                  :editor-prerequisites ["/missing.prereq"]
                  :value 2}
                 (g/node-value middle :source-value)))
          (is (= [] @load-fn-calls))
          (is (nil? (get (g/node-value project :nodes-by-resource-path) "/missing.prereq")))

          (test-util/write-file-resource! workspace "/optional.prereq" {:value 9})
          (workspace/resource-sync! workspace)
          (is (= root (test-util/resource-node project "/root.prereq")))
          (is (= middle (test-util/resource-node project "/middle.prereq")))

          (reset! load-fn-calls [])
          (test-util/write-file-resource! workspace "/missing.prereq" {:value 42})
          (workspace/resource-sync! workspace)
          (let [new-root (test-util/resource-node project "/root.prereq")
                new-middle (test-util/resource-node project "/middle.prereq")]
            (is (not= root new-root))
            (is (not= middle new-middle))
            (is (= 5 (g/node-value new-root :result)))
            (is (= 2 (g/node-value new-middle :result)))
            (is (= {"/missing.prereq" 1 "/middle.prereq" 1 "/root.prereq" 1}
                   (frequencies @load-fn-calls)))))))))

;; Blocked files retain source-value for fallback search even when non-editable.
(deftest blocked-search-source-values-test
  (let [project-path
        (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/set-non-editable-directories! project-path ["/non-editable"])
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "searchvalue"
              :node-type resource-node/ResourceNode
              :textual? true
              :read-fn (fn read-fn [_read-opts _resource input] (slurp input))
              :load-fn (fn load-fn [_load-opts _node-load-info] nil)
              :write-fn identity
              :dependencies-fn (constantly {"/missing.prereq" #{:editor-prerequisite}})))
          (doseq [directory ["editable" "non-editable"]]
            (test-util/write-file-resource! workspace (str "/" directory "/blocked.searchvalue") "needle"))
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)]
            (doseq [directory ["editable" "non-editable"]]
              (let [proj-path (str "/" directory "/blocked.searchvalue")
                    node-id (test-util/resource-node project proj-path)
                    resource (resource-node/resource node-id)
                    save-error (g/node-value node-id :save-value)
                    source-value (g/node-value node-id :source-value)

                    search-value
                    (g/with-auto-evaluation-context evaluation-context
                      (project-search/search-value node-id resource evaluation-context))]
                (is (= (= "editable" directory) (resource/editable? resource)))
                (is (g/error-value? save-error))
                (is (= "needle" source-value))
                (is (= source-value search-value))))))))))

;; Prerequisite checks must honor supplied resources in both materialization and
;; bulk reload paths, even without files on disk.
(deftest supplied-prerequisite-resources-test
  (doseq [bulk [false true]]
    (call-with-prerequisite-project
      {}
      test-dependencies-fn
      (fn [_project workspace load-fn-calls]
        (let [project-directory (workspace/project-directory workspace)
              resources (mapv (fn [[filename contents]]
                                (test-util/make-fake-file-resource
                                  workspace
                                  (.getPath project-directory)
                                  (io/file project-directory filename)
                                  (.getBytes (pr-str contents) "UTF-8")))
                              [["dependent.prereq" {:editor-prerequisites ["/prerequisite.prereq"] :value 5}]
                               ["prerequisite.prereq" {:value 42}]])
              project (test-util/setup-project! workspace resources)
              old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path)
              dependent (old-node-ids-by-proj-path "/dependent.prereq")]
          (when bulk
            (let [basis (g/now)

                  new-node-id+resource-pairs
                  (mapv (fn [resource]
                          (let [proj-path (resource/proj-path resource)
                                node-id (old-node-ids-by-proj-path proj-path)]
                            (pair node-id resource)))
                        resources)

                  node-load-infos (project/read-nodes basis new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)]
              (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)))
          (is (= 5 (g/node-value dependent :result)))
          (is (= ["/prerequisite.prereq" "/dependent.prereq"] @load-fn-calls)))))))

;; Failed prerequisite metadata must survive discovery errors and cycles so
;; either can be repaired.
(deftest failed-prerequisite-recovery-test
  (doseq [failure [:discovery :cycle]
          bulk [false true]]
    (call-with-prerequisite-project
      {"/root.prereq" {:editor-prerequisites ["/a.prereq"]}
       "/a.prereq" {:editor-prerequisites ["/b.prereq"]}
       "/b.prereq" (case failure
                     :discovery {:fail true}
                     :cycle {:editor-prerequisites ["/a.prereq"]})}
      test-dependencies-fn
      (fn [project workspace load-fn-calls]
        (when bulk
          (g/let-ec [{:keys [basis-ref]} evaluation-context
                     root (project/get-resource-node project "/root.prereq" evaluation-context)
                     root-resource (resource-node/resource @basis-ref root)
                     old-node-ids-by-proj-path (g/node-value project :nodes-by-resource-path evaluation-context)
                     new-node-id+resource-pairs [(pair root root-resource)]
                     node-load-infos (project/read-nodes @basis-ref new-node-id+resource-pairs :old-node-ids-by-proj-path old-node-ids-by-proj-path)]
            (project/load-nodes! project nil node-load-infos nil progress/null-render-progress! nil nil)))
        (is (g/error-value? (g/node-value (test-util/resource-node project "/root.prereq") :result)))
        (is (= [] @load-fn-calls))
        (test-util/write-file-resource! workspace "/b.prereq" {:value 42})
        (workspace/resource-sync! workspace)
        (is (= 1 (g/node-value (test-util/resource-node project "/root.prereq") :result)))
        (is (= {"/b.prereq" 1 "/a.prereq" 1 "/root.prereq" 1} (frequencies @load-fn-calls)))))))

;; Loading a missing game object must not produce a save value that silently
;; drops its overrides.
(deftest missing-game-object-retains-overrides-on-recovery-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)
              overrides [{:id "script" :properties [{:id "speed" :value "42.0" :type :property-type-number}]}]]
          (test-util/write-file-resource! workspace "/main/main.collection"
            {:name "main" :instances [{:id "missing" :prototype "/missing.go" :component-properties overrides}]})
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)
                main (test-util/resource-node project "/main/main.collection")]
            (is (g/error-value? (g/node-value main :save-value)))
            (is (g/error-value? (g/node-value main :save-data)))
            (test-util/write-file-resource! workspace "/missing.go"
              {:components [{:id "script" :component "/component.script"}]})
            (test-util/write-file-resource! workspace "/component.script" ["go.property(\"speed\", 1)" ""])
            (workspace/resource-sync! workspace)
            (let [main (test-util/resource-node project "/main/main.collection")
                  save-value (g/node-value main :save-value)]
              (is (not (g/error? save-value)))
              (is (= overrides (get-in save-value [:instances 0 :component-properties])))
              (is (false? (g/node-value main :dirty))))))))))
