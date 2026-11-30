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

(ns integration.async-evaluation-test
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.async :as ea]
            [editor.console :as console]
            [editor.curve-view :as curve-view]
            [editor.defold-project :as project]
            [editor.disk :as disk]
            [editor.editor-extensions.actions :as actions]
            [editor.editor-extensions.graph :as graph]
            [editor.editor-extensions.runtime :as rt]
            [editor.gui :as gui]
            [editor.pipeline.bob :as bob]
            [editor.prefs :as prefs]
            [editor.progress :as progress]
            [editor.scene :as scene]
            [editor.scene-tools :as scene-tools]
            [editor.ui :as ui]
            [editor.view :as view]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.node :as in]
            [support.test-support :refer [with-clean-system]])
  (:import [java.nio.file Path]
           [java.util.concurrent CompletableFuture]))

(set! *warn-on-reflection* true)

(use-fixtures :each
  (fn with-ui-system [f]
    (with-clean-system {:on-system-thread? ui/on-ui-thread?}
      (f))))

(g/defnode LayoutTestNode
  (property trivial-gui-scene-info g/Any (default {:current-layout "Landscape"}))
  (property layout->prop->override g/Any (default {})))

;; A background exception closes the evaluation-context before a commit reaches
;; the UI thread.
(deftest failed-async-evaluation-closes-evaluation-context-test
  (let [result @(future
                  (try
                    (ea/with-auto-evaluation-context evaluation-context
                      (is (some? @(:basis-ref evaluation-context)))
                      (throw (ex-info "Expected evaluation failure" {})))
                    (catch Exception error
                      (.getMessage error))))]
    (is (= "Expected evaluation failure" result))
    (is (zero? (g/evaluation-context-count)))))

;; Interrupting a worker waiting for a queued commit must leave the
;; evaluation-context open for the UI thread to publish the evaluated value.
(deftest interrupted-commit-wait-test
  (let [node-id
        (ui/run-now
          (let [[node-id] (g/take-node-ids 1)]
            (g/transact
              (g/add-node
                (g/construct-shell LayoutTestNode {:_node-id node-id}
                  (fn materialize-layout [_self _evaluation-context]
                    {:tx-data []}))))
            node-id))

        evaluated (promise)
        stopped (promise)]
    (ui/run-now
      (let [worker
            (future
              (try
                (ea/with-auto-evaluation-context! evaluation-context
                  (g/node-value node-id :layout->prop->override evaluation-context)
                  (deliver evaluated evaluation-context))
                (finally
                  (deliver stopped true))))

            evaluation-context (deref evaluated 10000 nil)]
        (future-cancel worker)
        (is (true? (deref stopped 10000 false)))
        (is (some? (some-> evaluation-context :basis-ref deref)))
        (is (= 1 (g/evaluation-context-count)))))
    (ui/run-now
      (is (zero? (g/evaluation-context-count)))
      (is (not (in/shell-node? (g/node-by-id node-id)))))))

;; A cancelled Lua continuation never acquires a new evaluation-context.
;; The UI thread still commits and closes the previous evaluation-context.
(deftest cancelled-lua-continuation-test
  (let [resumed (promise)

        runtime
        (rt/make :env {"suspend" (rt/suspendable-lua-fn [_] (deliver resumed true) nil)})

        script (rt/bind runtime (rt/read "suspend()"))]
    (ui/run-now
      (let [^CompletableFuture invocation
            @(future (rt/invoke-suspending runtime script))]
        (is (.cancel invocation false))
        (is (= 1 (g/evaluation-context-count)))))
    (ui/run-now
      (is (zero? (g/evaluation-context-count)))
      (is (not (realized? resumed))))))

;; Lua failures must release owned evaluation-contexts, including the one
;; acquired when a coroutine resumes after suspension.
(deftest failed-lua-evaluation-closes-evaluation-context-test
  (let [runtime (rt/make :env {"suspend" (rt/suspendable-lua-fn [_] nil)})
        failing-script (rt/bind runtime (rt/read "error('Expected Lua failure')"))
        failing-coroutine (ui/run-now
                            (->> (rt/read "return function() suspend() error('Expected Lua failure') end")
                                 (rt/bind runtime)
                                 (rt/invoke-immediate-1 runtime)))]
    (is (thrown? Exception (ui/run-now (rt/invoke-immediate-1 runtime failing-script))))
    (is (zero? (g/evaluation-context-count)))
    (is (thrown? Exception @(rt/invoke-suspending-1 runtime failing-coroutine)))
    (is (zero? (g/evaluation-context-count)))
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (is (thrown? Exception
                   (rt/invoke-immediate-1 runtime {:evaluation-context evaluation-context} failing-script)))
      (is (some? @(:basis-ref evaluation-context)))
      (is (= 1 (g/evaluation-context-count))))))

