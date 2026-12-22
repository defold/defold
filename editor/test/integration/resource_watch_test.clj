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

(ns integration.resource-watch-test
  (:require [clojure.java.io :as io]
            [clojure.set :as set]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.defold-project :as project]
            [editor.library :as library]
            [editor.resource :as resource]
            [editor.resource-watch :as resource-watch]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :as test-support :refer [with-clean-system]]
            [util.coll :as coll]
            [util.path :as path])
  (:import [org.apache.commons.io IOUtils]))

(def ^:dynamic *project-path* "test/resources/lib_resource_project")

(def ^:private lib-uris (library/parse-uris "file:/scriptlib, file:/imagelib1, file:/imagelib2, file:/bogus"))

(def ^:private scriptlib-uri (first lib-uris))
(def ^:private imagelib1-uri (nth lib-uris 1))
(def ^:private imagelib2-uri (nth lib-uris 2))
(def ^:private bogus-uri (nth lib-uris 3))

(defn- setup []
  (let [workspace (test-util/setup-workspace! *project-path*)
        project (test-util/setup-project! workspace)]
    [workspace project]))

(defn- setup-scratch []
  (let [workspace (test-util/setup-scratch-workspace! *project-path*)
        project (test-util/setup-project! workspace)]
    [workspace project]))

(defn- internal-resource?
  [resource]
  (let [proj-path (resource/proj-path resource)]
    (or (.startsWith proj-path "/builtins")
        (.startsWith proj-path "/_defold"))))

(def ^:private directory-resources #{"/" "/game.project" "/main" "/main/main.collection" "/lib_resource_project" "/lib_resource_project/simple.gui"})
(def ^:private scriptlib-resources #{"/scripts" "/scripts/main.script"})
(def ^:private imagelib1-resources #{"/images" "/images/paddle.png" "/images/pow.png"})
(def ^:private imagelib2-resources #{"/images" "/images/ball.png" "/images/pow.png"})

(defn- resource-paths [resources]
  (set (map resource/proj-path resources)))

(defn- workspace-resource-paths [workspace]
  (resource-paths (->> (g/node-value workspace :resource-list)
                       (remove internal-resource?))))

(deftest libraries-skipped-by-default
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup))]
        (is (= (workspace-resource-paths workspace) directory-resources))))))

(deftest only-load-specified-libraries
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace) (set/union directory-resources imagelib1-resources)))
        (test-util/set-cached-project-dependencies! workspace [imagelib2-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace) (set/union directory-resources imagelib2-resources)))
        (test-util/set-cached-project-dependencies! workspace [scriptlib-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace) (set/union directory-resources scriptlib-resources)))
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri scriptlib-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace) (set/union directory-resources imagelib1-resources scriptlib-resources)))))))

(deftest skip-colliding-libraries
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri imagelib2-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace)
               (clojure.set/union directory-resources imagelib1-resources)))))))

(deftest skip-bad-lib-uris []
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace projec†] (log/without-logging (setup))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri bogus-uri])
        (workspace/resource-sync! workspace)
        (is (= (workspace-resource-paths workspace)
               (clojure.set/union directory-resources imagelib1-resources)))))))

(deftest resource-sync!-diff
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup-scratch))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri])
        (let [il1-diff (workspace/resource-sync! workspace)]
          (is (= (resource-paths (:added il1-diff)) imagelib1-resources))
          (is (empty? (:removed il1-diff)))
          (is (empty? (:changed il1-diff))))
        (test-util/set-cached-project-dependencies! workspace [])
        (let [remove-il1-diff (workspace/resource-sync! workspace)]
          (is (empty? (:added remove-il1-diff)))
          (is (= (resource-paths (:removed remove-il1-diff)) imagelib1-resources))
          (is (empty? (:changed remove-il1-diff))))
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri])
        (workspace/resource-sync! workspace)
        (let [project-directory (workspace/project-directory workspace)]
          ;; this fakes having downloaded a different version of the library
          (test-support/touch-until-new-mtime (test-support/library-file project-directory imagelib1-uri "")))
        (let [update-il1-diff (workspace/resource-sync! workspace)]
          (is (empty? (:added update-il1-diff)))
          (is (empty? (:removed update-il1-diff)))
          (is (= (resource-paths (:changed update-il1-diff)) imagelib1-resources)))))))

