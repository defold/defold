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

(ns integration.game-project-test
  (:require [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.defold-project :as project]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.fs :as fs]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.graph.types :as gt]
            [service.log :as log]
            [support.test-support :refer [spit-until-new-mtime with-clean-system]])
  (:import [java.io File]))

(def ^:dynamic ^String *project-path*)

(defn- create-test-project
  ([]
   (create-test-project "test/resources/reload_project"))
  ([project-path]
   (alter-var-root #'*project-path* (fn [_] (-> (fs/create-temp-directory! "foo")
                                                (.getAbsolutePath))))
   (fs/copy-directory! (io/file project-path) (io/file *project-path*))))

(defn- load-test-project []
  (let [workspace (test-util/setup-workspace! *project-path*)
        project (test-util/setup-project! workspace)]
    [workspace project]))

(defn- setup []
  (create-test-project)
  (load-test-project))

(defn- file-in-project ^File [^String name] (io/file (io/file *project-path*) name))

(defn- write-file [^String name content]
  (let [f (file-in-project name)]
    (fs/create-file! f)
    (spit-until-new-mtime f content)))

(defn- copy-file [name new-name]
  (fs/copy-file! (file-in-project name) (file-in-project new-name)))

(defn- error? [type v]
  (and (g/error? v) (= type (get-in v [:user-data :type]))))

(defn- no-error? [v]
  (not (g/error? v)))

(defn- title [settings]
  (settings ["project" "title"]))

(defn- ensure-game-project-connections! [project game-project]
  (let [basis (g/now)]
    (is (contains? (set (g/inputs basis project :display-profiles))
                   (gt/->Arc game-project :display-profiles-data project :display-profiles)))
    (is (contains? (set (g/inputs basis project :texture-profiles))
                   (gt/->Arc game-project :texture-profiles-data project :texture-profiles)))
    (is (contains? (set (g/inputs basis project :use-font-layout))
                   (gt/->Arc game-project :use-font-layout project :use-font-layout)))
    (is (contains? (set (g/inputs basis project :settings))
                   (gt/->Arc game-project :settings-map project :settings)))))

(deftest load-ok-project
  (with-clean-system
    (let [[_workspace project] (setup)]
      (testing "Settings loaded"
        (let [settings (g/node-value project :settings)
              game-project (project/get-resource-node project "/game.project")]
          (is (= "Side-scroller" (title settings)))
          (ensure-game-project-connections! project game-project))))))

;; Failed prerequisites must block every dependent without creating missing-resource placeholders.
(deftest load-incomplete-project
  (testing "Missing prerequisites prevent loading all resources that require them."
    (with-clean-system
      (create-test-project "test/resources/missing_project")
      ;; Create multiple references to the non-existent resources.
      (doseq [path ["missing_collection.collection" ; references "/non-existent.collection"
                    "missing_component.go"          ; references "/non-existent.script"
                    "missing_go.collection"]]       ; references "/non-existent.go"
        (copy-file path (str "duplicate_" path)))
      (let [project (second (log/without-logging (load-test-project)))]
        (doseq [path ["missing_collection.collection" "missing_component.go" "missing_go.collection"]
                prefix ["" "duplicate_"]]
          (is (g/error-value? (g/node-value (project/get-resource-node project (str "/" prefix path)) :node-outline))))
        (let [nodes-by-proj-path (g/node-value project :nodes-by-resource-path)]
          (is (nil? (nodes-by-proj-path "/non-existent.collection")))
          (is (nil? (nodes-by-proj-path "/non-existent.script")))
          (is (nil? (nodes-by-proj-path "/non-existent.go"))))))))

(deftest load-broken-project
  (with-clean-system
    (create-test-project)
    (write-file "game.project" "bad content")
    (let [[workspace project] (log/without-logging (load-test-project))
          game-project (project/get-resource-node project "/game.project")]
      (testing "Defaults if can't load"
        (let [settings (log/without-logging (g/node-value project :settings))]
          (is (= "unnamed" (title settings)))))
      (testing "Game project node is defective"
        (let [gpn-settings-map (g/node-value game-project :settings-map)]
          (is (error? :invalid-content gpn-settings-map))))
      (testing "Connections"
        (ensure-game-project-connections! project game-project)))))

(deftest break-ok-project
  (with-clean-system
    (let [[workspace project] (setup)]
      (copy-file "game.project" "game.project.backup")
      (testing "Settings loaded"
        (let [settings (g/node-value project :settings)]
          (is (= "Side-scroller" (title settings)))))
      (testing "Broken file gives defaults & defective node"
        (write-file "game.project" "bad content")
        (log/without-logging (workspace/resource-sync! workspace))
        (let [settings (g/node-value project :settings)
              gpn (project/get-resource-node project "/game.project")
              gpn-settings-map (g/node-value gpn :settings-map)]
          (is (= "unnamed" (title settings)))
          (is (error? :invalid-content gpn-settings-map))
          (ensure-game-project-connections! project gpn))
        (copy-file "game.project.backup" "game.project")
        (workspace/resource-sync! workspace))
      (testing "Restoring gives normal settings"
        (let [settings (g/node-value project :settings)
              gpn (project/get-resource-node project "/game.project")
              gpn-settings-map (g/node-value gpn :settings-map)]
          (is (= "Side-scroller" (title settings)))
          (is (no-error? gpn-settings-map))
          (ensure-game-project-connections! project gpn))))))

