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

(ns integration.app-view-test
  (:require [clojure.set :as set]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.asset-browser :as asset-browser]
            [editor.build :as build]
            [editor.changes-view :as changes-view]
            [editor.code.data :as data]
            [editor.defold-project :as project]
            [editor.disk :as disk]
            [editor.fs :as fs]
            [editor.game-project :as game-project]
            [editor.git :as git]
            [editor.localization :as localization]
            [editor.progress :as progress]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.graph.types :as gt]
            [internal.node :as in]
            [support.test-support :refer [spit-until-new-mtime with-clean-system]]
            [util.coll :as coll])
  (:import [org.eclipse.jgit.api Git]))

(deftest open-editor
  (testing "Opening editor only alters undo by selection"
    (test-util/with-loaded-project
      (is (not (g/has-undo? :undo/global)))
      (test-util/open-scene-view! project app-view "/switcher/fish.atlas" 128 128)

      ;; One undo entry for selection.
      (is (g/has-undo? :undo/global))
      (g/undo! :undo/global)
      (is (not (g/has-undo? :undo/global))))))

(deftest register-view-type-is-non-undoable-test
  (test-util/with-loaded-project
    (let [view-type-id ::registered-view-type]
      (is (not (g/has-undo? :undo/global)))

      (g/transact
        (workspace/register-view-type
          workspace
          :id view-type-id
          :label "Registered View Type"))

      (is (= view-type-id (:id (workspace/get-view-type workspace view-type-id))))
      (is (not (g/has-undo? :undo/global))))))

