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

(ns integration.script-test
  (:require [clojure.java.io :as io]
            [clojure.string :as str]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.build :as build]
            [editor.code-completion :refer :all]
            [editor.defold-project :as project]
            [editor.localization :as localization]
            [editor.resource :as resource]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]))

(defn make-script-resource
  [workspace path code]
  (let [root-dir (workspace/project-directory workspace)]
    (test-util/make-fake-file-resource workspace (.getPath root-dir) (io/file root-dir path) (.getBytes code "UTF-8"))))

(deftest script-node-dependencies
  (test-util/with-loaded-project "test/resources/empty_project"
    (let [script-resource  (make-script-resource workspace "test.script"
                                                 "x = 42")
          module1-resource (make-script-resource workspace "module1.lua"
                                                 "y = 4711")
          module2-resource (make-script-resource workspace "module2.lua"
                                                 "z = 11")
          project          (test-util/setup-project! workspace [script-resource module1-resource module2-resource])
          script-node      (project/get-resource-node project script-resource)]
      (testing "are empty when no modules have been required"
        (is (not (g/error? (g/node-value script-node :build-targets))))
        (is (empty? (:dynamic-deps (first (g/node-value script-node :build-targets))))))
      (testing "are added when a module is required"
        (test-util/set-code-editor-source! script-node "local x = require('module1')")
        (is (not (g/error? (g/node-value script-node :build-targets))))
        (is (= (:dynamic-deps (first (g/node-value script-node :build-targets)))
               [(resource/proj-path module1-resource)])))
      (testing "are updated when a requirements change"
        (test-util/set-code-editor-source! script-node "local x = require('module1')\nlocal y = require('module2')")
        (is (not (g/error? (g/node-value script-node :build-targets))))
        (is (= (set (:dynamic-deps (first (g/node-value script-node :build-targets))))
               #{(resource/proj-path module1-resource)
                 (resource/proj-path module2-resource)})))
      (testing "are updated when a required module is no longer required"
        (test-util/set-code-editor-source! script-node "local x = require('module2')")
        (is (not (g/error? (g/node-value script-node :build-targets))))
        (is (= (:dynamic-deps (first (g/node-value script-node :build-targets)))
               [(resource/proj-path module2-resource)])))
      (testing "are removed when a module is no longer required"
        (test-util/set-code-editor-source! script-node "local x = 4711")
        (is (not (g/error? (g/node-value script-node :build-targets))))
        (is (empty? (:dynamic-deps (first (g/node-value script-node :build-targets))))))
      (testing "ignores invalid requires"
        (test-util/set-code-editor-source! script-node "require \"\"")
        (test-util/set-code-editor-source! script-node "require \"\"\"\"")
        (test-util/set-code-editor-source! script-node "require \"a.b.c\"\"")))))

;; Scanning a script leaves it unmaterialized. Cached classifications survive
;; unrelated changes and follow edits to require calls.
(deftest cached-script-dependency-classifications-test
  (test-util/with-temp-project-content
    {"/script.lua" "require 'other'"}
    (let [script (test-util/resource-node project "/script.lua")
          classifications (g/node-value script :dependency-classifications)]
      (is (= {"/other.lua" #{:dependency}} classifications))
      (is (g/shell-node? (g/node-by-id script)))
      (test-util/write-file-resource! workspace "/unrelated.txt" "")
      (workspace/resource-sync! workspace)
      (is (identical? classifications (g/node-value script :dependency-classifications)))
      (is (g/shell-node? (g/node-by-id script)))
      (test-util/set-code-editor-source! script "require 'replacement'")
      (is (= {"/replacement.lua" #{:dependency}} (g/node-value script :dependency-classifications))))))

(defn- lines [& args] (str (str/join "\n" args) "\n"))

;; Unset resource properties have an empty string as their default. Scanning
;; must skip them while retaining dependencies on explicitly named resources.
(deftest script-property-dependency-classifications-test
  (test-util/with-temp-project-content
    {"/test.script" (lines "go.property('unset', resource.atlas())"
                           "go.property('empty', resource.atlas(''))"
                           "go.property('named', resource.atlas('/named.atlas'))")}
    (let [node-id (test-util/resource-node project "/test.script")
          read-opts (workspace/make-read-opts (g/now) workspace)
          resource (workspace/find-resource workspace "/test.script")
          expected {"/named.atlas" #{:dependency}}

          node-load-info
          (project/read-node-load-info read-opts node-id resource)]
      (is (= expected (:dependency-classifications node-load-info)))
      (is (= expected (g/node-value node-id :dependency-classifications))))))

(deftest inexact-require-casing-produces-build-error
  (test-util/with-loaded-project "test/resources/empty_project"
    (let [script-resource  (make-script-resource workspace "test.script"
                                                 (lines "local a = require(\"MODULE\")"))
          module-resource  (make-script-resource workspace "module.lua"
                                                 (lines "local M = {}"
                                                        "function M.f1() end"
                                                        "function M.f2() end"
                                                        "return M"))
          project          (test-util/setup-project! workspace [module-resource script-resource])
          script-node      (project/get-resource-node project script-resource)
          build-targets    (build/resolve-node-dependencies script-node project)
          error-message    (some :message (tree-seq :causes :causes build-targets))]
      (is (g/error? build-targets))
      (is (= (localization/message "error.resource-not-found" {"resource" "/MODULE.lua"}) error-message)))))