;; Closing a scene or curve view during a drag must release the controller's
;; snapshot even though no mouse-release event reaches it.
(deftest disposing-view-closes-drag-evaluation-context-test
  (doseq [[view-type controller-type property wrap-evaluation-context]
          [[scene/SceneView scene-tools/ToolController :drag-start-state
            (fn drag-state [evaluation-context] {:initial-evaluation-context evaluation-context})]
           [curve-view/CurveView curve-view/CurveController :initial-evaluation-context atom]]]
    (ui/run-now
      (let [view (g/make-node! view-type)
            controller (g/make-node! controller-type)
            evaluation-context (g/make-evaluation-context)]
        (g/transact {:undoable false}
          [(g/set-property controller property (wrap-evaluation-context evaluation-context))
           (g/connect controller :evaluation-context view :disposed-evaluation-contexts)])
        (is (= 1 (g/evaluation-context-count)))
        (scene/dispose-scene-view! view)
        (is (nil? @(:basis-ref evaluation-context)))
        (is (zero? (g/evaluation-context-count)))))))

;; GUI reset steps can be generated by editor scripts on a worker. Their graph
;; reads must wait for the transaction context, including shell materialization.
(deftest background-gui-property-reset-test
  (doseq [reset-property [gui/basic-layout-property-clear-in-current-layout
                          (partial gui/layout-property-edit-type-clear-in-current-layout nil)
                          (partial gui/layout-property-edit-type-clear-in-current-layout
                                   (fn property-changes [_evaluation-context _node-id prop-kw _old _new]
                                     {prop-kw nil}))]]
    (let [shell (ui/run-now
                  (let [[shell] (g/take-node-ids 1)]
                    (g/transact
                      (g/add-node
                        (g/construct-shell LayoutTestNode {:_node-id shell}
                          (fn materialize-node [self _evaluation-context]
                            {:tx-data (g/set-property self :layout->prop->override {"Landscape" {:value 7}})}))))
                    shell))]
      (ui/run-now
        (let [basis (g/now)
              tx-data (deref (future (reset-property shell :value)) 10000 ::timed-out)]
          (is (identical? basis (g/now)))
          (g/transact tx-data)
          (is (not (in/shell-node? (g/node-by-id (g/now) shell))))
          (is (nil? (get-in (g/raw-property-value (g/now) shell :layout->prop->override)
                            ["Landscape" :value]))))))))

;; Console HTTP requests evaluate on the server thread and must defer shell
;; materializations to the UI thread instead of using an implicit
;; evaluation-context.
(deftest console-request-materialization-test
  (let [[console-node request-handler]
        (ui/run-now
          (let [[console-node] (g/take-node-ids 1)
                console-view (g/make-node! view/WorkbenchView)]
            (g/transact
              [(g/add-node
                 (g/construct-shell console/ConsoleNode {:_node-id console-node}
                   (fn materialize-console [self _evaluation-context]
                     {:tx-data (g/set-property self :lines ["Background read"])})))
               (g/connect console-node :_node-id console-view :resource-node)])
            [console-node (get-in (console/routes console-view) ["/console" "GET"])]))]
    (ui/run-now
      (let [basis (g/now)
            response (deref (future (request-handler {})) 10000 ::timed-out)]
        (is (= 200 (:status response)))
        (is (= {"lines" ["Background read"] "regions" []}
               (json/read-str (String. ^bytes (:body response) "UTF-8"))))
        (is (identical? basis (g/now)))))
    (ui/run-now
      (is (= ["Background read"] (g/raw-property-value (g/now) console-node :lines))))))

;; Serving HTML5 builds must read unloaded project settings without committing
;; them from the HTTP thread or waiting for the UI queue to drain.
(deftest html5-request-materialization-test
  (let [[settings-node request-handler]
        (ui/run-now
          (let [workspace (test-util/setup-scratch-workspace! "test/resources/empty_project")
                project (test-util/setup-project! workspace)
                output-file (io/file (workspace/build-html5-path workspace) "__htmlLaunchDir" "Emptyproject" "index.html")]
            (io/make-parents output-file)
            (spit output-file "HTML5 response")
            [(project/get-resource-node project "/game.project")
             (get-in (bob/routes project) ["/html5/{*path}" "GET"])]))]
    (ui/run-now
      (is (in/shell-node? (g/node-by-id (g/now) settings-node)))
      (let [basis (g/now)
            response (deref (future (request-handler {:path-params {:path "index.html"}})) 10000 ::timed-out)]
        (is (= 200 (:status response)))
        (is (= "HTML5 response" (slurp (.toFile ^Path (:body response)))))
        (is (identical? basis (g/now)))))
    (ui/run-now
      (is (not (in/shell-node? (g/node-by-id (g/now) settings-node)))))))

