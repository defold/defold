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

(ns integration.asset-browser-test
  (:require [cljfx.api :as fx]
            [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.asset-browser :as asset-browser]
            [editor.defold-project :as project]
            [editor.dialogs :as dialogs]
            [editor.fs :as fs]
            [editor.gl :as gl]
            [editor.handler :as handler]
            [editor.prefs :as prefs]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.resource-watch :as resource-watch]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.test-support :refer [with-clean-system]])
  (:import [com.defold.control ExtendedTreeViewSkin]
           [javafx.scene Scene]
           [javafx.scene.control TreeView]
           [javafx.stage Stage]))

(defmacro ^:private with-assets
  "Mounts Assets and binds tree, asset-browser and refresh! for the body."
  [workspace options & body]
  `(let [options# ~options
         [~'asset-browser pane#]
         (asset-browser/make-asset-browser ~workspace
                                           (or (:prefs options#) (test-util/make-test-prefs))
                                           test-util/localization)

         describe#
         (fn describe-assets# []
           (g/with-auto-evaluation-context evaluation-context#
             ((:content pane#) {:evaluation-context evaluation-context#})))]
     (when-let [active-resource-node# (:active-resource-node options#)]
       (g/transact (g/connect active-resource-node# :resource ~'asset-browser :active-resource)))
     (let [component# (atom (ui/run-now (fx/create-component (describe#))))
           ~'^TreeView tree (fx/instance @component#)

           ~'refresh!
           (fn refresh!# []
             (ui/run-now (swap! component# fx/advance-component (describe#))))]
       (try
         ~@body
         (finally
           (ui/run-now (fx/delete-component @component#)))))))

(defn- selected-paths [^TreeView tree]
  (mapv resource/proj-path (ui/selection tree)))

(defn- command-selection-paths [^TreeView tree]
  (g/let-ec [provider (:selection-provider (ui/context tree))
             selection (handler/selection provider evaluation-context)]
    (mapv resource/proj-path selection)))

;; Mounting Assets should select the open file only when tab tracking is on.
(deftest track-active-tab-test
  (test-util/with-temp-project-content {}
    (let [prefs (test-util/make-test-prefs)

          active-resource-node
          (project/get-resource-node project "/game.project")]
      (doseq [track [false true]]
        (prefs/set! prefs [:asset-browser :track-active-tab] track)
        (with-assets workspace {:prefs prefs :active-resource-node active-resource-node}
          (ui/run-now
            (is (= (if track ["/game.project"] [])
                   (selected-paths tree)))))))))

;; Tracking a file below the initial viewport must reveal it on first layout.
(deftest track-active-tab-scroll-test
  (test-util/with-temp-project-content {}
    (doseq [i (range 10)]
      (spit (io/file project-path (str i ".txt")) ""))
    (workspace/resource-sync! workspace)
    (let [prefs (test-util/make-test-prefs)

          active-resource-node
          (project/get-resource-node project "/game.project")]
      (prefs/set! prefs [:asset-browser :track-active-tab] true)
      (with-assets workspace {:prefs prefs :active-resource-node active-resource-node}
        (ui/run-now
          (.snapshot (Scene. tree 400 100) nil)
          (let [^ExtendedTreeViewSkin skin (.getSkin tree)
                flow (.getVirtualFlowInstance skin)]
            (is (= ["/game.project"] (selected-paths tree)))
            (is (= (.getSelectedIndex (.getSelectionModel tree))
                   (.getIndex (.getLastVisibleCell flow))))))))))

;; Tracking an already selected file must not clear and reselect it.
(deftest track-active-tab-preserves-selection-test
  (test-util/with-temp-project-content {}
    (let [prefs (test-util/make-test-prefs)

          active-resource-node
          (project/get-resource-node project "/game.project")]
      (prefs/set! prefs [:asset-browser :track-active-tab] false)
      (with-assets workspace {:prefs prefs :active-resource-node active-resource-node}
        (ui/run-now
          (ui/select-index! tree (dec (.getExpandedItemCount tree)))
          (let [changes (atom [])]
            (ui/observe-selection tree (fn record-selection [_ items] (swap! changes conj items)))
            (prefs/set! prefs [:asset-browser :track-active-tab] true)
            (refresh!)
            (is (= ["/game.project"] (selected-paths tree)))
            (is (= [] @changes))))))))

(defn- show-in-assets! [workspace asset-browser stage path]
  (let [resource (workspace/resolve-workspace-resource workspace path)

        context
        (handler/->context :global
                           {:asset-browser asset-browser
                            :main-stage stage
                            :active-resource resource})]
    (test-util/handler-run :file.show-in-assets [context] {})))

;; Expanding folders in Show in Assets must not move keyboard focus away
;; from the selected file when JavaFX applies deferred focus adjustments.
(deftest show-in-assets-focus-test
  (test-util/with-temp-project-content {}
    (fs/create-file! (io/file project-path "folder" "nested" "child.txt"))
    (workspace/resource-sync! workspace)
    (with-assets workspace {}
      (ui/run-now
        (let [stage (doto (Stage.) (.setScene (Scene. tree)))]
          (ui/select-index! tree (dec (.getExpandedItemCount tree)))
          (show-in-assets! workspace asset-browser stage "/folder/nested/child.txt")))
      (ui/run-now
        (is (= ["/folder/nested/child.txt"] (selected-paths tree)))
        (is (identical? (.getSelectedItem (.getSelectionModel tree))
                        (.getFocusedItem (.getFocusModel tree))))))))

;; Show in Assets must preserve the previous selection when the requested
;; file exists in the workspace but is excluded from Assets by .defunload.
(deftest show-unloaded-resource-preserves-selection-test
  (let [project-path
        (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_ (test-util/make-directory-deleter project-path)]
      (test-util/write-defunload-patterns! project-path ["/unloaded.txt"])
      (spit (io/file project-path "unloaded.txt") "")
      (with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)]
          (with-assets workspace {}
            (ui/run-now
              (let [stage (doto (Stage.) (.setScene (Scene. tree)))]
                (show-in-assets! workspace asset-browser stage "/game.project")
                (is (= ["/game.project"] (selected-paths tree)))
                (show-in-assets! workspace asset-browser stage "/unloaded.txt")
                (is (= ["/game.project"] (selected-paths tree)))))))))))

;; Replacing the Assets root after an unrelated file addition must keep
;; keyboard focus on the selected file instead of the first row.
(deftest refresh-preserves-asset-focus-test
  (test-util/with-temp-project-content {}
    (with-assets workspace {}
      (ui/run-now
        (let [root (.getRoot tree)]
          (ui/select-index! tree (dec (.getExpandedItemCount tree)))
          (is (= ["/game.project"] (selected-paths tree)))
          (spit (io/file project-path "another.txt") "")
          (workspace/resource-sync! workspace)
          (refresh!)
          (is (not (identical? root (.getRoot tree))))
          (is (= ["/game.project"] (selected-paths tree)))
          (is (identical? (.getSelectedItem (.getSelectionModel tree))
                          (.getFocusedItem (.getFocusModel tree))))
          (ui/select-index! tree (dec (.getSelectedIndex (.getSelectionModel tree))))
          (spit (io/file project-path "added.txt") "")
          (workspace/resource-sync! workspace)
          (refresh!)
          (is (= ["/another.txt" "/game.project"]
                 (selected-paths tree)))
          (is (identical? (.getSelectedItem (.getSelectionModel tree))
                          (.getFocusedItem (.getFocusModel tree))))
          (is (= "/another.txt"
                 (resource/proj-path (.getValue (.getFocusedItem (.getFocusModel tree)))))))))))

;; Expanding a lazy folder above the selected file must keep commands
;; targeting the same file when the children first appear.
(deftest lazy-expansion-preserves-asset-selection-test
  (test-util/with-temp-project-content {}
    (fs/create-file! (io/file project-path "folder" "child.txt"))
    (workspace/resource-sync! workspace)
    (with-assets workspace {}
      (ui/run-now
        (let [row (dec (.getExpandedItemCount tree))
              folder (.getTreeItem tree (dec row))]
          (is (= "/folder" (resource/proj-path (.getValue folder))))
          (ui/select-index! tree row)
          (.setExpanded folder true)
          (is (= (inc row) (.getSelectedIndex (.getSelectionModel tree))))
          (is (= ["/game.project"] (command-selection-paths tree))))))))

;; Reopening a folder after refresh must count an expanded subfolder only
;; once, or selection and command targets shift to a different file.
(deftest nested-expansion-preserves-asset-selection-test
  (test-util/with-temp-project-content {}
    (fs/create-file! (io/file project-path "folder" "nested" "child.txt"))
    (workspace/resource-sync! workspace)
    (with-assets workspace {}
      (let [row (ui/run-now (dec (.getExpandedItemCount tree)))
            folder-row (dec row)
            folder (ui/run-now (.getTreeItem tree folder-row))]
        (ui/run-now
          (.setExpanded folder true)
          (.setExpanded (.getTreeItem tree row) true)
          (.setExpanded folder false)
          (ui/select-index! tree row))
        (spit (io/file project-path "other.txt") "")
        (workspace/resource-sync! workspace)
        (refresh!)
        (ui/run-now
          (let [new-folder (.getTreeItem tree folder-row)]
            (is (not (identical? folder new-folder)))
            (is (not (.isExpanded new-folder)))
            (.setExpanded new-folder true)
            (is (.isExpanded (.getTreeItem tree row)))))
        ;; Check that no queued focus change overrides the restored row.
        (ui/run-now
          (is (= (+ row 2) (.getSelectedIndex (.getSelectionModel tree))))
          (is (= (+ row 2) (.getFocusedIndex (.getFocusModel tree))))
          (is (= ["/game.project"] (command-selection-paths tree))))))))

;; A folder recreated after a refresh must not inherit the deleted folder's
;; expansion, even if its parent was collapsed when it disappeared.
(deftest recreated-asset-folder-starts-collapsed-test
  (test-util/with-temp-project-content {}
    (let [folder (io/file project-path "parent" "nested")
          file (io/file folder "child.txt")]
      (fs/create-file! file)
      (workspace/resource-sync! workspace)
      (with-assets workspace {}
        (let [parent-row (ui/run-now (- (.getExpandedItemCount tree) 2))
              nested-row (inc parent-row)]
          (ui/run-now
            (let [parent (.getTreeItem tree parent-row)]
              (.setExpanded parent true)
              (.setExpanded (.getTreeItem tree nested-row) true)
              (.setExpanded parent false)))
          (fs/delete-directory! folder)
          (workspace/resource-sync! workspace)
          (refresh!)
          (fs/create-file! file)
          (workspace/resource-sync! workspace)
          (refresh!)
          (ui/run-now
            (let [parent (.getTreeItem tree parent-row)]
              (is (not (.isExpanded parent)))
              (.setExpanded parent true)
              (let [nested (.getTreeItem tree nested-row)]
                (is (= "/parent/nested" (resource/proj-path (.getValue nested))))
                (is (not (.isExpanded nested)))))))))))

(deftest workspace-tree
  (testing "The file system can be retrieved as a tree"
    (test-util/with-loaded-project
      (let [root (g/node-value workspace :resource-tree)]
        (is (= (resource/proj-path root) "/"))))))

(when (gl/supported?)
  (deftest asset-browser-search
    (testing "Searching for a resource produces a hit and renders a preview"
      (let [queries ["**/atlas.atlas" "**/env.cubemap"
                     "**/atlas.sprite" "**/atlas_sprite.go" "**/atlas_sprite.collection"]]
        (test-util/with-loaded-project
          (doseq [query queries
                  :let [results (project/find-resources project query)]]
            (is (= 1 (count results)))
            (let [resource-node (get (first results) 1)
                  resource (resource-node/resource resource-node)
                  resource-type (resource/resource-type resource)
                  view-type (first (:view-types resource-type))
                  make-preview-fn (:make-preview-fn view-type)

                  view-opts
                  (assoc ((:id view-type) (:view-opts resource-type))
                    :app-view app-view
                    :project project)

                  preview (make-preview-fn resource-node view-opts 128 128)]
              (try
                (let [image (ui/run-now (g/node-value preview :frame))]
                  (is (some? image)))
                (finally
                  (when-some [dispose-preview-fn (:dispose-preview-fn view-type)]
                    (dispose-preview-fn preview))
                  (g/transact {:undoable false} (g/delete-node preview)))))))))))

(deftest allow-resource-move
  (test-util/with-loaded-project
    (let [root-dir (workspace/project-directory workspace)
          make-file (fn [proj-path]
                      (io/file root-dir proj-path))
          make-dir-resource (fn [proj-path opts]
                              (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file proj-path) nil opts))]

      (testing "Returns false for readonly destination"
        (let [readonly-dir (make-dir-resource "readonly" {:read-only? true})]
          (is (false? (asset-browser/allow-resource-move? readonly-dir [])))
          (is (false? (asset-browser/allow-resource-move? readonly-dir [(make-file "a.txt")])))))

      (testing "Returns false if destination is below source"
        (let [src-path "player"
              dst-path "player/scripts"
              src-dir (make-file src-path)
              dst-dir (make-dir-resource dst-path {})]
          (is (false? (asset-browser/allow-resource-move? dst-dir [src-dir])))))

      (testing "Returns false if destination is the same as the source"
        (let [dir-path "player/scripts"]
          (is (false? (asset-browser/allow-resource-move? (make-dir-resource dir-path {})
                                                          [(make-file dir-path)]))))
        (let [dir-path "player"
              file-path "player/player.go"]
          (is (false? (asset-browser/allow-resource-move? (make-dir-resource dir-path {})
                                                          [(make-file file-path)])))))

      (testing "Returns false for move to reserved project path"
        (let [root-resource (make-dir-resource "" {})]
          (doseq [reserved-dir-name resource-watch/reserved-proj-paths]
            (let [fake-source-dir (str "subdir" reserved-dir-name)]
              (is (not (asset-browser/allow-resource-move? root-resource [(make-file fake-source-dir)])))))))

      (testing "Returns true for writable destination"
        (is (true? (asset-browser/allow-resource-move? (make-dir-resource "dest" {})
                                                       [(make-file "a.txt")
                                                        (make-file "b.txt")]))))

      (testing "Returns true for conflicting files"
        (is (true? (asset-browser/allow-resource-move? (make-dir-resource "dest" {})
                                                       [(make-file "a.txt")
                                                        (make-file "readonly/a.txt")])))))))

(deftest paste
  (with-clean-system
    (let [workspace (test-util/setup-scratch-workspace!)
          root-dir (workspace/project-directory workspace)
          make-file (partial io/file root-dir)
          make-dir-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :folder})))
          root-resource (make-dir-resource "" {})
          writable-dir-1 (make-dir-resource "writable-dir-1" {})
          writable-dir-2 (make-dir-resource "writable-dir-2" {})
          read-only-dir-1 (make-dir-resource "read-only-dir-1" {:read-only? true})
          read-only-dir-2 (make-dir-resource "read-only-dir-2" {:read-only? true})]
      (doseq [reserved-dir-name resource-watch/reserved-proj-paths]
        (fs/create-directories! (make-file (str "subdir" reserved-dir-name))))
      (workspace/resource-sync! workspace [])
      (testing "paste?"
        (are [files-on-clipboard? target-resources expected] (= expected (asset-browser/paste? files-on-clipboard? target-resources))
          false nil false
          false [writable-dir-1] false
          false [writable-dir-1 writable-dir-2] false
          false [read-only-dir-1] false
          false [read-only-dir-1 read-only-dir-2] false
          false [writable-dir-1 read-only-dir-1] false

          true nil false
          true [writable-dir-1] true
          true [writable-dir-1 writable-dir-2] false
          true [read-only-dir-1] false
          true [read-only-dir-1 read-only-dir-2] false
          true [writable-dir-1 read-only-dir-1] false))
      (testing "paste!"
        (are [target-resource src-files expected]
          (let [alerted (atom false)
                message (atom "")]
            (with-redefs [dialogs/make-info-dialog (fn [_localization props]
                                                     (reset! alerted true)
                                                     (reset! message (:content props)))]
              (asset-browser/paste! workspace target-resource src-files (constantly nil) test-util/localization)
              (= expected (not (or @alerted (= "dialog.asset-paste-reserved.content" (:k @message)))))))

          root-resource [(make-file "car/car.script")] true

          root-resource [(make-file "subdir/builtins")] false
          root-resource [(make-file "subdir/build")] false
          root-resource [(make-file "subdir/.internal")] false
          root-resource [(make-file "subdir/.git")] false)))))

(deftest rename
  (test-util/with-loaded-project
    (let [root-dir (workspace/project-directory workspace)
          make-file (partial io/file root-dir)
          make-dir-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :folder})))
          make-file-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :file})))
          root-resource (make-dir-resource "" {})
          file-1 (make-file-resource "file-1.txt" {})
          file-2 (make-file-resource "file-2.abc" {})
          fixed-1 (make-file-resource "game.project" {})]
      (testing "rename?"
        (are [resources expected] (= expected (asset-browser/rename? resources))
          nil false
          [file-1] true
          [file-1 file-2] false
          [fixed-1] false))
      (testing "validate-rename"
        (are [parent-path new-name expected] (= expected (nil? (asset-browser/validate-new-resource-name root-dir parent-path new-name)))

          "" "fine" true
          "" "game.project" true

          "" "builtins" false
          "" "build" false
          "" ".internal" false
          "" ".git" false

          "subdir" "builtins" true
          "subdir" "build" true
          "subdir" ".internal" true
          "subdir" ".git" true)))))

(deftest delete
  (test-util/with-loaded-project
    (let [root-dir (workspace/project-directory workspace)
          make-file (partial io/file root-dir)
          make-dir-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :folder})))
          make-file-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :file})))
          writable-dir-resource (make-dir-resource "writable-dir-resource" {})
          writable-file-resource (make-dir-resource "writable-file-resource" {})
          read-only-dir-resource (make-dir-resource "read-only-dir-resource-1" {:read-only? true})
          read-only-file-resource (make-file-resource "read-only-file-resource" {:read-only? true})
          fixed-file-resource (make-file-resource "game.project" {})
          root-resource (make-dir-resource "" {})
          fs-builtins-resource (make-dir-resource "builtins" {})]
      (testing "delete?"
        (are [resources expected] (= expected (boolean (asset-browser/delete? resources)))
          nil false
          [writable-file-resource] true
          [read-only-file-resource] false
          [writable-dir-resource] true
          [writable-file-resource] true
          [writable-file-resource read-only-dir-resource] true
          [writable-file-resource writable-dir-resource] true
          [fixed-file-resource] false
          [fs-builtins-resource] true))))) ; this should never appear in the asset browser, but if we decide it should - it will be deletable

(deftest new-folder
  (test-util/with-loaded-project
    (let [root-dir (workspace/project-directory workspace)
          make-file (partial io/file root-dir)
          make-dir-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :folder})))
          make-file-resource (fn [path opts] (test-util/make-fake-file-resource workspace (.getPath root-dir) (make-file path) nil (merge opts {:source-type :file})))
          root-resource (make-dir-resource "" {})
          writable-dir (make-dir-resource "writable-dir" {})
          read-only-dir (make-dir-resource "read-only-dir-1" {:read-only? true})
          fs-builtins-resource (make-dir-resource "builtins" {})]
      (testing "new-folder?"
        (are [resources expected] (= expected (boolean (asset-browser/new-folder? resources)))
          nil false
          [root-resource] true
          [writable-dir] true
          [read-only-dir] false
          [writable-dir read-only-dir] false
          [fs-builtins-resource] true)) ; this should never appear in the asset browser, but if we decide it should - it will be possible to create dirs in it

      (testing "validate-new-folder-name"
        (are [parent-path new-name expected] (= expected (nil? (asset-browser/validate-new-folder-name root-dir parent-path new-name)))
          "" "my-folder" true

          "" "builtins" false
          "" "build" false
          "" ".internal" false
          "" ".git" false

          "subdir" "builtins" true
          "subdir" "build" true
          "subdir" ".internal" true
          "subdir" ".git" true)))))

(deftest drop-move
  (with-clean-system
    (let [workspace (test-util/setup-scratch-workspace!)
          root-dir (workspace/project-directory workspace)
          make-file (partial io/file root-dir)
          resource-map (g/raw-property-value (g/now) workspace :resource-map)]
      (testing "drag-moving game.project becomes copy"
        ;; moving /game.project and /car/car.script into the /collection directory
        (let [moved (asset-browser/drop-files! workspace [[(io/as-file (resource-map "/game.project")) (make-file "collection/game.project")]
                                                          [(io/as-file (resource-map "/car/car.script")) (make-file "collection/car.script")]]
                                               :move)]
          (workspace/resource-sync! workspace moved)
          (let [resource-map (g/raw-property-value (g/now) workspace :resource-map)]
            (is (some? (resource-map "/game.project")))
            (is (some? (resource-map "/collection/game.project")))
            (is (not (some? (resource-map "/car/car.script"))))
            (is (some? (resource-map "/collection/car.script")))))))))

(deftest replace-template-name
  (are [name]
    (= name
       (->> name
            (workspace/replace-template-name "string_value: \"{{NAME}}\"")
            (protobuf/str->pb com.defold.editor.test.TestDdf$DefaultValue)
            (.getStringValue)))

    "single-quoted: 'text in quotes'"
    "double-quoted: \"text in quotes\""
    "slash: /"
    "backslash: \\"
    "newline: \n"
    "carriage-return: \r"
    "unicode: \u3042"))