;; /game.project discovers non-defective .properties prerequisites without
;; reading their metadata. A deleted file can stay connected after sync.
(deftest game-project-prerequisite-proj-paths-test
  (test-util/with-temp-project-content
    {"/broken.properties" "[sample]\nwrong.extra.more = 1"}
    (let [game-project (test-util/resource-node project "/game.project")
          broken (test-util/resource-node project "/broken.properties")

          dependency-classifications
          (g/node-value game-project :dependency-classifications)

          prerequisite-proj-paths
          (fn prerequisite-proj-paths []
            (-> (g/node-value game-project :dependency-classifications)
                (dependency-classifications/select #{:editor-prerequisite})
                (set)))]
      (is (= #{:editor-prerequisite}
             (dependency-classifications "/broken.properties")))
      (is (= #{:dependency}
             (dependency-classifications "/builtins/render/default.render")))
      (doseq [node-id [game-project broken]]
        (is (g/shell-node? (g/node-by-id node-id))))
      (is (nil? (g/raw-property-value (g/now) broken :source-value+disk-sha256)))

      (is (identical? dependency-classifications
                      (g/node-value game-project :dependency-classifications)))
      (g/materialize-node! game-project)
      (is (resource-node/loaded? (g/now) broken))
      (is (g/error-value? (g/node-value broken :proj-path+meta-info)))
      (is (= #{"/broken.properties"} (prerequisite-proj-paths)))

      ;; Sync can materialize /game.project, so check cache reuse once its
      ;; settings come from the connected settings node.
      (let [loaded-dependency-classifications
            (g/node-value game-project :dependency-classifications)]
        (test-util/write-file-resource! workspace "/unrelated.txt" "")
        (workspace/resource-sync! workspace)
        (is (identical? loaded-dependency-classifications
                        (g/node-value game-project :dependency-classifications))))

      (test-util/write-file-resource! workspace "/added.properties" "")
      (workspace/resource-sync! workspace)
      (is (= #{"/broken.properties" "/added.properties"} (prerequisite-proj-paths)))
      (test-util/move-file! workspace "/added.properties" "/renamed.properties")
      (io/delete-file (test-util/file workspace "/broken.properties"))
      (workspace/resource-sync! workspace)
      (is (g/defective? broken))
      (is (= #{"/renamed.properties"} (prerequisite-proj-paths)))
      (test-util/move-file! workspace "/renamed.properties" "/renamed.txt")
      (is (= #{} (prerequisite-proj-paths)))

      (test-util/write-file-resource! workspace "/broken.properties" "")
      (workspace/resource-sync! workspace)
      (is (= #{"/broken.properties"} (prerequisite-proj-paths)))

      (testing "A defective .properties file can still exist on disk."
        (g/mark-defective! (test-util/resource-node project "/broken.properties") (g/error-fatal "Read failed"))
        (is (= #{} (prerequisite-proj-paths)))))))

;; Only /game.project preloads .properties in shell and batch loading.
;; Other .project files can still read their settings metadata on demand.
(deftest root-game-project-prerequisites-test
  (test-util/with-temp-project-content
    {"/other.project" "[project]\ntitle = Other"
     "/nested/game.project" "[project]\ntitle = Nested"
     "/nested/game.properties" "[sample]\nlimit.type = integer\nlimit.default = 42"}
    (let [read-opts
          (workspace/make-read-opts (g/now) workspace)]
      (doseq [[proj-path expected]
              [["/game.project" #{"/nested/game.properties"}]
               ["/other.project" #{}]
               ["/nested/game.project" #{}]]]
        (testing proj-path
          (let [node-id (test-util/resource-node project proj-path)
                resource (resource-node/resource node-id)

                node-load-info
                (project/read-node-load-info read-opts node-id resource)

                dependency-classifications
                (g/node-value node-id :dependency-classifications)]
            (is (= expected
                   (set (dependency-classifications/select dependency-classifications #{:editor-prerequisite}))))
            (is (= dependency-classifications (:dependency-classifications node-load-info)))))))
    (let [nested-project
          (test-util/resource-node project "/nested/game.project")

          properties (test-util/resource-node project "/nested/game.properties")]
      (g/materialize-node! nested-project)
      (is (not (resource-node/loaded? properties)))
      (is (= 42 (test-util/get-setting nested-project ["sample" "limit"]))))))
