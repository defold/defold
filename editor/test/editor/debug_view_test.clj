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

(ns editor.debug-view-test
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.console :as console]
            [editor.debug-view :as debug-view]
            [editor.debugging.dap :as dap]
            [editor.debugging.variables :as debugger-variables]
            [editor.defold-project :as project]
            [editor.engine :as engine]
            [editor.fs :as fs]
            [editor.handler :as handler]
            [editor.prefs :as prefs]
            [editor.targets :as targets]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.dap-util :as dap-util]
            [support.process-util :as process-util]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.http-server :as http-server]
            [util.http-server.types :as http-server.types])
  (:import [java.io ByteArrayOutputStream]
           [java.nio.charset StandardCharsets]
           [java.util Collection]
           [java.util.concurrent LinkedBlockingQueue]
           [javafx.scene Scene]
           [javafx.scene.control ListView TextField TreeItem TreeView]
           [javafx.scene.input KeyCode KeyEvent]
           [javafx.scene.layout StackPane]
           [javafx.stage Stage]
           [org.luaj.vm2.lib.jse JsePlatform]))

(set! *warn-on-reflection* true)

(g/defnode ConsoleStreamView
  (property resource-node g/NodeID))

(g/defnode BreakpointSource
  (property breakpoints project/Breakpoints))

(defn- await-state! [changes predicate]
  (loop []
    (when-not (ui/run-now (predicate))
      (.take ^LinkedBlockingQueue changes)
      (recur))))