(deftest select-test
  (testing "asserts that all node-ids are non-nil"
    (test-util/with-loaded-project
      (is (thrown? AssertionError (app-view/select app-view [nil])))))
  (testing "preserves selection order"
    (test-util/with-loaded-project
      (let [root-node (test-util/open-tab! project app-view "/logic/two_atlas_sprites.collection")
            [sprite-0 sprite-1] (map #(:node-id (test-util/outline root-node [%])) [0 1])]
        (are [s] (do (app-view/select! app-view s)
                     (= s (g/node-value app-view :selected-node-ids)))
          [sprite-0 sprite-1]
          [sprite-1 sprite-0]))))
  (testing "ensures selected nodes are distinct, preserving order"
    (test-util/with-loaded-project
      (let [root-node (test-util/open-tab! project app-view "/logic/two_atlas_sprites.collection")
            [sprite-0 sprite-1] (map #(:node-id (test-util/outline root-node [%])) [0 1])]
        (are [in-s out-s] (do (app-view/select! app-view in-s)
                              (= out-s (g/node-value app-view :selected-node-ids)))
          [sprite-0 sprite-1 sprite-0 sprite-1] [sprite-0 sprite-1]
          [sprite-0 sprite-0 sprite-1 sprite-1] [sprite-0 sprite-1]
          [sprite-1 sprite-0 sprite-1 sprite-0] [sprite-1 sprite-0]))))
  (testing "selection for different 'tabs'"
    (test-util/with-loaded-project
      (let [root-node-0 (test-util/open-tab! project app-view "/logic/two_atlas_sprites.collection")]
        (is (= [root-node-0] (g/node-value app-view :selected-node-ids)))
        (let [root-node-1 (test-util/open-tab! project app-view "/logic/hierarchy.collection")]
          (is (= [root-node-1] (g/node-value app-view :selected-node-ids)))
          (test-util/open-tab! project app-view "/logic/two_atlas_sprites.collection")
          (is (= [root-node-0] (g/node-value app-view :selected-node-ids)))))))
  (testing "selection removed with tabs"
    (test-util/with-loaded-project
      (let [root-node-0 (test-util/open-tab! project app-view "/logic/two_atlas_sprites.collection")
            has-selection? (fn [path] (let [node-id (project/get-resource-node project path)]
                                        (contains? (g/node-value project :selected-node-ids-by-resource-node) node-id)))]
        (is (= [root-node-0] (g/node-value app-view :selected-node-ids)))
        (is (has-selection? "/logic/two_atlas_sprites.collection"))
        (app-view/select! app-view [root-node-0])
        (is (has-selection? "/logic/two_atlas_sprites.collection"))
        (let [root-node-1 (test-util/open-tab! project app-view "/logic/hierarchy.collection")]
          (is (= [root-node-1] (g/node-value app-view :selected-node-ids)))
          (is (and (has-selection? "/logic/two_atlas_sprites.collection")
                   (has-selection? "/logic/hierarchy.collection")))
          (app-view/select! app-view [root-node-1])
          (is (and (has-selection? "/logic/two_atlas_sprites.collection")
                   (has-selection? "/logic/hierarchy.collection")))
          (test-util/close-tab! project app-view "/logic/hierarchy.collection")
          ;; Selection lingers when tab is closed
          (is (and (has-selection? "/logic/two_atlas_sprites.collection")
                   (has-selection? "/logic/hierarchy.collection")))
          ;; New selection to clean out the lingering data from the previous tab
          (app-view/select! app-view [root-node-0])
          (is (has-selection? "/logic/two_atlas_sprites.collection")))))))

(defn- init-git
  ^Git [path]
  (let [git (git/init path)]
    ;; Add project content
    (-> git (.add) (.addFilepattern ".") (.call))
    (-> git (.commit) (.setMessage "init repo") (.call))
    git))

(defn- external-edit-and-save! [workspace atlas margin]
  ;; Fake an external edit of the atlas file by overwriting it with save-data
  ;; that differ from the editor state.
  (let [previous-margin (g/node-value atlas :margin)]
    (g/set-property! atlas :margin margin)
    (let [save-data (g/node-value atlas :save-data)
          resource (:resource save-data)
          content (resource-node/save-data-content save-data)]
      (g/set-property! atlas :margin previous-margin)
      (spit-until-new-mtime resource content)
      (workspace/resource-sync! workspace []))))

(defn- revert-changes! [project workspace git selection]
  (test-util/run-event-loop!
    (fn revert-and-reload! [exit-event-loop!]
      (letfn [(reload-completed! [success]
                (is success)
                (exit-event-loop!))
              (reload! [moved-files sync-opts]
                (disk/async-reload! progress/null-render-progress! workspace moved-files nil reload-completed! sync-opts))]
        (changes-view/revert-changes! project git selection reload!)))))

(deftest revert-rename-of-opened-file
  (with-clean-system
    (let [workspace (test-util/setup-scratch-workspace! "test/resources/reload_project")
          project (test-util/setup-project! workspace)
          app-view (test-util/setup-app-view! project)
          atlas-path "/atlas/single.atlas"
          atlas-res (workspace/resolve-workspace-resource workspace atlas-path)
          atlas-path2 "/atlas/single2.atlas"
          atlas-res2 (workspace/resolve-workspace-resource workspace atlas-path2)
          [atlas scene-view] (test-util/open-scene-view! project app-view atlas-path 64 64)
          project-path (.getAbsolutePath (workspace/project-directory workspace))
          git (init-git project-path)
          atlas-outline (fn [path] (test-util/outline (g/node-value app-view :active-resource-node) path))]
      (is (= atlas-res (g/node-value app-view :active-resource)))
      (test-util/move-file! workspace atlas-path atlas-path2)
      (is (= atlas-res2 (g/node-value app-view :active-resource)))
      (revert-changes! project workspace git (git/unified-status git))
      (is (= atlas-res (g/node-value app-view :active-resource)))
      (is (= atlas (g/node-value app-view :active-resource-node)))
      (app-view/select! app-view [(:node-id (atlas-outline [0]))])
      (external-edit-and-save! workspace atlas 1)
      ;; Ensure reload has happened
      (is (not= atlas (g/node-value app-view :active-resource-node)))
      (is (= atlas-res (g/node-value app-view :active-resource)))
      ;; The external reload should have 'changed' selection back to the new root node
      (is (test-util/selected? app-view (g/node-value app-view :active-resource-node)))
      (revert-changes! project workspace git (git/unified-status git))
      (is (= atlas-res (g/node-value app-view :active-resource))))))

;; Reverting an edited rename restores the checked-out script for cached shells
;; and open tabs, preserving the game object's reference and override.
(deftest revert-modified-rename
  (doseq [open [false true]]
    (testing (if open "Open script" "Unopened script")
      (let [original-lines
            ["go.property(\"speed\", 1)"
             ""
             "function init(self)"
             "    print(self.speed)"
             "end"
             ""]

            edited-lines (assoc original-lines 0 "go.property(\"speed\", 2)")
            overrides [{:id "speed" :value "42.0" :type :property-type-number}]]
        (test-util/with-temp-project-content
          {"/original.script" original-lines}
          (with-open [git (init-git project-path)]
            (let [original-file (test-util/file workspace "/original.script")
                  renamed-file (test-util/file workspace "/renamed.script")]
              (fs/move-file! original-file renamed-file)
              (test-util/write-file-resource! workspace "/renamed.script" edited-lines)
              (git/stage-all! git)
              (when open
                (test-util/write-file-resource! workspace "/player.go"
                  {:components [{:id "movement" :component "/renamed.script" :properties overrides}]}))
              (workspace/resource-sync! workspace)
              (let [renamed-id
                    (test-util/resource-node project "/renamed.script")

                    selection
                    (filterv #(= :rename (:change-type %)) (git/unified-status git))]
                (is (= [["original.script" "renamed.script"]]
                       (mapv (juxt :old-path :new-path) selection)))
                (if open
                  (do
                    (test-util/open-tab! project app-view "/renamed.script")
                    (is (= edited-lines (g/node-value renamed-id :save-value))))
                  (is (not (resource-node/loaded? renamed-id))))
                (revert-changes! project workspace git selection))
              (let [restored-id
                    (test-util/resource-node project "/original.script")]
                (is (= open (resource-node/loaded? restored-id)))
                (is (= original-lines (g/node-value restored-id :save-value)))
                (is (= original-lines (data/string->lines (slurp original-file))))
                (is (false? (g/node-value restored-id :dirty)))
                (when open
                  (is (= restored-id (g/node-value app-view :active-resource-node)))
                  (is (test-util/selected? app-view restored-id))
                  (let [player (test-util/resource-node project "/player.go")

                        component
                        (get-in (g/node-value player :save-value) [:components 0])]
                    (is (= "/original.script" (:component component)))
                    (is (= overrides (:properties component)))))))))))))

;; A restored proxy must resolve a collection renamed in the same checkout.
;; Loading the proxy too early creates a second, missing collection node.
(deftest revert-renamed-dependency-and-modified-referencer
  ;; The shared lines let Git recognize the edited proxy as a rename.
  (let [header
        "# Collection used when entering the world.\n# Shared by both game modes.\n"

        original
        (str header "collection: \"/world.collection\"\nexclude: false\n")

        edited
        (str header "collection: \"/level.collection\"\nexclude: true\n")]
    (test-util/with-temp-project-content
      {"/world.collection" {:name "world"}
       "/menu.collectionproxy" original}
      (with-open [git (init-git project-path)]
        (doseq [[source target] [["/world.collection" "/level.collection"]
                                 ["/menu.collectionproxy" "/hub.collectionproxy"]]]
          (fs/move-file! (test-util/file workspace source)
                         (test-util/file workspace target)))
        (test-util/write-file-resource! workspace "/hub.collectionproxy" edited)
        (git/stage-all! git)
        (workspace/resource-sync! workspace)
        (let [level (test-util/resource-node project "/level.collection")
              hub (test-util/resource-node project "/hub.collectionproxy")
              selection (git/unified-status git)]
          (is (= #{["menu.collectionproxy" "hub.collectionproxy"]
                   ["world.collection" "level.collection"]}
                 (coll/into-> selection #{} (map (juxt :old-path :new-path)))))
          (is (not (g/error? (g/node-value hub :build-targets))))
          (revert-changes! project workspace git selection)
          (let [menu (test-util/resource-node project "/menu.collectionproxy")]
            (is (= [level]
                   (coll/into-> (g/node-value project :node-id+resources) []
                     (keep (fn [[node-id resource]]
                             (when (= "/world.collection" (resource/proj-path resource))
                               node-id))))))
            (is (= "/world.collection" (:collection (g/node-value menu :save-value))))
            (is (false? (g/node-value menu :exclude)))
            (is (not (g/error? (g/node-value menu :build-targets))))))))))

(deftest rename-directory-handles-all-files-in-directory
  (with-clean-system
    (let [workspace (test-util/setup-scratch-workspace! "test/resources/small_project")
          project (test-util/setup-project! workspace)
          game-project (test-util/resource-node project "/game.project")
          main-dir (workspace/find-resource workspace "/main")]
      (is main-dir)
      (g/let-ec [old-artifact-map (workspace/artifact-map workspace)
                 build-results (build/build-project! project game-project old-artifact-map nil evaluation-context)]
        (is (seq (:artifacts build-results)))
        (is (not (g/error? (:error build-results))))
        (workspace/artifact-map! workspace (:artifact-map build-results)))
      (asset-browser/rename [main-dir] "blahonga" test-util/localization)
      (is (nil? (workspace/find-resource workspace "/main")))
      (is (workspace/find-resource workspace "/blahonga"))
      (g/let-ec [old-artifact-map (workspace/artifact-map workspace)
                 build-results (build/build-project! project game-project old-artifact-map nil evaluation-context)]
        (is (seq (:artifacts build-results)))
        (is (not (g/error? (:error build-results))))
        (workspace/artifact-map! workspace (:artifact-map build-results))))))

;; Load progress includes dependencies of project validation resources.
;; Connections used only by build targets stay lazy. Freshly loaded save
;; values remain cached after compilation to avoid reconstruction on rebuild.
(deftest build-reports-resource-load-progress
  (with-clean-system
    (let [workspace (test-util/setup-scratch-workspace! "test/resources/small_project")]
      (test-util/write-file-resource! workspace "/edited.input_binding" {})
      (test-util/write-file-resource! workspace "/api.script_api" ["- name: api" "  type: table"])
      (test-util/write-file-resource! workspace "/graph_only.lua" ["return {}"])
      (workspace/resource-sync! workspace)
      (let [project (test-util/setup-project! workspace)
            proj-path->node-id (g/node-value project :nodes-by-resource-path)
            reports (atom [])]
        (game-project/set-setting! (proj-path->node-id "/game.project") ["input" "game_binding"]
                                   (workspace/find-resource workspace "/edited.input_binding"))
        (g/transact
          (g/connect (proj-path->node-id "/graph_only.lua") :build-targets
                     (proj-path->node-id "/game.project") :dep-build-targets))
        (let [result @(app-view/async-build! project
                                             :build-engine false
                                             :run-build-hooks false
                                             :lint false
                                             :prefs (test-util/make-test-prefs)
                                             :render-load-progress! #(swap! reports conj %))
              reading (filterv #(zero? (:size %)) @reports)
              loading (filterv #(and (pos? (:size %)) (not (progress/done? %))) @reports)
              positions-by-message (coll/pair-map-by progress/message :pos loading)
              load-position (fn load-position [path]
                              (get positions-by-message (localization/message "progress.loading-resource" {"resource" path}) -1))]
          (is (nil? (:error result)))
          (is (pos? (count (:artifacts result))))
          (doseq [proj-path ["/main/main.collection" "/main/logo.atlas" "/edited.input_binding"]
                  label [:save-value :save-data]
                  :let [node-id (proj-path->node-id proj-path)]]
            (is (contains? (g/cache)
                           (g/endpoint node-id label))
                (str [proj-path label])))
          (is (pos? (count reading)))
          (is (= @reports (conj (into reading loading) progress/done)))
          (is (= (vec (range (count loading))) (mapv :pos loading)))
          (is (= #{(count loading)} (coll/into-> loading #{} (map :size))))
          (doseq [path ["/main/images/logo.png" "/builtins/render/default.render" "/api.script_api" "/edited.input_binding"]]
            (is (< -1 (load-position path)) path))
          (is (< -1 (load-position "/builtins/graphics/particle_blob.png") (load-position "/builtins/graphics/particle_blob.tilesource")))
          (is (= -1 (load-position "/graph_only.lua")))
          (is (resource-node/loaded? (proj-path->node-id "/graph_only.lua")))
          (is (not (resource-node/loaded? (proj-path->node-id "/input/game.input_binding")))))))))

(deftest build-targets-remain-in-cache-after-build
  (let [project-path "test/resources/build_project/SideScroller"
        cache-size 50
        retained-labels #{:build-targets}]
    (letfn [(cached-endpoints []
              (into (sorted-set)
                    (keys (g/cache))))
            (node-cacheable-build-target-endpoints [node-id]
              (let [node-type (g/node-type* node-id)
                    cached-outputs (in/cached-outputs node-type)]
                (map (partial gt/endpoint node-id)
                     (set/intersection cached-outputs retained-labels))))]
      (with-clean-system {:cache-size cache-size
                          :cache-retain? project/cache-retain?}
        (let [workspace (test-util/setup-workspace! project-path)
              project (test-util/setup-project! workspace)
              artifact-map (workspace/artifact-map workspace)
              game-project (test-util/resource-node project "/game.project")
              expected-cached-build-target-endpoints (into (sorted-set)
                                                           (mapcat (fn [{build-resource :resource :as build-target}]
                                                                     (let [source-resource (:resource build-resource)]
                                                                       (when (and (some? (resource/proj-path source-resource))
                                                                                  (not (some-> (:node-id build-target) g/override?)))
                                                                         ;; This is a project (i.e. not embedded) resource node.
                                                                         (when-some [source-node-id (test-util/resource-node project source-resource)]
                                                                           (node-cacheable-build-target-endpoints source-node-id))))))
                                                           (build/resolve-node-dependencies game-project project))
              _ (g/clear-system-cache!)
              build-results @(app-view/async-build! project
                                                    :debug false
                                                    :build-engine false
                                                    :old-artifact-map artifact-map
                                                    :prefs (test-util/make-test-prefs))]
          (when (is (nil? (:error build-results)))

            (testing "Build targets remain in cache even though we've exceeded the cache limit."
              (is (set/subset? expected-cached-build-target-endpoints (cached-endpoints))))

            (testing "Build targets are always evicted from the cache after their dependencies change."
              (let [background-atlas (test-util/resource-node project "/background/background.atlas")]
                (is (contains? (cached-endpoints) (gt/endpoint background-atlas :build-targets)))
                (test-util/prop! background-atlas :margin 10)
                (is (not (contains? (cached-endpoints) (gt/endpoint background-atlas :build-targets))))))

            (testing "Build targets are always evicted from the cache when it is explicitly cleared."
              (g/clear-system-cache!)
              (is (empty? (g/cache))))))))))