;; A build's supplied evaluation-context must include shared build-server
;; settings, without a nested implicit evaluation-context committing them on the
;; background build thread.
(deftest html5-build-options-materialization-test
  (let [[project settings-node prefs]
        (ui/run-now
          (let [workspace (test-util/setup-scratch-workspace! "test/resources/empty_project")
                settings-file (io/file (workspace/project-directory workspace) "project.shared_editor_settings")]
            (spit settings-file "[extensions]\nbuild_server = https://build.example.com\n")
            (workspace/resource-sync! workspace)
            (let [project (test-util/setup-project! workspace)]
              [project
               (project/get-resource-node project "/project.shared_editor_settings")
               (prefs/make :scopes {:global (io/file (workspace/project-directory workspace) ".internal" "test.editor_settings")}
                           :schemas [:default])])))]
    (ui/run-now
      (is (in/shell-node? (g/node-by-id (g/now) settings-node)))
      (let [basis (g/now)
            options (deref (future
                             (ea/with-auto-evaluation-context evaluation-context
                               (bob/build-html5-bob-options project prefs evaluation-context)))
                           10000 ::timed-out)]
        (is (= "https://build.example.com" (get options "build-server")))
        (is (identical? basis (g/now)))))
    (ui/run-now
      (is (not (in/shell-node? (g/node-by-id (g/now) settings-node)))))))

;; Saving and reloading can be initiated by editor-script worker threads. Their
;; graph reads and plugin updates must obey the same UI-thread commit guard.
(deftest background-save-and-reload-test
  (let [[workspace project]
        (ui/run-now
          (let [workspace (test-util/setup-scratch-workspace! "test/resources/empty_project")]
            [workspace (test-util/setup-project! workspace)]))
        save-completed (promise)
        reload-completed (promise)]
    @(future
       (disk/async-save! progress/null-render-progress! progress/null-render-progress!
                         project/dirty-save-data project nil save-completed))
    (is (true? (deref save-completed 10000 ::timed-out)))
    @(future
       (disk/async-reload! progress/null-render-progress! workspace [] nil reload-completed))
    (is (true? (deref reload-completed 10000 ::timed-out)))))

;; Action completion must include prerequisite materializations. Otherwise, a
;; settings update can silently target a child that only exists in its
;; evaluation-context.
(deftest background-editor-actions-materialize-before-transacting-test
  (let [[project settings-node]
        (ui/run-now
          (let [workspace (test-util/setup-scratch-workspace! "test/resources/empty_project")
                project (test-util/setup-project! workspace)]
            [project (project/get-resource-node project "/game.project")]))
        rt (rt/make)
        lua-actions (rt/->lua [{:action "set"
                                :node_id "/game.project"
                                :property "project.title"
                                :value "Action title"}])]
    (is (in/shell-node? (g/node-by-id (g/now) settings-node)))
    @(actions/perform! lua-actions project {:rt rt})
    (ui/run-now
      (is (= "Action title" (get (g/node-value settings-node :settings-map) ["project" "title"]))))))

;; A completed Lua call must publish the nodes loaded by its final evaluation
;; segment, including after suspension, before a returned action uses their IDs.
(deftest suspending-lua-completion-materializes-returned-nodes-test
  (doseq [suspend-first [false true]]
    (let [[project gui-node]
          (ui/run-now
            (let [workspace (test-util/setup-scratch-workspace! "test/resources/editor_extensions/properties_project")
                  project (test-util/setup-project! workspace)]
              [project (project/get-resource-node project "/main/test.gui")]))
          rt (rt/make :env {"get_nodes" (rt/lua-fn [{:keys [evaluation-context]}]
                                          ((graph/ext-value-getter gui-node "nodes" project evaluation-context)))
                            "suspend" (rt/suspendable-lua-fn [_] nil)})
          lua-fn (ui/run-now
                   (->> (rt/read "return function(suspend_first)
                                    if suspend_first then
                                      suspend()
                                    end
                                    return {
                                      {
                                        action = 'set',
                                        node_id = get_nodes()[1],
                                        property = 'position',
                                        value = { 1, 2, 3 }
                                      }
                                    }
                                  end")
                        (rt/bind rt)
                        (rt/invoke-immediate-1 rt)))]
      (is (in/shell-node? (g/node-by-id (g/now) gui-node)))
      (let [lua-actions @(rt/invoke-suspending-1 rt lua-fn (rt/->lua suspend-first))
            child-id (-> (rt/->clj rt actions/actions-coercer lua-actions)
                         first :node_id graph/editor-lookup->node-id)]
        (is (some? (g/node-by-id (g/now) child-id)))
        @(actions/perform! lua-actions project {:rt rt})
        (ui/run-now
          (is (= [1 2 3] (g/node-value child-id :position))))))))