;; Start and replacement convert enabled editor breakpoints to DAP lines and
;; conditions. Debugger panes appear on pause and hide on Continue while still
;; attached. Invalidation refreshes the selected frame. Detach ends the session.
(deftest debugger-session-lifecycle-test
  (test-support/with-clean-system
    (let [workspace (workspace/make-workspace "test/resources/empty_project" {} {} nil)
          project (g/make-node! project/Project :workspace workspace)
          script (workspace/file-resource workspace "/main.script")
          breakpoints (g/make-node! BreakpointSource
                        :breakpoints [{:resource script :row 4 :condition "x > 2" :enabled true}
                                      {:resource script :row 1 :enabled false}
                                      {:resource script :row 2 :condition " " :enabled true}])
          _ (g/transact (g/connect breakpoints :breakpoints project :breakpoints))
          changes (LinkedBlockingQueue.)
          pane-requests (atom [])
          ^ListView call-stack (ui/run-now (ListView.))
          ^TreeView variables (ui/run-now (debugger-variables/make-view!))
          view (g/make-node! debug-view/DebugView
                 :call-stack-view call-stack
                 :variables-view variables
                 :state-changed-fn (fn state-changed! [panes]
                                     (when panes
                                       (swap! pane-requests conj panes))
                                     (.add changes true)))

          pane-definitions (debug-view/pane-definitions view)

          visible-pane-ids
          (fn visible-pane-ids []
            (g/with-auto-evaluation-context evaluation-context
              (coll/into-> pane-definitions #{}
                (keep (fn [{:keys [id content]}]
                        (when (content {:evaluation-context evaluation-context})
                          id))))))]
      (dap-util/with-server
        (fn [{:keys [command arguments] :as request} _ out _]
          (case command
            "threads" (dap-util/respond! out request {:threads [{:id 7 :name "Lua"}]})
            "pause" (do (dap-util/respond! out request {}) (dap-util/event! out "stopped" {:threadId 7}))
            "stackTrace" (dap-util/respond! out request {:stackFrames [{:id 42 :name "update" :line 5}
                                                                       {:id 99 :name "caller" :line 9}]})
            "scopes" (dap-util/respond! out request {:scopes [{:name "Locals" :variablesReference (:frameId arguments)}]})
            "variables" (dap-util/respond! out request {:variables [{:name "frame" :value (str (:variablesReference arguments)) :variablesReference 0}]})
            "evaluate" (do (dap-util/event! out "invalidated" {:areas ["variables"]}) (dap-util/respond! out request {}))
            "continue" (do (dap-util/respond! out request {}) (dap-util/event! out "continued" {:threadId 7}))))
        (debug-view/start-debugger! view project {:address "127.0.0.1" :debugger-port port} false)
        (let [first-session (debug-view/current-session view)]
          (try
            (await-state! changes #(= :running (dap/status first-session)))
            (is (= #{} (visible-pane-ids)))
            (is (= [{:line 3} {:line 5 :condition "x > 2"}]
                   (get-in (coll/first-where #(= "setBreakpoints" (:command %)) @requests) [:arguments :breakpoints])))
            (is (false? (get-in (coll/first-where #(= "attach" (:command %)) @requests) [:arguments :stopOnEntry])))
            (dap/control! first-session "pause")
            (await-state! changes #(g/with-auto-evaluation-context ec (debug-view/suspended? view ec)))
            (testing "Connecting only reveals Console until execution suspends"
              (is (= [[:console] [:call-stack :variables :console]] @pane-requests)))
            (is (= #{:call-stack :variables} (visible-pane-ids)))
            (ui/run-now
              (g/node-value view :update-call-stack)
              (is (= [42] (mapv :id (ui/selection call-stack)))))
            (doseq [frame-id [42 99]]
              (ui/run-now (ui/select! call-stack (coll/first-where #(= frame-id (:id %)) (ui/items call-stack))))
              (dap/evaluate! first-session frame-id "refresh")
              (dap-util/await-ui!
                variables
                #(when-let [^TreeItem item (some-> (.getRoot variables) .getChildren first)]
                   (= (str frame-id) (:value (.getValue item))))))
            (dap/control! first-session "continue")
            (await-state! changes #(not (g/with-auto-evaluation-context ec (debug-view/suspended? view ec))))
            (is (identical? first-session (debug-view/current-session view)))
            (is (= #{} (visible-pane-ids)))
            (g/set-property! breakpoints :breakpoints [{:resource script :row 9 :enabled true}])
            (dap-util/with-server
              (fn [request _ out _] (dap-util/respond! out request {}))
              (dap-util/await! (debug-view/start-debugger! view project {:address "127.0.0.1" :debugger-port port} true))
              (let [next-session (debug-view/current-session view)]
                (try
                  (await-state! changes #(= :running (dap/status next-session)))
                  (is (= [{:line 10}]
                         (get-in (coll/first-where #(= "setBreakpoints" (:command %)) @requests) [:arguments :breakpoints])))
                  (is (not (identical? first-session next-session)))
                  (is (= :closed (dap/status first-session)))
                  (is (identical? next-session (debug-view/current-session view)))
                  (dap-util/await! (debug-view/detach! view))
                  (await-state! changes #(nil? (debug-view/current-session view)))
                  (is (= :closed (dap/status next-session)))
                  (finally (dap/close! next-session)))))
            (finally
              (dap/close! first-session)
              (ui/run-now (debugger-variables/clear! variables nil)))))))))

;; A connecting debugger re-reads launched-target metadata when the listener
;; port arrives later, rather than retaining the initial portless target.
(deftest late-debugger-port-test
  (test-support/with-clean-system
    (let [workspace (workspace/make-workspace "test/resources/empty_project" {} {} nil)
          prefs (test-util/make-test-prefs)
          project (g/make-node! project/Project :workspace workspace)
          changes (LinkedBlockingQueue.)
          view (g/make-node! debug-view/DebugView :state-changed-fn (fn [_] (.add changes true)))
          ^Stage stage (ui/run-now (doto (Stage.) (.setScene (Scene. (StackPane.)))))]
      (try
        (process-util/with-child-process {} '(.read System/in) []
          (binding [ui/*main-stage* (atom stage)]
            (let [target (targets/add-launched-target! prefs 0 {:process process :address "127.0.0.1"})
                  removed (promise)
                  cancel-watch (targets/when-url-or-removed (:id target) #(deliver removed %))]
              (try
                (is (= target (targets/selected-target prefs)))
                (dap-util/with-server
                  (fn [request _ out _] (dap-util/respond! out request {}))
                  (debug-view/start-debugger! view project target false)
                  (let [session (debug-view/current-session view)]
                    (try
                      (is (= :connecting (dap/status session)))
                      (targets/update-launched-target! target
                                                       (engine/parse-launched-target-info
                                                         (str "Lua DAP debugger port: " port)))
                      (await-state! changes #(= :running (dap/status session)))
                      (is (identical? session (debug-view/current-session view)))
                      (finally (dap/close! session)))))
                (finally
                  (targets/kill-launched-target! target)
                  (.waitFor process)
                  (try
                    (is (nil? @removed))
                    (is (nil? (targets/selected-target prefs)))
                    (finally (cancel-watch))))))))
        (finally
          (ui/run-now (.close stage)))))))

;; A newer start or detach supersedes a pending replacement before it connects,
;; and both operations complete without failure or an unwanted debugger session.
(deftest superseded-debugger-start-test
  (doseq [action [:start :detach]]
    (testing (str "Superseded by " action)
      (test-support/with-clean-system
        (let [workspace (workspace/make-workspace "test/resources/empty_project" {} {} nil)
              project (g/make-node! project/Project :workspace workspace)
              changes (LinkedBlockingQueue.)
              view (g/make-node! debug-view/DebugView :state-changed-fn (fn [_] (.add changes true)))]
          (dap-util/with-server
            (fn [request _ out _] (dap-util/respond! out request {}))
            (debug-view/start-debugger! view project {:address "127.0.0.1" :debugger-port port} false)
            (let [old-session (debug-view/current-session view)]
              (try
                (await-state! changes #(= :running (dap/status old-session)))
                (is (= 1 (count (filterv #(= "initialize" (:command %)) @requests))))
                (dap-util/with-server
                  (fn [request _ out _] (dap-util/respond! out request {}))
                  (let [target {:address "127.0.0.1" :debugger-port port}
                        operations
                        ;; Both actions run in one FX invocation, so the earlier
                        ;; replacement cannot run its queued connection callback
                        ;; yet.
                        (ui/run-now
                          (let [first-start (debug-view/start-debugger! view project target false)]
                            [first-start
                             (case action
                               :start (debug-view/start-debugger! view project target true)
                               :detach (debug-view/detach! view))]))]
                    (try
                      (run! dap-util/await! operations)
                      (is (= :closed (dap/status old-session)))
                      (case action
                        :start
                        (do
                          (await-state! changes #(let [session (debug-view/current-session view)]
                                                   (and session
                                                        (not (identical? old-session session))
                                                        (= :running (dap/status session)))))
                          (is (true? (get-in (coll/first-where #(= "attach" (:command %)) @requests)
                                             [:arguments :stopOnEntry])))
                          (is (= 1 (count (filterv #(= "initialize" (:command %)) @requests)))))
                        :detach
                        (do
                          (await-state! changes #(nil? (debug-view/current-session view)))
                          (is (nil? (debug-view/current-session view)))
                          (is (= [] @requests))))
                      (finally
                        (when-let [session (debug-view/current-session view)]
                          (dap/close! session))))))
                (finally
                  (dap/close! old-session)
                  ;; Closing leaves UI callbacks queued after tasks finish.
                  (ui/run-now nil))))))))))

;; Prompt evaluation uses the selected frame during selection notifications, and
;; the public console stream contains the evaluated table's formatted result.
(deftest table-evaluation-prompt-test
  (test-support/with-clean-system
    (console/clear-console!)
    (let [evaluating (LinkedBlockingQueue.)
          lines (LinkedBlockingQueue.)
          console-node (g/make-node! console/ConsoleNode)
          console-view (g/make-node! ConsoleStreamView :resource-node console-node)
          response ((get-in (console/routes console-view) ["/console/stream" "GET"]) {})
          out (proxy [ByteArrayOutputStream] []
                (flush []
                  (run! #(.add lines %) (string/split-lines (.toString ^ByteArrayOutputStream this StandardCharsets/UTF_8)))
                  (.reset ^ByteArrayOutputStream this)))
          stream (.start (Thread/ofVirtual)
                         ^Runnable
                         (fn []
                           (try
                             (http-server.types/connection-write! (:body response) out)
                             (catch InterruptedException _))))]
      (try
        (console/append-console-line! "stream-ready")
        (is (= "stream-ready" (dap-util/take-event! lines)))
        (dap-util/with-adapter
          "/project"
          {}
          (fn [{:keys [command arguments] :as request} _ out _]
            (case command
              "evaluate" (if (= "stop" (:expression arguments))
                           (do (dap-util/event! out "stopped" {:threadId 7}) (dap-util/respond! out request {}))
                           (.add evaluating [request out]))
              "variables" (do
                            (is (= 1 (:variablesReference arguments)))
                            (dap-util/respond! out request {:variables [{:name "answer" :value "42" :variablesReference 0}]}))))
          (dap/evaluate! session nil "stop")
          (dap-util/take-event! events)
          (let [^ListView call-stack (ui/run-now (ListView.))
                ^TextField prompt (ui/run-now (TextField.))
                view (g/make-node! debug-view/DebugView :debug-session session :call-stack-view call-stack)]
            (ui/run-now
              (debug-view/setup-prompt-field! view prompt)
              (ui/observe-selection call-stack
                                    (fn [_ frames]
                                      (when (pos? (count frames))
                                        (.setText prompt "{answer = 42}")
                                        (.fireEvent prompt (KeyEvent. KeyEvent/KEY_PRESSED "" "" KeyCode/ENTER false false false false))))))
            (doseq [[frames frame-id] [[[{:id 42} {:id 43}] 42]
                                       [[{:id 99} {:id 100}] 99]
                                       [[{:id 99} {:id 100}] 100]]]
              (ui/run-now
                (.setAll (.getItems call-stack) ^Collection frames)
                (ui/select! call-stack {:id frame-id}))
              (let [[request out] (dap-util/take-event! evaluating)]
                (is (= {:expression "{answer = 42}" :context "repl" :frameId frame-id} (:arguments request)))
                (ui/run-now
                  (is (= "" (.getText prompt)))
                  (is (= ["{answer = 42}"] (g/node-value view :evaluation-history))))
                (dap-util/respond! out request {:result "table: result" :variablesReference 1})
                (is (= ["{answer = 42}" "{ -- table: result" "  answer = 42" "}"]
                       (mapv (fn [_] (dap-util/take-event! lines)) (range 4))))))))
        (finally
          (.interrupt stream)
          (.join stream)
          (console/clear-console!))))))

;; UI-thread cancellation is rejected before mutating an active real session.
(deftest debugger-thread-affinity-test
  (dap-util/with-adapter
    "/project"
    {}
    (fn [request _ out _] (dap-util/respond! out request {}))
    (is (thrown? AssertionError (ui/run-now (dap/close! session))))
    (is (thrown? AssertionError (ui/run-now (dap/disconnect! session))))
    (is (= :running (dap/status session)))))

;; Execute the shipped Lua scripts to verify per-instance ports and remote
;; binding, and ensure discovery reports the returned port of an existing
;; listener.
(deftest attach-startup-script-test
  (doseq [[filename expected-address] [["start.lua" "nil"]
                                       ["start_remote.lua" "0.0.0.0"]]]
    (let [globals (JsePlatform/standardGlobals)
          source (slurp (io/file "bundle-resources/_defold/debugger" filename))]
      (.call (.load globals (str "sys = {get_config_int = function() return 3 end}\n"
                                 "debugger = {start = function(port, address)\n"
                                 "  requested_port, requested_address = port, address\n"
                                 "  return 49152\n"
                                 "end}\n"
                                 "print = function(value) output = value end\n"
                                 source)))
      (is (= 8175 (.toint (.get globals "requested_port"))))
      (is (= expected-address (.tojstring (.get globals "requested_address"))))
      (is (= 49152 (:debugger-port (engine/parse-launched-target-info (.tojstring (.get globals "output")))))))))

;; A failed reset-marker write must still clear preferences and resize the
;; active player to the current project dimensions.
(deftest reset-resolution-with-unwritable-state-test
  (test-support/with-clean-system
    (let [directory (fs/create-temp-directory! "window-state-reset-failure")
          settings (test-util/make-test-prefs)
          workspace (workspace/make-workspace directory {} {} nil)
          project (g/make-node! project/Project :workspace workspace)
          project-settings (project/settings project)
          previous-target (targets/selected-target settings)
          resized (atom nil)]
      (try
        (fs/create-directories! (io/file directory ".internal"))
        ;; A regular file in place of the directory makes persistence fail on
        ;; every platform, regardless of permission bits or test privileges.
        (spit (io/file directory ".internal" "window-state") "blocked")
        (prefs/set! settings [:run :simulated-resolution] {:width 501 :height 351})
        (prefs/set! settings [:run :simulate-rotated-device] true)
        (with-open [server (http-server/start!
                             (fn handle-resize [{:keys [body method path]}]
                               (let [resize (json/read-str (slurp body) :key-fn keyword)]
                                 (reset! resized [method path (:width resize) (:height resize)]))
                               (http-server/json-response {:operation_id "r1" :state "queued"}
                                                          202 {"location" "/window/resize/r1"}))
                             :host "127.0.0.1")]
          (targets/select-target! settings {:id "reset-resolution-test"
                                            :url (http-server/local-url server)})
          (let [command
                (handler/active
                  :run.reset-resolution
                  [(handler/->context :global {:project project
                                               :workspace workspace
                                               :prefs settings})])]
            (is command)
            (log/without-logging
              (handler/run command))))
        (is (nil? (prefs/get settings [:run :simulated-resolution])))
        (is (false? (prefs/get settings [:run :simulate-rotated-device])))
        (is (= ["POST" "/window/resize"
                (get project-settings ["display" "width"])
                (get project-settings ["display" "height"])]
               @resized))
        (is (= "blocked" (slurp (io/file directory ".internal" "window-state"))))
        (finally
          (targets/select-target! settings previous-target)
          (fs/delete-directory! directory))))))