(defn- sync-proj-paths! [workspace]
  (coll/update-vals (workspace/resource-sync! workspace)
                    #(mapv resource/proj-path %)))

;; A sync during an atomic save must ignore the temporary sibling. Otherwise
;; the workspace retains a missing resource after the sibling is renamed.
(deftest resource-sync-during-atomic-write-test
  (test-util/with-temp-project-content
    {"/custom/data.txt" "original"
     "/custom/notes.tmp" "notes"
     "/custom/.defold-settings" "settings"
     "/custom/.defold-assets.tmp/asset.txt" "asset"}
    (let [target (path/of project-path "custom" "data.txt")
          earlier (- (path/last-modified-ms target) 60000)]
      (path/atomic-write! target
        (fn sync-during-write! [output-stream]
          (spit output-stream "updated")
          (is (= {:added [] :removed [] :changed []}
                 (sync-proj-paths! workspace)))))
      (path/set-last-modified-ms! target earlier)
      (is (= {:added [] :removed [] :changed ["/custom/data.txt"]}
             (sync-proj-paths! workspace)))
      (doseq [proj-path ["/custom/notes.tmp"
                         "/custom/.defold-settings"
                         "/custom/.defold-assets.tmp/asset.txt"]]
        (is (some? (workspace/find-resource workspace proj-path)) proj-path)))))

;; Changing a directory's timestamp alone must leave the snapshot unchanged.
;; A subsequent edit inside it should report only the modified file.
(deftest directory-modification-time-test
  (test-util/with-temp-project-content {"/scripts/player.script" "print(1)"}
    (let [directory (path/of project-path "scripts")
          script (path/of directory "player.script")
          earlier (- (path/last-modified-ms directory) 60000)]
      (path/set-last-modified-ms! directory earlier)
      (is (resource-watch/empty-diff? (workspace/resource-sync! workspace)))
      (spit script "print(2)")
      (path/set-last-modified-ms! script earlier)
      (path/set-last-modified-ms! directory (- earlier 60000))
      (is (= {:added [] :removed [] :changed ["/scripts/player.script"]}
             (sync-proj-paths! workspace))))))

;; Empty directories have no children to signal their creation, rename or
;; deletion. Each change must still appear in the workspace diff.
(deftest empty-directory-changes-test
  (test-util/with-temp-project-content {}
    (let [original (path/of project-path "empty")
          renamed (path/of project-path "renamed")]
      (path/create-directory! original)
      (is (= {:added ["/empty"] :removed [] :changed []}
             (sync-proj-paths! workspace)))
      (path/move! original renamed)
      (is (= {:added ["/renamed"] :removed ["/empty"] :changed []}
             (sync-proj-paths! workspace)))
      (path/delete! renamed)
      (is (= {:added [] :removed ["/renamed"] :changed []}
             (sync-proj-paths! workspace))))))

;; A file and a directory at the same proj-path must have distinct versions
;; even when their filesystem modification times are identical.
(deftest file-directory-replacement-test
  (test-util/with-temp-project-content {"/player.script" "print(1)"}
    (let [entry (path/of project-path "player.script")
          timestamp (path/last-modified-ms entry)]
      (path/delete! entry)
      (path/create-directory! entry)
      (path/set-last-modified-ms! entry timestamp)
      (is (= {:added [] :removed ["/player.script"] :changed []}
             (sync-proj-paths! workspace)))
      (is (= :folder (resource/source-type (workspace/find-resource workspace "/player.script"))))
      (path/delete! entry)
      (spit entry "print(2)")
      (path/set-last-modified-ms! entry timestamp)
      (is (= {:added ["/player.script"] :removed [] :changed []}
             (sync-proj-paths! workspace)))
      (is (= :file (resource/source-type (workspace/find-resource workspace "/player.script")))))))

(defn- read-bytes [resource]
  (with-open [is (io/input-stream resource)]
    (vec (IOUtils/toByteArray is))))

(deftest exchange-of-zipresource-updates-corresponding-resource-node
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri])
        (workspace/resource-sync! workspace)
        (let [lib1-pow (project/get-resource-node project "/images/pow.png")
              lib1-pow-resource (g/node-value lib1-pow :resource)]
          (is (not (g/error? lib1-pow-resource)))
          (test-util/set-cached-project-dependencies! workspace [imagelib2-uri])
          (workspace/resource-sync! workspace)
          (let [lib2-pow (project/get-resource-node project "/images/pow.png")
                lib2-pow-resource (g/node-value lib2-pow :resource)]
            (is (= lib1-pow lib2-pow))
            (is (not= lib1-pow-resource lib2-pow-resource))
            (is (not= (read-bytes lib1-pow-resource) (read-bytes lib2-pow-resource)))))))))

(deftest delete-of-zipresource-marks-corresponding-resource-node-defective
  (with-clean-system
    (test-util/with-project-default-library-directory
      (let [[workspace project] (log/without-logging (setup))]
        (test-util/set-cached-project-dependencies! workspace [imagelib1-uri])
        (workspace/resource-sync! workspace)
        (let [lib1-paddle (project/get-resource-node project "/images/paddle.png")]
          (is (not (g/error? (g/node-value lib1-paddle :size))))
          (test-util/set-cached-project-dependencies! workspace [imagelib2-uri])
          (workspace/resource-sync! workspace)
          (is (g/error? (g/node-value lib1-paddle :size)))))))) ; removed, should emit errors

(deftest project-with-reserved-directories-can-still-be-loaded
  (binding [*project-path* "test/resources/reserved_files_project"]
    (with-clean-system
      (test-util/with-project-default-library-directory
        (let [[workspace project] (log/without-logging (setup))]
          (is (not (= nil (project/get-resource-node project "/present.script"))))
          (is (= nil (project/get-resource-node project "/.internal/hidden_internal.script")))
          (is (= nil (project/get-resource-node project "/builtins/hidden_builtins.script")))
          (is (= nil (project/get-resource-node project "/build"))))))))
