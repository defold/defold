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

(ns integration.editor-extensions-test
  (:require [cljfx.api :as fx]
            [cljfx.plorer :as plorer]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.attachment :as attachment]
            [editor.cljfx-form-view :as cljfx-form-view]
            [editor.code.data :as data]
            [editor.code.view :as code-view]
            [editor.defold-project :as project]
            [editor.editor-extensions :as extensions]
            [editor.editor-extensions.coerce :as coerce]
            [editor.editor-extensions.graph :as graph]
            [editor.editor-extensions.node-types :as node-types]
            [editor.editor-extensions.panes :as ext.panes]
            [editor.editor-extensions.prefs-functions :as prefs-functions]
            [editor.editor-extensions.runtime :as rt]
            [editor.editor-extensions.server :as ext.server]
            [editor.editor-extensions.ui-components :as ui-components]
            [editor.editor-extensions.vm :as vm]
            [editor.future :as future]
            [editor.graph-util :as gu]
            [editor.graphics.types :as graphics.types]
            [editor.handler :as handler]
            [editor.html-view :as html-view]
            [editor.library :as library]
            [editor.os :as os]
            [editor.outline :as outline]
            [editor.outline-view :as outline-view]
            [editor.panes :as panes]
            [editor.pipeline.bob :as bob]
            [editor.prefs :as prefs]
            [editor.process :as process]
            [editor.progress :as progress]
            [editor.properties :as properties]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.resource-types :as resource-types]
            [editor.scene :as scene]
            [editor.ui :as ui]
            [editor.view :as view]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.diff :as diff]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.http-client :as http]
            [util.http-server :as http-server]
            [util.path :as path])
  (:import [clojure.lang IRef]
           [com.sun.javafx.stage WindowHelper]
           [internal.node ShellNode]
           [java.io StringWriter]
           [java.nio.file.attribute PosixFilePermission]
           [java.util.concurrent CompletableFuture TimeUnit]
           [java.util.regex Pattern]
           [java.util.zip ZipEntry]
           [javafx.scene Node Scene]
           [javafx.scene.control Button CheckBox Labeled MenuBar Tab TextField]
           [javafx.scene.layout Pane StackPane]
           [javafx.stage Stage]
           [org.apache.commons.compress.archivers.zip ZipArchiveInputStream]
           [org.luaj.vm2 LuaError]))

(set! *warn-on-reflection* true)

(deftest read-bind-test
  (test-support/with-clean-system
    (let [rt (rt/make)
          p (rt/read "return 1")]
      (is (= 1 (rt/->clj rt (rt/invoke-immediate-1 rt (rt/bind rt p))))))))

(deftest bundle-editor-script-android-device-pattern-test
  (let [[_ pattern-literal] (->> (io/resource "bundle.editor_script")
                                 (slurp)
                                 (re-find #"devices_output:match\((\"(?:\\.|[^\"])*\")\)"))]
    (when (is pattern-literal "Expected to find the Android device pattern in bundle.editor_script")
      (test-support/with-clean-system
        (let [rt (rt/make)
              parse-device (->> (format "local pattern = %s
                                         return function(input)
                                             local id, kvs = input:match(pattern)
                                             return {id, kvs}
                                         end"
                                        pattern-literal)
                                (rt/read)
                                (rt/bind rt)
                                (rt/invoke-immediate-1 rt))]
          (doseq [[devices-output expected]
                  [["List of devices attached\nA                     device product:p model:m device:d transport_id:1\n"
                    ["A" "product:p model:m device:d transport_id:1"]]
                   ["List of devices attached\n0123456789            device usb:1-1 product:p model:m device:d transport_id:1\n"
                    ["0123456789" "usb:1-1 product:p model:m device:d transport_id:1"]]
                   ["List of devices attached\nadb-SERIAL (2)._adb-tls-connect._tcp device product:p model:m device:d transport_id:2\n"
                    ["adb-SERIAL (2)._adb-tls-connect._tcp" "product:p model:m device:d transport_id:2"]]
                   ["List of devices attached\nMy device Phone._adb-tls-connect._tcp device product:p model:m device:d transport_id:3\n"
                    ["My device Phone._adb-tls-connect._tcp" "product:p model:m device:d transport_id:3"]]]]
            (is (= expected (rt/->clj rt (coerce/vector-of coerce/string) (rt/invoke-immediate-1 rt parse-device (rt/->lua devices-output)))))))))))

(deftest thread-safe-access-test
  (test-support/with-clean-system
    (let [rt (rt/make)
          _ (rt/invoke-immediate-1 rt (rt/bind rt (rt/read "global = -1")))
          inc-and-get (rt/read "return function () global = global + 1; return global end")
          lua-inc-and-get (rt/invoke-immediate-1 rt (rt/bind rt inc-and-get))
          threads 10
          per-thread-calls 1000
          iterations 100]
      (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
        (dotimes [i iterations]
          (let [results (->> (fn []
                               (future
                                 (->> #(rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} lua-inc-and-get)
                                      (repeatedly per-thread-calls)
                                      (vec))))
                             (repeatedly threads)
                             (vec)                 ;; launch all threads in parallel
                             (mapcat deref)        ;; await
                             (map #(rt/->clj rt %)))
                expected-count (* threads per-thread-calls)]
            (when-not (and (is (= expected-count (count results)))
                           (is (distinct? results))
                           (is (= (range (* i expected-count) (* (inc i) expected-count))
                                  (sort results))))
              (throw (Exception. "Lua runtime is not thread-safe!")))))))))

(deftest immediate-invocations-complete-while-suspending-invocations-are-suspended
  (test-support/with-clean-system
    (let [completable-future (future/make)
          rt (rt/make :env {"suspend_with_promise" (rt/suspendable-lua-fn [_] completable-future)
                            "no_suspend" (rt/lua-fn [_] (rt/->lua "immediate-result"))})
          calls-suspending (rt/invoke-immediate-1 rt (rt/bind rt (rt/read "return function() return suspend_with_promise() end ")))
          calls-immediate (rt/invoke-immediate-1 rt (rt/bind rt (rt/read "return function() return no_suspend() end")))
          suspended-future (rt/invoke-suspending-1 rt calls-suspending)]
      (is (false? (future/done? completable-future)))
      (is (= "immediate-result" (rt/->clj rt (rt/invoke-immediate-1 rt calls-immediate))))
      (future/complete! completable-future "suspended-result")
      (when (is (true? (future/done? completable-future)))
        (is (= "suspended-result" (rt/->clj rt @suspended-future)))))))

(deftest suspending-calls-without-suspensions-complete-immediately
  (test-support/with-clean-system
    (let [rt (rt/make)
          lua-fib (->> (rt/read "local function fib(n)
                                   if n <= 1 then
                                     return n
                                   else
                                     return fib(n - 1) + fib(n - 2)
                                   end
                                 end

                                 return fib")
                       (rt/bind rt)
                       (rt/invoke-immediate-1 rt))]
      ;; 30th fibonacci takes awhile to complete, but still done immediately
      (is (future/done? (rt/invoke-suspending-1 rt lua-fib (rt/->lua 30)))))))

(deftest suspending-calls-in-immediate-mode-are-disallowed
  (test-support/with-clean-system
    (let [rt (rt/make :env {"suspending" (rt/suspendable-lua-fn [_] (future/make))})
          calls-suspending (->> (rt/read "return function () suspending() end")
                                (rt/bind rt)
                                (rt/invoke-immediate-1 rt))]
      (is (thrown-with-msg?
            LuaError
            #"Cannot use long-running editor function in immediate context"
            (rt/invoke-immediate-1 rt calls-suspending))))))

(deftest user-coroutines-are-separated-from-system-coroutines
  (test-support/with-clean-system
    (let [rt (rt/make :env {"suspending" (rt/suspendable-lua-fn [{:keys [rt]} x]
                                           (inc (rt/->clj rt x)))})
          coromix (->> (rt/read "local function yield_twice(x)
                                   local y = coroutine.yield(suspending(x))
                                   coroutine.yield(suspending(y))
                                   return 'done'
                                 end

                                 return function(n)
                                   local co = coroutine.create(yield_twice)
                                   local success1, result1 = coroutine.resume(co, n)
                                   local success2, result2 = coroutine.resume(co, result1)
                                   local success3, result3 = coroutine.resume(co, result2)
                                   local success4, result4 = coroutine.resume(co, result3)
                                   return {
                                     {success1, result1},
                                     {success2, result2},
                                     {success3, result3},
                                     {success4, result4},
                                   }
                                 end")
                       (rt/bind rt)
                       (rt/invoke-immediate-1 rt))]
      (is (= [;; first yield: incremented input
              [true 6]
              ;; second yield: incremented again
              [true 7]
              ;; not a yield, but a return value
              [true "done"]
              ;; user coroutine done, nothing to return
              [false "cannot resume dead coroutine"]]
             (rt/->clj rt @(rt/invoke-suspending-1 rt coromix (rt/->lua 5))))))))

(deftest user-coroutines-work-normally-in-immediate-mode
  (test-support/with-clean-system
    (let [rt (rt/make)
          lua-fn (->> (rt/read "local function yields_twice()
                                  coroutine.yield(1)
                                  coroutine.yield(2)
                                  return 'done'
                                end

                                return function()
                                  local co = coroutine.create(yields_twice)
                                  local success1, result1 = coroutine.resume(co)
                                  local success2, result2 = coroutine.resume(co)
                                  local success3, result3 = coroutine.resume(co)
                                  local success4, result4 = coroutine.resume(co)
                                  return {
                                    {success1, result1},
                                    {success2, result2},
                                    {success3, result3},
                                    {success4, result4},
                                  }
                                end")
                      (rt/bind rt)
                      (rt/invoke-immediate-1 rt))]
      (is (= [;; first yield: 1
              [true 1]
              ;; second yield: 2
              [true 2]
              ;; not a yield, but a return value
              [true "done"]
              ;; user coroutine done, nothing to return
              [false "cannot resume dead coroutine"]]
             (rt/->clj rt (rt/invoke-immediate-1 rt lua-fn)))))))

(g/defnode TestNode
  (property value g/Any)
  (output value g/Any :cached (gu/passthrough value)))

;; A suspended function can refresh its execution-context so the resumed
;; script observes changes committed during suspension.
(deftest suspendable-functions-can-refresh-execution-contexts
  (test-support/with-clean-system
    (let [node-id (g/make-node! TestNode :value 1)
          rt (rt/make :env {"get_value" (rt/lua-fn [{:keys [evaluation-context]}]
                                          (rt/->lua (g/node-value node-id :value evaluation-context)))
                            "set_value" (rt/suspendable-lua-fn [{:keys [rt]} n]
                                          (let [f (future/make)]
                                            (let [set-val! (bound-fn []
                                                             (g/set-property! node-id :value (rt/->clj rt n)))]
                                              (ui/run-later
                                                (set-val!)
                                                (future/complete! f (rt/and-refresh-execution-context true))))
                                            f))})
          lua-fn (->> (rt/read "return function()
                                  local v1 = get_value()
                                  local change_result = set_value(2)
                                  local v2 = get_value()
                                  return {v1, change_result, v2}
                                end")
                      (rt/bind rt)
                      (rt/invoke-immediate-1 rt))]
      (is (= [;; initial value
              1
              ;; success notification about change
              true
              ;; updated value
              2]
             (rt/->clj rt @(rt/invoke-suspending-1 rt lua-fn)))))))

;; Refreshing the execution-context must commit materializations before the
;; resumed script reads nodes from its new evaluation-context.
(deftest refreshing-execution-context-commits-materializations
  (test-support/with-clean-system
    (let [node-id (first (g/take-node-ids 1))
          materialization-count (atom 0)
          _ (g/transact
              (g/add-node
                (g/construct-shell TestNode
                  {:_node-id node-id}
                  (fn materialize-test-shell [self _evaluation-context]
                    (swap! materialization-count inc)
                    {:tx-data (g/set-property self :value 17)}))))
          rt (rt/make :env {"get_value" (rt/lua-fn [{:keys [evaluation-context]}]
                                          (rt/->lua (g/node-value node-id :value evaluation-context)))
                            "refresh" (rt/suspendable-lua-fn [_]
                                        (rt/and-refresh-execution-context true))})
          lua-fn (->> (rt/read "return function()
                                  local before = get_value()
                                  refresh()
                                  return {before, get_value()}
                                end")
                      (rt/bind rt)
                      (rt/invoke-immediate-1 rt))]
      (is (= [17 17] (rt/->clj rt @(rt/invoke-suspending-1 rt lua-fn))))
      (is (= 1 @materialization-count))
      (is (= 17 (g/raw-property-value (g/now) node-id :value))))))

(deftest output-overrides-route-to-the-current-suspending-execution
  (test-support/with-clean-system
    (let [line-separator (System/lineSeparator)
          default-out (StringWriter.)
          default-err (StringWriter.)
          override-out (StringWriter.)
          override-err (StringWriter.)
          rt (rt/make
               :out default-out
               :err default-err
               :env {"suspend" (rt/suspendable-lua-fn [_]
                                 (future/io (Thread/sleep 10)))
                     "with_output_override" (rt/suspendable-lua-fn [{:keys [rt]} f]
                                              (rt/invoke-suspending-1 rt {:override-out override-out
                                                                          :override-err override-err}
                                                                      f))})]
      (->> (rt/read "print('default before')
	                   io.stderr:write('default err before\\n')
	                   with_output_override(function()
	                     print('override')
	                     io.stderr:write('override err\\n')
	                     suspend()
	                     print('override after')
	                     io.stderr:write('override err after\\n')
	                   end)
	                   print('default after')
	                   io.stderr:write('default err after\\n')")
           (rt/bind rt)
           (rt/invoke-suspending-1 rt)
           (deref))
      (is (= (str "default before" line-separator "default after" line-separator) (.toString default-out)))
      (is (= "default err before\ndefault err after\n" (.toString default-err)))
      (is (= (str "override" line-separator "override after" line-separator) (.toString override-out)))
      (is (= "override err\noverride err after\n" (.toString override-err))))))

(deftest suspending-lua-failure-test
  (test-support/with-clean-system
    (let [rt (rt/make :env {"suspend_fail_immediately" (rt/suspendable-lua-fn [_]
                                                         (throw (LuaError. "failed immediately")))
                            "suspend_fail_async" (rt/suspendable-lua-fn [_]
                                                   (future/failed (LuaError. "failed async")))})
          lua-fn (->> (rt/read "return function()
                                  local success1, value1 = pcall(suspend_fail_immediately)
                                  local success2, value2 = pcall(suspend_fail_async)
                                  return {
                                    {success1, value1},
                                    {success2, value2},
                                  }
                                end")
                      (rt/bind rt)
                      (rt/invoke-immediate-1 rt))]
      (is (= [[false "failed immediately"]
              [false "failed async"]]
             (rt/->clj rt @(rt/invoke-suspending-1 rt lua-fn)))))))

(deftest immediate-failures-test
  (test-support/with-clean-system
    (let [rt (rt/make :env {"immediate_error" (rt/lua-fn [_]
                                                (throw (Exception. "fail")))})]
      (is
        (= [false "fail"]
           (->> (rt/read "local success1, result1 = pcall(immediate_error)
                          return {success1, result1}")
                (rt/bind rt)
                (rt/invoke-immediate-1 rt)
                (rt/->clj rt)))))))

(deftype StaticSelection [selection]
  handler/SelectionProvider
  (selection [_this _evaluation-context] selection)
  (succeeding-selection [_this _evaluation-context] [])
  (alt-selection [_this _evaluation-context] []))

(defn- make-reload-resources-fn [workspace]
  (let [resource-sync (bound-fn* workspace/resource-sync!)]
    (fn reload-resources! []
      (resource-sync workspace)
      (future/completed nil))))

(defn- make-save-fn [project]
  (let [save-project! (bound-fn* test-util/save-project!)]
    (fn save! []
      (save-project! project)
      (future/completed nil))))

(defn- open-resource-noop! [_resource _opts]
  (future/completed nil))

(defn- fetch-libraries-noop! []
  (future/completed [[] true]))

(defn- set-panes-noop! [_panes])

(defn- make-invoke-bob-fn [project]
  (fn invoke-bob! [options commands]
    (future/io
      (let [ret (bob/invoke! project options commands)]
        (when (or (:error ret) (:exception ret))
          (throw (LuaError. "Bob invocation failed")))))))

(def ^:private stopped-server
  (http-server/stop! (http-server/start! (web-server/make-dynamic-handler [])) 0))

(defn- reload-editor-scripts!
  [project & {:keys [display-output! fetch-libraries! invoke-bob! kind
                     open-resource! prefs set-panes! web-server]
              :or {display-output! println
                   fetch-libraries! fetch-libraries-noop!
                   kind :all
                   open-resource! open-resource-noop!
                   set-panes! set-panes-noop!
                   web-server stopped-server}}]
  (let [prefs (or prefs (test-util/make-test-prefs))
        enable-lua-language-server (prefs/get prefs [:code :enable-lua-language-server])]
    ;; Do not start an external Lua server in editor-script tests.
    ;; Its initialization can otherwise materialize resources during assertions.
    (prefs/set! prefs [:code :enable-lua-language-server] false)
    (try
      ;; Await the annotation merge before tests use their isolated graph.
      @(extensions/reload! project kind
                           :prefs prefs
                           :localization test-util/localization
                           :set-panes! set-panes!
                           :reload-resources! (make-reload-resources-fn (project/workspace project))
                           :display-output! display-output!
                           :save! (make-save-fn project)
                           :open-resource! open-resource!
                           :fetch-libraries! fetch-libraries!
                           :invoke-bob! (or invoke-bob! (make-invoke-bob-fn project))
                           :web-server web-server)
      (finally
        (prefs/set! prefs [:code :enable-lua-language-server] enable-lua-language-server)))))

(defn- normalize-pprint-output [output-string]
  (let [hash->stable-id (volatile! {})]
    (string/replace
      output-string
      #"0x[0-9a-f]+"
      (fn [s]
        (or (@hash->stable-id s)
            ((vswap! hash->stable-id #(assoc % s (str "0x" (count %)))) s))))))

(defn- expect-script-output [expected actual]
  (let [actual (normalize-pprint-output (str actual))
        output-matches-expectation (= expected actual)]
    (is output-matches-expectation (when-not output-matches-expectation (coll/join-to-string "\n" (diff/make-diff-output-lines expected actual 3))))))

;; Pane content resolves enclosing contexts, changes its root control,
;; and survives script reloads.
(deftest editor-script-pane-reload-test
  (test-util/with-temp-project-content
    {"/panes.editor_script"
     ["local ui = editor.ui"
      "local function render(props)"
      "    local path = editor.get(props.selection, 'path')"
      "    if path == '/game.project' then return ui.button { text = path } end"
      "    return ui.label { text = path }"
      "end"
      "return {get_panes = function() return {editor.pane {"
      "    id = 'test.details', title = 'Details', location = 'right-bottom',"
      "    query = {selection = {type = 'resource', cardinality = 'one'}}, render = render"
      "}} end}"]}
    (let [pane
          (fn pane [] (first (:extension (g/node-value app-view :pane-definitions))))

          game-project
          (g/node-value (test-util/resource-node project "/game.project") :resource)

          script-node (test-util/resource-node project "/panes.editor_script")
          script (g/node-value script-node :resource)

          desc
          (fn desc [selection]
            ((:content (pane))
             {:app-view app-view
              :contexts [(handler/->context :workbench {:selection []})
                         (handler/->context :global {:selection selection})]}))

          text-of
          (fn text-of [component selector]
            (ui/run-now (.getText ^Labeled (.lookup ^Node (fx/instance component) selector))))]
      (reload-editor-scripts! project :set-panes! (partial app-view/set-extension-panes! app-view))
      (is (= [:test.details] (mapv :id (:extension (g/node-value app-view :pane-definitions)))))
      (is (nil? (desc [script game-project])))
      (let [component
            (volatile! (ui/run-now (fx/create-component (desc [game-project]))))]
        (try
          (is (= "/game.project" (text-of @component ".ext-button")))
          (testing "Reloading updates the renderer for the same selection"
            (test-util/update-code-editor-lines!
              script-node
              (fn [lines]
                (mapv #(string/replace %
                                       "ui.button { text = path }"
                                       "ui.button { text = 'Reloaded ' .. path }")
                      lines)))
            (reload-editor-scripts! project :set-panes! (partial app-view/set-extension-panes! app-view))
            (ui/run-now (vswap! component fx/advance-component (desc [game-project])))
            (is (= "Reloaded /game.project" (text-of @component ".ext-button"))))
          (ui/run-now
            (vswap! component fx/advance-component
                    ((:content (pane))
                     {:app-view app-view
                      :contexts [(handler/->context :workbench {:selection [script]})
                                 (handler/->context :global {:selection [game-project]})]})))
          (is (= "/panes.editor_script" (text-of @component ".ext-label")))
          (ui/run-now
            (vswap! component fx/advance-component
                    ((:content (pane))
                     {:app-view app-view
                      :contexts [(assoc (handler/->context :workbench {:selection [:selected]})
                                   :adapters {resource/Resource (constantly game-project)})
                                 (handler/->context :global {:selection [script]})]})))
          (is (= "Reloaded /game.project" (text-of @component ".ext-button")))
          (ui/run-now (vswap! component fx/advance-component (desc [script])))
          (is (= "/panes.editor_script" (text-of @component ".ext-label")))
          (finally
            (ui/run-now (fx/delete-component @component))))))))

;; Pane renders share the surrounding lifecycle context with child components;
;; errors fill the pane, report once, and recover when render props change.
(deftest editor-script-pane-render-context-test
  (test-util/with-loaded-project
    (let [observations (atom [])
          failing-render (atom nil)
          output (StringWriter.)

          rt
          (rt/make
            :err output
            :env {"editor" {"ui" (ui-components/env workspace project (.toPath (workspace/project-directory workspace)) test-util/localization)}
                  "observe" (rt/lua-fn [{:keys [rt evaluation-context]} label]
                              (swap! observations conj
                                     {:label (rt/->clj rt coerce/string label)
                                      :runtime evaluation-context
                                      :lifecycle (ui/lifecycle-evaluation-context)})
                              (rt/->lua nil))
                  "should_fail" (rt/lua-fn [{:keys [rt]} label]
                                  (rt/->lua (= @failing-render (rt/->clj rt coerce/string label))))})

          render
          (rt/invoke-immediate-1 rt
                                 (rt/bind rt
                                          (rt/read "local ui = editor.ui
local function fail_if_requested(label)
    if should_fail(label) then error('Expected pane render failure with enough words to wrap inside a narrow pane.', 0) end
end
local child = ui.component(function(props)
    observe('component')
    fail_if_requested('component')
    return ui.button {text = 'Ready'}
end)
return function(props)
    observe('render')
    fail_if_requested('render')
    return child {selection = props.selection}
end")))

          pane
          (ext.panes/compile-pane project workspace test-util/localization rt "/context.editor_script"
                                  {:id :test.context
                                   :title "Context"
                                   :location :bottom
                                   :query {:selection {:type :resource :cardinality :one}}
                                   :render render})

          describe
          (fn describe [path]
            ((:content pane)
             {:contexts [(handler/->context :workbench
                                            {:selection [(g/node-value (test-util/resource-node project path) :resource)]})]}))]
      (ui/run-now
        (let [component
              (volatile! (fx/create-component (describe "/game.project")))]
          (try
            (testing "Top-level and nested renders share one lifecycle context"
              (is (= ["render" "component"] (mapv :label @observations)))
              (is (apply identical? (mapv :runtime @observations)))
              (is (coll/every? #(identical? (:runtime %) (:lifecycle %)) @observations)))
            (doseq [failure ["render" "component"]]
              (.setLength (.getBuffer output) 0)
              (is (instance? Button (.lookup ^Node (fx/instance @component) ".ext-button")))
              (reset! failing-render failure)
              (vswap! component fx/advance-component (describe "/logic/main.gui"))
              (vswap! component fx/advance-component (describe "/logic/main.gui"))
              (testing (str "A failed " failure " replaces the previous button and reports once")
                (let [^Node root (fx/instance @component)
                      ^Labeled error-label (.lookup root ".label")]
                  (is (nil? (.lookup root ".ext-button")))
                  (when (is (instance? Labeled error-label))
                    (is (string/ends-with? (.getText error-label)
                                           "Expected pane render failure with enough words to wrap inside a narrow pane."))
                    (is (.isWrapText error-label))
                    (expect-script-output
                      (format "Rendering pane :test.context in /context.editor_script failed: %s%n"
                              (.getText error-label))
                      output))))
              (reset! failing-render nil)
              (vswap! component fx/advance-component (describe "/game.project"))
              (testing "Changed props recover inside the same pane with a fresh context"
                (let [^Labeled button
                      (.lookup ^Node (fx/instance @component) ".ext-button")]
                  (is (= "Ready" (.getText button))))
                (is (not (identical? (:runtime (first @observations)) (:runtime (last @observations)))))
                (is (coll/every? #(identical? (:runtime %) (:lifecycle %)) @observations))))
            (finally
              (fx/delete-component @component))))))))

;; A missing dialog on the first render or a later update must fail show_dialog
;; instead of leaving the calling script suspended.
(deftest editor-script-nil-dialog-test
  (test-util/with-loaded-project
    (let [rt
          (rt/make
            :env {"ui" (ui-components/env workspace project (.toPath (workspace/project-directory workspace)) test-util/localization)
                  "hide_later" (rt/lua-fn [{:keys [rt]} set-visible]
                                 (fx/run-later
                                   (rt/invoke-immediate-1 rt set-visible (rt/->lua false)))
                                 (rt/->lua nil))})

          show
          (rt/bind rt
                   (rt/read "local initially_visible = ...
local dialog = ui.component(function()
    local visible, set_visible = ui.use_state(initially_visible)
    if visible then
        hide_later(set_visible)
        return ui.dialog {title = 'Temporary dialog'}
    end
end)
local ok, err = pcall(ui.show_dialog, dialog {})
return not ok and err"))

          watches-before (count (.getWatches ^IRef test-util/localization))]
      (doseq [initially-visible [false true]]
        (let [result
              (rt/invoke-suspending-1 rt show (rt/->lua initially-visible))]
          (is (= "Expected the component passed to editor.ui.show_dialog() to render a dialog, got nil. Did you forget to return it?"
                 (rt/->clj rt @result)))
          (is (= watches-before (count (.getWatches ^IRef test-util/localization)))))))))

;; A nil component result hides its tab while keeping hooks. A nil pane render
;; unmounts the component.
(deftest editor-script-pane-nil-output-test
  (test-util/with-loaded-project
    (let [flip (atom nil)
          hide (atom false)

          rt
          (rt/make
            :env {"editor" {"ui" (ui-components/env workspace project (.toPath (workspace/project-directory workspace)) test-util/localization)}
                  "hide_pane" (rt/lua-fn [_] (rt/->lua @hide))
                  "on_toggle" (rt/lua-fn [_ setter]
                                (reset! flip setter)
                                (rt/->lua nil))})

          render
          (rt/invoke-immediate-1 rt
                                 (rt/bind rt
                                          (rt/read "local ui = editor.ui
local mounted = 0
local function next_generation()
    mounted = mounted + 1
    return mounted
end
local pane = ui.component(function()
    local generation = ui.use_state(next_generation)
    local visible, set_visible = ui.use_state(true)
    on_toggle(set_visible)
    if not visible then return nil end
    return ui.button {text = tostring(generation)}
end)
return function()
    if hide_pane() then return nil end
    return pane {}
end")))

          pane
          (ext.panes/compile-pane project workspace test-util/localization rt "/nil.editor_script"
                                  {:id :test.nil
                                   :title "Optional pane"
                                   :location :bottom
                                   :query {:selection {:type :resource :cardinality :one}}
                                   :render render})

          describe
          (fn describe [path]
            {:fx/type panes/pane
             :on-pane-selected fn/constantly-nil
             :id :test.nil
             :title "Optional pane"
             :location :bottom
             :localization-state @test-util/localization
             :content-desc ((:content pane)
                            {:contexts [(handler/->context :workbench
                                                           {:selection [(g/node-value (test-util/resource-node project path) :resource)]})]})})

          component
          (volatile! (ui/run-now (fx/create-component (describe "/game.project"))))

          button-text
          (fn button-text []
            (ui/run-now
              (when-let [^Tab tab (fx/instance @component)]
                (when-let [^Button button (.lookup ^Node (.getContent tab) ".ext-button")]
                  (.getText button)))))]
      (try
        (is (= "1" (button-text)))
        (let [setter @flip]
          (rt/invoke-immediate-1 rt setter (rt/->lua false))
          @(fx/run-later)
          (ui/run-now
            (is (nil? (fx/instance @component))))
          (rt/invoke-immediate-1 rt setter (rt/->lua true))
          @(fx/run-later)
          (is (= "1" (button-text)))
          (is (identical? setter @flip)))
        (reset! hide true)
        (ui/run-now (vswap! component fx/advance-component (describe "/logic/main.gui")))
        (is (nil? (fx/instance @component)))
        (reset! hide false)
        (ui/run-now (vswap! component fx/advance-component (describe "/game.project")))
        (is (= "2" (button-text)))
        (finally (ui/run-now (fx/delete-component @component)))))))

;; A hidden region keeps its controls mounted. Updating a detached checkbox
;; must not try to resolve a window for its change callback.
(deftest detached-pane-check-box-test
  (test-util/with-loaded-project
    (ui/run-now
      (let [rt (rt/make)

            desc
            {:fx/type ui-components/root-view
             :workspace workspace
             :localization test-util/localization
             :desc {:fx/type ui-components/check-box-view
                    :rt rt
                    :value false
                    :on_value_changed (rt/bind rt (rt/read "return nil"))}}

            component (volatile! (fx/create-component desc))

            ^CheckBox check-box
            (.lookup ^Node (fx/instance @component) ".ext-check-box")

            thread (Thread/currentThread)
            handler (.getUncaughtExceptionHandler thread)]
        (try
          ;; JavaFX forwards listener exceptions to the thread's handler.
          (.setUncaughtExceptionHandler thread (fn rethrow [_ error] (throw error)))
          (vswap! component fx/advance-component (assoc-in desc [:desc :value] true))
          (is (.isSelected check-box))
          (finally
            (.setUncaughtExceptionHandler thread handler)
            (fx/delete-component @component)))))))

;; Region hiding preserves script component state and localization watches;
;; individual pane hiding unmounts the component and releases its watch.
(deftest editor-script-pane-unmount-test
  (test-util/with-temp-project-content
    {"/panes.editor_script"
     ["local ui = editor.ui"
      "local initializations = 0"
      "local pane = ui.component(function()"
      "    local value = ui.use_state(function()"
      "        initializations = initializations + 1"
      "        return initializations"
      "    end)"
      "    return ui.string_field {value = tostring(value)}"
      "end)"
      "return {get_panes = function() return {editor.pane {"
      "    id = 'test.counter', title = 'Counter', location = 'bottom', render = pane"
      "}} end}"]}
    (let [prefs (test-util/make-test-prefs)

          stage
          (ui/run-now
            (let [root (ui/load-fxml "editor.fxml")
                  scene (Scene. root)]
              (ui/context! root :global {:app-view app-view :prefs prefs} nil)
              (g/transact (g/set-property app-view :scene scene))
              (doto (Stage.) (.setScene scene))))

          scene (.getScene ^Stage stage)

          contexts
          [(handler/->context :global {:main-stage stage :app-view app-view :prefs prefs})]

          field (fn field [] (.lookup scene ".ext-text-field"))]
      (reload-editor-scripts! project
                              :prefs prefs
                              :set-panes! (partial app-view/set-extension-panes! app-view))
      (ui/run-now
        (.applyCss (.getRoot scene))
        (.layout (.getRoot scene))
        (app-view/initialize-panes! app-view scene prefs test-util/localization))
      (try
        (ui/run-now
          (.applyCss (.getRoot scene))
          (.layout (.getRoot scene))
          (WindowHelper/setFocused stage true)
          (let [^TextField input (field)]
            (is (= "1" (.getText input)))
            (.requestFocus input)
            (is (.isFocused input))
            (.setText input "draft")))
        (let [mounted-watches
              (count (.getWatches ^IRef test-util/localization))]
          (testing "A region toggle cancels the draft and preserves use_state and its subscription"
            (ui/run-now (test-util/handler-run :window.toggle-bottom-pane contexts nil))
            (ui/run-now
              (is (nil? (field)))
              (.requestFocus (.getRoot scene)))
            (is (= mounted-watches (count (.getWatches ^IRef test-util/localization))))
            (ui/run-now (test-util/handler-run :window.toggle-bottom-pane contexts nil))
            (is (= "1" (ui/run-now (.getText ^TextField (field))))))
          (testing "An individual pane toggle unmounts its component"
            (ui/run-now (test-util/handler-run :window.toggle-pane contexts :test.counter))
            (is (ui/run-now (nil? (field))))
            (is (< (count (.getWatches ^IRef test-util/localization)) mounted-watches))))
        (ui/run-now (app-view/show-panes! scene [:test.counter]))
        (is (= "2" (ui/run-now (.getText ^TextField (field)))))
        (finally
          (ui/run-now
            (WindowHelper/setFocused stage false)
            (ui/advance-ui-user-data-component! scene :editor.app-view/ui nil)))))))

;; Conflicting pane registrations are excluded individually, including reserved
;; built-ins and duplicate IDs across locations and scripts.
(deftest editor-script-pane-registration-conflicts-test
  (test-util/with-temp-project-content
    {"/first.editor_script"
     ["local function pane(id, location)"
      "    return editor.pane {id = id, title = id, location = location,"
      "        render = function() return editor.ui.label {text = id} end}"
      "end"
      "return {get_panes = function() return {"
      "    pane('test.before', 'left-top'), pane('console', 'right-top'),"
      "    pane('test.duplicate', 'left-bottom'), pane('outline', 'bottom'),"
      "    pane('test.new-built-in', 'left-top'), pane('test.after', 'right-bottom')"
      "} end}"]
     "/second.editor_script"
     ["return {get_panes = function() return {"
      "    editor.pane {id = 'test.duplicate', title = 'Duplicate', location = 'bottom',"
      "        render = function() return editor.ui.label {text = 'Duplicate'} end},"
      "    editor.pane {id = 'test.other', title = 'Other', location = 'right-top',"
      "        render = function() return editor.ui.label {text = 'Other'} end}"
      "} end}"]}
    (let [output (StringBuilder.)]
      (app-view/set-built-in-panes! app-view
                                    [{:id :console} {:id :outline} {:id :test.new-built-in}])
      (reload-editor-scripts! project
                              :set-panes! (partial app-view/set-extension-panes! app-view)
                              :display-output! #(doto output (.append %2) (.append \newline)))
      (is (= #{:test.before :test.after :test.other}
             (set (mapv :id (:extension (g/node-value app-view :pane-definitions))))))
      (expect-script-output
        "Omitting conflicting editor pane :console defined in /first.editor_script (conflict with the editor's built-in panes)
Omitting conflicting editor pane :outline defined in /first.editor_script (conflict with the editor's built-in panes)
Omitting conflicting editor pane :test.duplicate defined in /first.editor_script and /second.editor_script
Omitting conflicting editor pane :test.new-built-in defined in /first.editor_script (conflict with the editor's built-in panes)
"
        output)
      (testing "Reload replaces the complete extension collection"
        (doseq [path ["/first.editor_script" "/second.editor_script"]]
          (test-util/set-code-editor-lines!
            (test-util/resource-node project path)
            ["return {get_panes = function() return {} end}"]))
        (reload-editor-scripts! project :set-panes! (partial app-view/set-extension-panes! app-view))
        (is (= [] (:extension (g/node-value app-view :pane-definitions))))
        (is (= [:console :outline :test.new-built-in]
               (mapv :id (:built-in (g/node-value app-view :pane-definitions)))))))))

;; Built-in bundle commands select packages and request the report of packaged
;; resources, while contentless bundles exclude packages and their report.
(deftest contentless-bundle-disables-live-update-test
  (test-util/with-loaded-project
    (let [calls (atom [])]
      (reload-editor-scripts! project :invoke-bob!
                              (fn capture-bob-call! [options commands]
                                (swap! calls conj
                                       [(select-keys options ["exclude-archive" "archive" "liveupdate" "all-packages" "build-report-html" "bundle-report-html"])
                                        commands])
                                (future/completed nil)))
      (let [rt (:rt (g/with-auto-evaluation-context evaluation-context
                      (extensions/ext-state project evaluation-context)))
            bundle (rt/invoke-immediate-1 rt
                                          (rt/bind rt (rt/read "return function()
                                           editor.prefs.set('bundle.open-output-directory', false)
                                           for _, flags in ipairs({{true, true, true}, {false, true, true}, {false, true, false}, {false, false, true}, {false, false, false}}) do
                                               editor.bundle.create({contentless = flags[1],
                                                                     liveupdate = flags[2],
                                                                     build_report = flags[3],
                                                                     texture_compression = 'enabled',
                                                                     variant = 'debug'}, '.')
                                           end
                                         end")))
            commands ["resolve" "build" "bundle"]]
        @(rt/invoke-suspending-1 rt bundle)
        (is (= [[{"exclude-archive" true} commands]
                [{"all-packages" true "bundle-report-html" "./report.html"} commands]
                [{"all-packages" true} commands]
                [{"bundle-report-html" "./report.html"} commands]
                [{} commands]]
               @calls))))))

(deftest project-editor-script-change-stays-reload-needed-after-library-reload-test
  (test-util/with-loaded-project "test/resources/editor_extensions/commands_project"
    (let [script-node (test-util/resource-node project "/test.editor_script")
          reload-needed? (fn []
                           (g/with-auto-evaluation-context evaluation-context
                             (extensions/reload-needed? project evaluation-context)))]
      (reload-editor-scripts! project)
      (is (not (reload-needed?)))

      (test-util/update-code-editor-lines! script-node conj "-- changed")
      (is (reload-needed?))

      (reload-editor-scripts! project :kind :library)
      (is (reload-needed?))

      (reload-editor-scripts! project)
      (is (not (reload-needed?))))))

(defn- eval-handler-contexts [context-name selection]
  (let [selection-provider (->StaticSelection selection)
        command-context (handler/->context context-name {} selection-provider)]
    (g/with-auto-evaluation-context evaluation-context
      (handler/eval-contexts [command-context] false evaluation-context))))

(deftest editor-scripts-commands-test
  (test-util/with-loaded-project "test/resources/editor_extensions/commands_project"
    (let [resource-node (test-util/resource-node project "/main/main.collection")
          sprite-entry (test-util/outline-entry resource-node [0 0])
          sprite-node-id (:node-id (outline/entry-item sprite-entry))]
      (reload-editor-scripts! project)
      ;; This test project defines two commands with the same label:
      ;; - an outline command available from Outline and Edit that changes
      ;;   position and playback rate
      ;; - a scene command available from Scene that changes scale

      ;; Run the outline command from the Outline context menu:
      (let [handler+context (handler/active
                              (:command (first (handler/realize-menu :editor.outline-view/context-menu-end)))
                              (eval-handler-contexts :outline [sprite-entry])
                              {})]
        (is (= [0.0 0.0 0.0] (test-util/prop sprite-node-id :position)))
        (is (= 1.0 (test-util/prop sprite-node-id :playback-rate)))
        (is (some? handler+context))
        (is (handler/enabled? handler+context))
        (is (nil?
              (try
                @(handler/run handler+context)
                nil
                (catch Throwable e e))))
        (is (= [1.5 1.5 1.5] (test-util/prop sprite-node-id :position)))
        (is (= 2.5 (test-util/prop sprite-node-id :playback-rate))))

      ;; Reuse the same outline command from the Edit menu to verify that an
      ;; outline selection query still works outside the Outline view:
      (let [handler+context (handler/active
                              (:command (last (handler/realize-menu :editor.app-view/edit-end)))
                              (eval-handler-contexts :global [sprite-node-id])
                              {})]
        (is (some? handler+context))
        (is (handler/enabled? handler+context))
        (is (nil?
              (try
                @(handler/run handler+context)
                nil
                (catch Throwable e e))))
        (is (= [3 3 3] (test-util/prop sprite-node-id :position)))
        (is (= 4 (test-util/prop sprite-node-id :playback-rate))))

      ;; Run the separate scene command from the Scene context menu.
      (let [handler+context (handler/active
                              (:command (first (handler/realize-menu :editor.scene-selection/context-menu-end)))
                              (eval-handler-contexts :workbench [sprite-node-id])
                              {})]
        (is (= [1.0 1.0 1.0] (test-util/prop sprite-node-id :scale)))
        (is (some? handler+context))
        (is (handler/enabled? handler+context))
        (is (nil?
              (try
                @(handler/run handler+context)
                nil
                (catch Throwable e e))))
        (is (= [2 2 2] (test-util/prop sprite-node-id :scale)))))))

;; Resource-selection availability checks must report attempted loads to Lua
;; while allowing the same reads in run or after the resource has been loaded.
(deftest resource-selection-command-materialization-test
  (test-util/with-temp-project-content
    {"/selected.collection" {:name "selected"}
     "/other.collection" {:name "other"}
     "/commands.editor_script"
     "local function command(id, selection_type, active, run)
          return {id = id, label = id, locations = {'Edit'},
                  query = {selection = {type = selection_type, cardinality = 'one'}},
                  active = active, run = run}
      end
      local function selected_name(opts)
          return editor.get(opts.selection, 'name')
      end
      local function other_children()
          return editor.get('/other.collection', 'children')
      end
      return {get_commands = function()
          return {
              command('test.match-selection', 'resource'),
              command('test.read-name', 'resource', function(opts)
                  return selected_name(opts) == 'selected'
              end),
              command('test.recover', 'resource', function(opts)
                  local ok, message = pcall(other_children)
                  return not ok and string.find(message, \"would load '/other.collection'\", 1, true)
                         and editor.can_get(opts.selection, 'name')
                         and editor.get(opts.selection, 'path') == '/selected.collection'
              end, function(opts) print(selected_name(opts)) end),
              command('test.read-outline', 'outline', function() return #other_children() == 0 end)
          }
      end}"}
    (let [output (atom [])

          selected-node-id
          (test-util/resource-node project "/selected.collection")

          other-node-id (test-util/resource-node project "/other.collection")
          contexts (eval-handler-contexts :global [selected-node-id])
          shell? (comp g/shell-node? g/node-by-id)]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (is (shell? selected-node-id))
      (is (shell? other-node-id))

      (testing "An uncaught error identifies the command, Lua call site, and resource"
        (is (nil? (handler/active :test.read-name contexts)))
        (is (= [:err] (mapv first @output)))
        (let [message (str (second (first @output)))]
          (is (re-find #"^test\.read-name's \"active\" in /commands\.editor_script failed: /commands\.editor_script:\d+ " message))
          (is (string/ends-with? message (str "The active check would load '/selected.collection' into memory. "
                                              "Move that part of the active check to the run handler instead."))))
        (is (shell? selected-node-id)))

      (let [command (handler/active :test.recover contexts)]
        (testing "Lua can catch a blocked read of an unrelated resource and use metadata"
          (is (some? command))
          (is (shell? selected-node-id))
          (is (shell? other-node-id))
          (is (= 1 (count @output))))

        (when command
          (testing "run can load the selection, and active can subsequently read it"
            @(handler/run command)
            (is (= [:out "selected"] (peek @output)))
            (is (not (shell? selected-node-id)))
            (is (some? (handler/active :test.read-name contexts))))))

      (testing "Blocked selection adaptation identifies the query with or without an active handler"
        (let [collection-by-name
              (fn collection-by-name [{selected-name :name}]
                (when (= selected-name (g/node-value other-node-id :name))
                  other-node-id))

              context
              (handler/->context :global {:selection [{:name "other"}]} nil nil {Long collection-by-name})]
          (is (some? (handler/active :test.match-selection contexts)))
          (doseq [command [:test.match-selection :test.read-name]]
            (is (nil? (handler/active command [context])))
            (is (= [:err (str (name command) "'s selection query in /commands.editor_script failed: "
                              "Resolving the resource selection would load '/other.collection' into memory.")]
                   (peek @output))))
          (is (shell? other-node-id))))

      (testing "An outline query at the same menu location can load a resource"
        (is (shell? other-node-id))
        (is (some? (handler/active :test.read-outline contexts)))
        (is (not (shell? other-node-id)))))))

;; A menu command omitted after a Lua-caught read must reappear when its
;; dependency loads, even if the selection stays the same.
(deftest resource-selection-command-menubar-refresh-test
  (test-util/with-temp-project-content
    {"/selected.collection" {:name "selected"}
     "/dependency.collection" {:name "dependency"}
     "/menu.editor_script"
     "return {get_commands = function()
          return {{
              id = 'test.inspect-dependency', label = 'Inspect dependency', locations = {'Edit'},
              query = {selection = {type = 'resource', cardinality = 'one'}},
              active = function()
                  print('checking')
                  local ok, name = pcall(editor.get, '/dependency.collection', 'name')
                  return ok and name == 'dependency'
              end
          }}
      end}"}
    (let [output (atom [])

          selected-node-id
          (test-util/resource-node project "/selected.collection")

          dependency-node-id
          (test-util/resource-node project "/dependency.collection")]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (handler/register-menu! ::resource-selection-menubar
        [{:label "Edit" :children [{:command :test.inspect-dependency}]}])
      (try
        (ui/run-now
          (let [root (Pane.)
                scene (Scene. root)
                menu-bar (MenuBar.)

                command-labels
                (fn command-labels []
                  (coll/into-> (:menus (plorer/props menu-bar :only [:menus])) []
                    (mapcat #(:items (plorer/props % :only [:items])))
                    (map #(:text (plorer/props % :only [:text])))))]
            (ui/children! root [menu-bar])
            (ui/user-data! scene :localization test-util/localization)
            (ui/context! root :global {:selection [selected-node-id]} nil)
            (ui/register-menubar scene menu-bar ::resource-selection-menubar)
            (ui/refresh scene)
            (is (= [] (command-labels)))
            (is (= [[:out "checking"]] @output))

            (g/materialize-node! selected-node-id)
            (ui/refresh scene)
            (is (= [[:out "checking"]] @output))
            (is (g/shell-node? (g/node-by-id dependency-node-id)))

            (g/materialize-node! dependency-node-id)
            (ui/refresh scene)
            (is (= ["Inspect dependency"] (command-labels)))))
        (finally
          (handler/unregister! ::resource-selection-menubar))))))

;; Commands and panes follow natural script path order across scripts and
;; retain their declaration order within each script.
(deftest editor-script-contribution-order-test
  (test-util/with-loaded-project "test/resources/editor_extensions/command_order_project"
    (reload-editor-scripts! project :set-panes! (partial app-view/set-extension-panes! app-view))
    (is (= [:test.z :test.a :test.middle]
           (mapv :id (:extension (g/node-value app-view :pane-definitions)))))
    (let [command-labels (into []
                               (comp
                                 (filter (fn [{:keys [command]}]
                                           (and command
                                                (handler/synthetic-command? command))))
                                 (map (fn [{:keys [command]}]
                                        (some-> (handler/active command (eval-handler-contexts :global []) {})
                                                handler/label))))
                               (handler/realize-menu :editor.app-view/edit-end))]
      (is (= ["Other Script Command"
              "Command 7"
              "Command 2"
              "Command 9"
              "Command 1"
              "Command 5"
              "Command 3"
              "Command 8"
              "Command 4"
              "Command 6"]
             command-labels)))))

;; Writing a resource refreshes the execution-context so subsequent reads
;; observe the updated graph state.
(deftest refresh-execution-context-after-write-test
  (test-util/with-scratch-project "test/resources/editor_extensions/refresh_context_project"
    (let [output (atom [])
          _ (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
          handler+context (handler/active
                            (:command (first (handler/realize-menu :editor.asset-browser/context-menu-end)))
                            (eval-handler-contexts :asset-browser [(test-util/resource-node project "/test.txt")])
                            {})]
      @(handler/run handler+context)
      ;; see test.editor_script:
      ;; first, it gets the selection text (Initial content)
      ;; then, it sets it to another value (Another text!) and gets the text again
      ;; finally, to clean up, it sets the text to initial value (Initial content)
      ;; In the end, it prints the line with old, new and reverted texts that we
      ;; capture in the test output.
      (is (= [[:out "old = Initial content, new = Another text!, reverted = Initial content"]]
             @output)))))

(defn- run-edit-menu-test-command! []
  (let [handler+context (handler/active
                          (:command (last (handler/realize-menu :editor.app-view/edit-end)))
                          (eval-handler-contexts :global [])
                          {})]
    (assert handler+context "Test bug: undefined test command")
    @(handler/run handler+context)
    ;; Commands without materializations can finish before their queued
    ;; evaluation-context commit runs on the FX thread.
    (test-util/await-queued-ui-actions!)))

(deftest execute-test
  (test-util/with-loaded-project "test/resources/editor_extensions/execute_test"
    (let [output (atom [])]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; see test.editor_script:
      ;; first, it tries to execute `git bleh`, catches the error, then prints it.
      ;; second, it captures the output of `git log --oneline --max-count=10` and
      ;; prints the hashes.
      (is (= (into [[:out "false\tCommand \"git bleh\" exited with code 1"]]
                   (map (fn [line]
                          [:out (re-find #"\w+" line)]))
                   (string/split-lines
                     (process/exec! "git" "log" "--oneline" "--max-count=10")))
             @output)))))

(deftest transact-test
  (test-util/with-loaded-project "test/resources/editor_extensions/transact_test"
    (let [output (atom [])
          _ (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
          resource-node (test-util/resource-node project "/main/main.collection")
          entry (test-util/outline-entry resource-node [0 0])
          node (:node-id (outline/entry-item entry))
          handler+context (handler/active
                            (:command (first (handler/realize-menu :editor.outline-view/context-menu-end)))
                            (eval-handler-contexts :outline [entry])
                            {})
          test-initial-state! (fn test-initial-state! []
                                (is (= "properties" (test-util/prop node :id)))
                                (is (= 0.0 (test-util/prop node :__num)))
                                (is (= false (test-util/prop node :__boolean)))
                                (is (nil? (test-util/prop node :__resource)))
                                (is (= [0.0 0.0 0.0] (test-util/prop node :__vec3)))
                                (is (= [0.0 0.0 0.0 0.0] (test-util/prop node :__vec4))))]

      ;; initial state of the node
      (test-initial-state!)

      ;; see test.editor_script: it records old id, then transacts 6 properties
      ;; at once, then prints new id and old id
      @(handler/run handler+context)
      (is (= [[:out "old id = properties, new id = My node id"]] @output))

      ;; properties changed
      (is (= "My node id" (test-util/prop node :id)))
      (is (= 15.5 (test-util/prop node :__num)))
      (is (= true (test-util/prop node :__boolean)))
      (is (some? (test-util/prop node :__resource)))
      (is (= [1 2 3] (test-util/prop node :__vec3)))
      (is (= [1 2 3 4] (test-util/prop node :__vec4)))

      ;; single undo
      (g/undo! :undo/global)

      ;; all the changes should be reverted — a single transaction!
      (test-initial-state!))))

;; A transaction resumed after HTTP suspension requests a UI refresh even after
;; the original command's refresh has already been consumed.
(deftest suspended-transaction-refresh-test
  (let [requested (promise)
        release (promise)

        server
        (http-server/start!
          (fn respond-after-release [_]
            (deliver requested true)
            @release
            (http-server/response 200 "ready")))

        ^Stage stage
        (ui/run-now
          (doto (Stage.) (.setScene (Scene. (StackPane.)))))

        scene (.getScene stage)
        output (StringWriter.)]
    (try
      (binding [ui/*main-stage* (atom stage)]
        (test-util/with-temp-project-content
          {"/test.editor_script"
           [(str "return {get_commands = function() return {{label = 'Test', locations = {'Edit'}, run = function()"
                 " http.request('" (http-server/local-url server) "/wait')"
                 " editor.transact {editor.tx.set('/game.project', 'display.width', 321)}"
                 " print(editor.get('/game.project', 'display.width'))"
                 " end}} end}")]}
          (reload-editor-scripts! project
                                  :display-output! (fn capture-output [_ text]
                                                     (doto output (.append ^String text) (.append \newline))))
          (let [^CompletableFuture running
                (handler/run (handler/active
                               (:command (last (handler/realize-menu :editor.app-view/edit-end)))
                               (eval-handler-contexts :global [])
                               {}))]
            (is (= true (deref requested 5000 false)))
            (ui/run-now (ui/user-data! scene ::ui/refresh-requested? false))
            (deliver release true)
            (.get running 5 TimeUnit/SECONDS)
            (ui/run-now (is (true? (ui/user-data scene ::ui/refresh-requested?))))
            (expect-script-output "321\n" output))))
      (finally
        (deliver release true)
        (http-server/stop! server 0)))))

(deftest save-test
  (test-util/with-scratch-project "test/resources/editor_extensions/save_test"
    (let [output (atom [])
          _ (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
          handler+context (handler/active
                            (:command (first (handler/realize-menu :editor.asset-browser/context-menu-end)))
                            (eval-handler-contexts :asset-browser [])
                            {})]
      @(handler/run handler+context)
      ;; see test.editor_script: it uses editor.transact() to set a file text, then reads
      ;; the file text from file system, then saves, then reads it again.
      (is (= [[:out "file read: before save = 'Initial text', after save = 'New text'"]]
             @output)))))

(deftest resource-attributes-test
  (test-util/with-loaded-project "test/resources/editor_extensions/resource_attributes_project"
    (let [output (atom [])]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; see test.editor script: it uses editor.resource_attributes with different resource
      ;; paths and prints results
      (is (= [[:out "test '/': exists = true, file = false, directory = true)"]
              [:out "test '/game.project': exists = true, file = true, directory = false)"]
              [:out "test '/does_not_exist.txt': exists = false, file = false, directory = false)"]
              [:out "test 'not_a_resource_path.go': error"]]
             @output)))))

(deftest open-resource-test
  (test-util/with-loaded-project "test/resources/editor_extensions/open_resource_project"
    (g/transact
      (concat
        (cljfx-form-view/register-view-types workspace)
        (code-view/register-view-types workspace)))
    (resource-types/register-resource-types! workspace)
    (let [output (atom [])]
      (reload-editor-scripts! project
                              :display-output! #(swap! output conj [%1 %2])
                              :open-resource! (fn [resource opts]
                                                (swap! output conj [:open-resource
                                                                    (resource/proj-path resource)
                                                                    (some-> opts :selected-view-type :id)
                                                                    (:cursor-range opts)])))
      (run-edit-menu-test-command!)
      ;; see test.editor script: it uses editor.open_resource with different resource
      ;; paths and prints results
      (is (= [[:open-resource "/game.project" nil nil]
              [:out "Open '/game.project': ok"]
              [:out "Open '/does_not_exist.txt': error"]
              [:out "Open 'not_a_resource_path.go': error"]
              [:open-resource "/game.project" :form nil]
              [:out "Open form view: ok"]
              [:open-resource "/test.editor_script" :code (data/->CursorRange (data/->Cursor 2 1) (data/->Cursor 2 1))]
              [:out "Open code position: ok"]
              [:out "Open args without view: error"]]
             @output)))))

(deftest coercer-test
  (let [vm (vm/make)
        coerce #(coerce/coerce vm %1 (apply rt/->varargs %&))]

    (testing "enum"
      (let [foo-str "foo"
            enum (coerce/enum 1 4 false foo-str :bar)]
        (is (= 1 (coerce enum 1)))
        (is (= false (coerce enum false)))
        (is (identical? foo-str (coerce enum "foo")))
        (is (= :bar (coerce enum "bar")))
        (is (thrown? LuaError (coerce enum "something else")))))

    (testing "const"
      (let [foo-str "foo"
            const (coerce/const foo-str)]
        (is (identical? foo-str (coerce const "foo")))
        (is (thrown? LuaError (coerce const 12)))))

    (testing "string"
      (is (= "foo" (coerce coerce/string "foo")))
      (is (thrown? LuaError (coerce coerce/string 1))))

    (testing "integer"
      (is (= 15 (coerce coerce/integer 15)))
      (is (thrown? LuaError (coerce coerce/integer 15.5))))

    (testing "number"
      (is (= 15 (coerce coerce/number 15)))
      (is (= 15.5 (coerce coerce/number 15.5)))
      (is (thrown? LuaError (coerce coerce/number "12"))))

    (testing "tuple"
      (let [tuple (coerce/tuple coerce/string (coerce/one-of coerce/null coerce/integer))]
        (is (= ["asd" 4] (coerce tuple ["asd" 4])))
        (is (= ["asd" 4] (coerce tuple ["asd" 4 "skipped-extra"])))
        (is (= ["asd" nil] (coerce tuple ["asd"])))
        (is (= ["asd" 4] (coerce tuple {1 "asd" 10 "foo" 2 4})))
        (is (thrown? LuaError (coerce tuple [])))
        (is (thrown? LuaError (coerce tuple "not-a-table")))
        (is (thrown? LuaError (coerce tuple 42)))))

    (testing "untouched"
      (let [v (vm/->lua {:a 1})]
        (is (identical? v (coerce coerce/untouched v)))))

    (testing "null"
      (is (nil? (coerce coerce/null nil)))
      (is (thrown? LuaError (coerce coerce/null false)))
      (is (thrown? LuaError (coerce coerce/null 12))))

    (testing "boolean"
      (is (true? (coerce coerce/boolean true)))
      (is (false? (coerce coerce/boolean false)))
      (is (thrown? LuaError (coerce coerce/boolean nil)))
      (is (thrown? LuaError (coerce coerce/boolean "asd"))))

    (testing "to-boolean"
      (is (true? (coerce coerce/to-boolean true)))
      (is (false? (coerce coerce/to-boolean false)))
      (is (false? (coerce coerce/to-boolean nil)))
      (is (true? (coerce coerce/to-boolean "asd"))))

    (testing "any"
      (is (= {:a 1} (coerce coerce/any {:a 1})))
      (is (= "foo" (coerce coerce/any "foo")))
      (is (= [1 2 3] (coerce coerce/any [1 2 3])))
      (is (= false (coerce coerce/any false))))

    (testing "userdata"
      (let [obj (Object.)]
        (is (identical? obj (coerce coerce/userdata obj))))
      (is (= :key (coerce coerce/userdata (vm/wrap-userdata :key))))
      (is (thrown? LuaError (coerce coerce/userdata "key")))
      (is (= inc (coerce coerce/userdata inc))))

    (testing "function"
      (let [f (vm/invoke-1 vm (vm/bind (vm/read "return function() end" "test.lua") vm))]
        (is (identical? f (coerce coerce/function f)))
        ;; Clojure's functions are wrapped in userdata
        (is (thrown? LuaError (coerce coerce/function inc)))))

    (testing "wrap-with-pred"
      (let [with-pred (coerce/wrap-with-pred coerce/integer even? "should be even")]
        (is (= 2 (coerce with-pred 2)))
        (is (thrown? LuaError (coerce with-pred 1)))
        (is (thrown? LuaError (coerce with-pred "not an int")))))

    (testing "vector-of"
      (is (= [] (coerce (coerce/vector-of coerce/string) {:a 1}))) ;; non-integer keys are ignored
      (is (= [] (coerce (coerce/vector-of coerce/string) {})))
      (is (= ["a"] (coerce (coerce/vector-of coerce/string) {1 "a" :key "val"})))
      (is (= ["a"] (coerce (coerce/vector-of coerce/string) {1 "a" -1 "b" 0 "c"}))) ;; non-positive keys are ignored
      (is (= [1 2 3] (coerce (coerce/vector-of coerce/integer) [1 2 3])))
      ;; nil usually ends the array part...
      (is (= [1 2 3] (coerce (coerce/vector-of coerce/any) [1 2 3 nil 5])))
      ;; ...but not always:
      (is (= [1 2 3 4 5 6 7 8 9 10 nil 5] (coerce (coerce/vector-of (coerce/one-of coerce/integer coerce/null))
                                                  [1 2 3 4 5 6 7 8 9 10 nil 5])))
      (is (= [] (coerce (coerce/vector-of (coerce/one-of coerce/integer coerce/null)) {5 5})))
      (is (thrown? LuaError (coerce (coerce/vector-of coerce/integer) [1 2 3 4 5 6 7 8 9 10 nil 5])))
      (testing "min-count"
        (is (= [1 2] (coerce (coerce/vector-of coerce/any :min-count 2) [1 2])))
        (is (= [1 2 3] (coerce (coerce/vector-of coerce/any :min-count 2) [1 2 3])))
        (is (thrown? LuaError (coerce (coerce/vector-of coerce/any :min-count 2) [1]))))
      (testing "distinct"
        (is (= [1 2 3] (coerce (coerce/vector-of coerce/any :distinct true) [1 2 3])))
        (is (thrown? LuaError (coerce (coerce/vector-of coerce/any :distinct true) [1 2 1])))))

    (testing "hash-map"
      (is (= {:a 1} (coerce (coerce/hash-map :req {:a coerce/integer}) {:a 1})))
      (is (= {"a" 1} (coerce (coerce/hash-map :req {"a" coerce/integer}) {:a 1})))
      (is (thrown? LuaError (coerce (coerce/hash-map :req {:a coerce/integer}) {})))
      (is (thrown? LuaError (coerce (coerce/hash-map :req {:a coerce/integer}) {:a "not-an-int"})))
      (is (thrown? LuaError (coerce (coerce/hash-map :req {:a coerce/integer}) "not a table")))
      (is (= {} (coerce (coerce/hash-map :opt {:a coerce/integer}) {})))
      (is (= {} (coerce (coerce/hash-map :opt {:a coerce/integer}) {:x 1 :y 2})))
      (is (thrown? LuaError (coerce (coerce/hash-map :opt {:a coerce/integer}) {:x 1 :y 2 :a "not-an-int"})))
      (is (= {:a 1} (coerce (coerce/hash-map :opt {:a coerce/integer}) {:x 1 :y 2 :a 1})))
      (is (= {:a 1} (coerce (coerce/hash-map
                              :req {:a coerce/integer}
                              :opt {:b coerce/integer})
                            {:a 1})))
      (is (= {:a 1 :b 2} (coerce (coerce/hash-map
                                   :req {:a coerce/integer}
                                   :opt {:b coerce/integer})
                                 {:a 1 :b 2})))
      (is (thrown? LuaError (coerce (coerce/hash-map :extra-keys false) {:a 1})))
      (is (thrown? LuaError (coerce (coerce/hash-map :opt {:b coerce/integer} :extra-keys false) {:a 1})))
      (is (= {:a 1} (coerce (coerce/hash-map :opt {:a coerce/integer} :extra-keys false) {:a 1})))
      (is (= {:a 1} (coerce (coerce/hash-map :req {:a coerce/integer} :extra-keys false) {:a 1}))))

    (testing "one-of"
      (is (= "foo" (coerce (coerce/one-of coerce/string coerce/integer) "foo")))
      (is (= 12 (coerce (coerce/one-of coerce/string coerce/integer) 12)))
      (is (thrown? LuaError (coerce (coerce/one-of coerce/string coerce/integer) false))))

    (testing "by-key"
      (let [by-key (coerce/by-key :type
                                  {:rect (coerce/hash-map :req {:width coerce/number
                                                                :height coerce/number})
                                   :circle (coerce/hash-map :req {:radius coerce/number})})]
        (is (= {:type :rect :width 15 :height 20}
               (coerce by-key {"type" "rect" "width" 15.0 "height" 20.0})))
        (is (= {:type :circle :radius 42.5}
               (coerce by-key {"type" "circle" "radius" 42.5 "extra_key" "ignored"})))
        (is (thrown? LuaError (coerce by-key {"type" "rect" "radius" 25})))
        (is (thrown? LuaError (coerce by-key {"type" "dot"})))
        (is (thrown? LuaError (coerce by-key {"kind" "rect"})))
        (is (thrown? LuaError (coerce by-key "not a table")))
        (is (thrown? LuaError (coerce by-key 42)))))

    (testing "regex"
      (let [empty (coerce/regex)]
        (is (= {} (coerce empty)))
        (is (thrown-with-msg? LuaError #"nil is unexpected" (coerce empty nil)))
        (is (thrown-with-msg? LuaError #"1 is unexpected" (coerce empty 1))))
      (let [all-required (coerce/regex :first-name coerce/string
                                       :last-name coerce/string
                                       :age coerce/integer)]
        (is (= {:first-name "Foo"
                :last-name "Bar"
                :age 18}
               (coerce all-required "Foo" "Bar" 18)))
        (is (thrown-with-msg? LuaError #"more arguments expected" (coerce all-required "Foo" "Bar")))
        (is (thrown-with-msg? LuaError #"0 is unexpected" (coerce all-required "Foo" "Bar" 12 0))))

      (let [some-optional (coerce/regex :path coerce/string
                                        :method :? (coerce/enum :get :post :put :delete :head :options)
                                        :as :? (coerce/enum :string :json))]
        (is (= {:path "/foo" :method :get :as :json}
               (coerce some-optional "/foo" :get :json)))
        (is (= {:path "/foo" :as :json} (coerce some-optional "/foo" :json)))
        (is (= {:path "/foo" :method :options} (coerce some-optional "/foo" :options)))
        (is (= {:path "/foo"} (coerce some-optional "/foo")))
        (is (thrown-with-msg? LuaError #"true is not a string" (coerce some-optional true))))
      (let [required-after-optional (coerce/regex :string coerce/string
                                                  :boolean :? coerce/boolean
                                                  :integer coerce/integer)]
        (is (= {:string "foo" :boolean true :integer 1} (coerce required-after-optional "foo" true 1)))
        (is (= {:string "foo" :integer 1} (coerce required-after-optional "foo" 1)))
        (is (thrown-with-msg? LuaError #"more arguments expected" (coerce required-after-optional "foo")))
        (is (thrown-with-msg? LuaError #"(\"bar\" is not a boolean)\n.+(\"bar\" is not an integer)" (coerce required-after-optional "foo" "bar")))))))

(def ^:private expected-resource-children-test-output
  "Root contains assets: true
Library contains logo: true
/assets
/assets/triangle.gltf
/assets/triangle.gltf/images
/assets/triangle.gltf/images/Albedo_0.png
/assets/triangle.gltf/materials
/assets/triangle.gltf/materials/Paint_0.material
/assets/triangle.gltf/meshes
/assets/triangle.gltf/meshes/Triangle_0
File children: 0
Collection resource children: 0
Collection scene children: 1
Missing path: /missing not found
Relative path rejected: true
Non-string rejected: true
Missing argument rejected: true
Extra argument rejected: true
")

(deftest resource-children-test
  (test-util/with-loaded-project "test/resources/editor_extensions/resource_children_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-resource-children-test-output out))))

(def ^:private expected-fetch-libraries-test-output
  "fetch libraries: ok
resource exists after fetch: true
fetch missing libraries: error
resource exists after failed fetch: false
")

(deftest fetch-libraries-test
  (test-util/with-scratch-project "test/resources/editor_extensions/fetch_libraries_test"
    (with-open [_server (http-server/start! test-util/lib-server-handler :port 58091)]
      (let [out (StringBuilder.)]
        (reload-editor-scripts!
          project
          :display-output! #(doto out (.append %2) (.append \newline))
          :fetch-libraries! (fn fetch-libraries! []
                              (future/io
                                ;; Deliberately call library/fetch! directly to exercise failed fetch reporting.
                                (let [lib-results (library/fetch!
                                                    (workspace/project-directory workspace)
                                                    (project/project-dependencies project)
                                                    progress/null-render-progress!)]
                                  (ui/run-now
                                    (workspace/set-project-dependencies! workspace lib-results)
                                    (workspace/resource-sync! workspace [] progress/null-render-progress!))
                                  [lib-results true]))))
        (run-edit-menu-test-command!)
        (expect-script-output expected-fetch-libraries-test-output out)))))

(def ^:private expected-outline-selection-parent-chain-test-output
  "outline.child.can_get_parent=true
outline.child.has_parent_property=true
outline.parent.is_nil=false
outline.parent.can_get_id=true
outline.parent.id=go
outline.parent.has_parent_property=true
outline.parent.can_get_parent=true
outline.grandparent.is_nil=false
outline.grandparent.can_get_parent=false
scene.node.can_get_parent=false
scene.node.has_parent_property=false
scene.node.get_parent_succeeds=false
")

;; Real graph-based Outline selections retain the ancestry required by Lua's
;; parent lookup, including when no native Outline component is mounted.
(deftest outline-selection-parent-chain-test
  (test-util/with-loaded-project "test/resources/editor_extensions/outline_parent_project"
    (let [out (StringBuilder.)
          _ (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
          resource-node (test-util/resource-node project "/main/main.collection")
          sprite-entry (test-util/outline-entry resource-node [0 0])
          sprite-node-id (:node-id (outline/entry-item sprite-entry))

          outline-selection
          (ui/run-now
            (test-util/open-tab! project app-view "/main/main.collection")
            (let [outline-view (outline-view/make-outline-view)]
              (g/transact
                [(g/connect app-view :outline-selection outline-view :selection)
                 (g/connect resource-node :node-outline outline-view :active-outline)
                 (g/connect resource-node :_node-id outline-view :active-resource-node)])
              (app-view/select! app-view [sprite-node-id])
              (g/node-value outline-view :selected-entries)))

          run-command!
          (fn run-command! [location context-name selection label]
            (let [command-contexts
                  (eval-handler-contexts context-name selection)

                  menu-items (handler/realize-menu location)

                  handler+context
                  (coll/some
                    (fn [{:keys [command]}]
                      (let [handler+context
                            (handler/active command command-contexts {})]
                        (when (and handler+context (= label (handler/label handler+context)))
                          handler+context)))
                    menu-items)]
              (assert handler+context "Test bug: undefined test command")
              (is (handler/enabled? handler+context))
              @(handler/run handler+context)))]
      (run-command! :editor.outline-view/context-menu-end :outline outline-selection "Outline Parent Chain Test")
      (run-command! :editor.scene-selection/context-menu-end :workbench [sprite-node-id] "Scene Parent Chain Test")
      (expect-script-output expected-outline-selection-parent-chain-test-output out))))

(deftest external-file-attributes-test
  (test-util/with-loaded-project "test/resources/editor_extensions/external_file_attributes_project"
    (let [output (atom [])]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; see test.editor_script: it uses editor.external_file_attributes() to
      ;; get fs information about 3 paths, and then prints it
      (is (= [[:out "path = '.', exists = true, file = false, directory = true"]
              [:out "path = 'game.project', exists = true, file = true, directory = false"]
              [:out "path = 'does_not_exist.txt', exists = false, file = false, directory = false"]]
             @output)))))

(def expected-ui-test-output
  "editor.ui.image({}) => {} must have the \"image\" key
editor.ui.image({image = false}) => false is not a string
editor.ui.image({image = 'foo', width = false}) => false is not a number
editor.ui.image({image = 'foo', width = -1}) => -1 is not positive
editor.ui.dialog({title = 'Dialog title', width = false}) => false is not a number
editor.ui.dialog({title = 'Dialog title', height = -1}) => -1 is not positive
editor.ui.dialog({title = 'Dialog title', resizable = 1}) => 1 is not a boolean
editor.ui.check_box({indeterminate = 1}) => 1 is not a boolean
editor.ui.tab({}) => {} must have the \"text\" key
")

(deftest ui-test
  (test-util/with-loaded-project "test/resources/editor_extensions/ui_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      ;; see test.editor_script: it creates a lot of ui components that should
      ;; form a valid UI tree. In case of any errors the output will get error
      ;; entries.
      (expect-script-output expected-ui-test-output out))))

(deftest prefs-round-trip-test
  (test-util/with-loaded-project "test/resources/editor_extensions/prefs_round_trip_project"
    (let [output (atom [])
          prefs (prefs/project
                  "test/resources/editor_extensions/prefs_round_trip_project"
                  (test-util/make-test-prefs))
          _ (reload-editor-scripts! project
                                    :prefs prefs
                                    :display-output! #(swap! output conj [%1 %2]))
          all-keys (mapv (comp name key) (:properties (prefs/schema prefs [])))
          _ (prefs/set! prefs [:test :prefs-keys] all-keys)
          initial-prefs (prefs/get prefs [])
          ;; See test.editor_script: it iterates over every 'test.prefs-keys'
          ;; preference, gets the value, and then sets the same value back.
          ;; This get->set->get round-tripping should not cause any errors, and
          ;; should not change any values
          _ (run-edit-menu-test-command!)]
      ;; no output => no runtime errors
      (is (= [] @output))
      ;; the prefs are unchanged
      (is (= initial-prefs (prefs/get prefs []))))))

(deftest prefs-set-test
  (test-util/with-loaded-project "test/resources/editor_extensions/prefs_get_set_test"
    (let [output (atom [])
          prefs (prefs/project
                  "test/resources/editor_extensions/prefs_get_set_test"
                  (test-util/make-test-prefs))]
      (reload-editor-scripts! project
                              :prefs prefs
                              :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; See test.editor_script: it defines prefs for every available schema,
      ;; then, for every pref it sets a value, gets it and prints it (possibly
      ;; with some metadata), then sets it to another value, and then gets and
      ;; prints it again
      (is (= [[:out "array: table 0"]
              [:out "array: table 2 foo bar"]
              [:out "boolean: boolean false"]
              [:out "boolean: boolean true"]
              [:out "enum: number 1"]
              [:out "enum: string foo"]
              [:out "integer: 42"]
              [:out "integer: 43"]
              [:out "keyword: string foo-bar"]
              [:out "keyword: string code-view"]
              [:out "number: 12.3"]
              [:out "number: 0.1"]
              [:out "one_of: a string"]
              [:out "one_of: 17"]
              [:out "object: table foo"]
              [:out "object: table bar"]
              [:out "object: table baz"]
              [:out "object of: table foo = true, bar = false"]
              [:out "object of: table foo = false, bar = true"]
              [:out "set: table foo = true, bar = true"]
              [:out "set: table foo = true, bar = nil"]
              [:out "string: a string"]
              [:out "string: another_string"]
              [:out "password: password"]
              [:out "password: another_password"]
              [:out "tuple: a string 12"]
              [:out "tuple: another string 42"]]
             @output)))))

(deftest prefs-schema-test
  (test-util/with-loaded-project "test/resources/editor_extensions/prefs_schema_errors"
    (let [output (atom [])
          prefs (prefs/project
                  "test/resources/editor_extensions/prefs_schema_errors"
                  (test-util/make-test-prefs))]
      (reload-editor-scripts! project
                              :prefs prefs
                              :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; See the test project:
      ;; - /not_an_object_schema.editor_script defines a schema that is not
      ;;   an object
      ;; - /conflict_a.editor_script and /conflict_b.editor_script define
      ;;   conflicting schemas
      ;; - /builtin_conflict.editor_script defines a schema that conflicts with
      ;;   a built-in editor schema (sets 'bundle' to boolean)
      ;; - /test.editor_script accesses prefs defined by other editor scripts
      (is (= #{[:err "Omitting prefs schema definition for path '': '/not_an_object_schema.editor_script' defines a schema that conflicts with the editor schema"]
               [:err "Omitting prefs schema definition for path 'bundle': '/builtin_conflict.editor_script' defines a schema that conflicts with the editor schema"]
               [:err "Omitting prefs schema definition for path 'test.conflict': conflicts with another editor script schema"]
               [:out "pcall(editor.prefs.get, 'test.only-in-a') => true, a"]
               [:out "pcall(editor.prefs.get, 'test.only-in-b') => true, b"]
               [:out "pcall(editor.prefs.get, 'test.conflict') => false, No schema defined for prefs path 'test.conflict'"]
               [:out "pcall(editor.prefs.get, 'bundle.variant') => true, debug"]}
             (set @output))))))

(deftest prefs-test
  (testing "dot-separated paths parsing"
    (are [s path] (= path (prefs-functions/parse-dot-separated-path s))
      "foo.bar.baz" [:foo :bar :baz]
      "foo-bar.baz" [:foo-bar :baz]
      "foo-bar_baz" [:foo-bar_baz]
      "3d" [:3d])
    (are [s re] (thrown-with-msg? LuaError (re-pattern re) (prefs-functions/parse-dot-separated-path s))
      "" "Key path element cannot be empty"
      "." "Key path element cannot be empty"
      "foo." "Key path element cannot be empty"
      ".foo" "Key path element cannot be empty"
      "foo..bar" "Key path element cannot be empty"
      "foo.bar..." "Key path element cannot be empty"

      "with space" "Invalid identifier character"
      "brace{" "Invalid identifier character"
      "brace[" "Invalid identifier character"
      ":colon" "Invalid identifier character"
      "hash#" "Invalid identifier character"
      "hash#" "Invalid identifier character"
      "\\backslash" "Invalid identifier character"
      "/slash" "Invalid identifier character"
      "^hat" "Invalid identifier character"
      "%percent" "Invalid identifier character")))

(deftest json-test
  (test-util/with-loaded-project "test/resources/editor_extensions/json_project"
    (let [output (atom [])]
      (reload-editor-scripts! project :display-output! #(swap! output conj [%1 %2]))
      (run-edit-menu-test-command!)
      ;; See test.editor_script: it prints various json encode/decode results
      (is (= [[:out "Testing encoding..."]
              [:out "json.encode(1) => 1"]
              [:out "json.encode(\"foo\") => \"foo\""]
              [:out "json.encode(nil) => null"]
              [:out "json.encode(true) => true"]
              [:out "json.encode({num = 1}) => {\"num\":1}"]
              [:out "json.encode({bools = {true, false, true}}) => {\"bools\":[true,false,true]}"]
              [:out "json.encode({empty_table_as_object = {}}) => {\"empty_table_as_object\":{}}"]
              [:out "json.encode({[{\"object\"}] = {}}) => error"]
              [:out "json.encode({fn = function() end}) => error"]
              [:out "Testing decoding..."]
              [:out "json.decode('1') => 1"]
              [:out "json.decode('{\"a\":1}') => {a = 1}"]
              [:out "json.decode('{\"null_is_omitted\": null}') => {}"]
              [:out "json.decode('[false, true, null, 4, \"string\"]') => {false, true, nil, 4, \"string\"}"]
              [:out "json.decode('{\"a\": [{\"b\": 4},42]}') => {a = {{b = 4}, 42}}"]
              [:out "json.decode('true false \"string\" [] {}', {all = true}) => {true, false, \"string\", {}, {}}"]
              [:out "json.decode('fals') => error"]
              [:out "json.decode('true {', {all = true}) => error"]]
             @output)))))

(def expected-pprint-output
  "scalars:
1
true
<function: print>
\"string\"
empty:
{} --[[0x0]]
array only:
{ --[[0x1]]
  1,
  2,
  3,
  \"a\"
}
hash only:
{ --[[0x2]]
  a = 1,
  b = 2
}
array and hash:
{ --[[0x3]]
  1,
  2,
  a = 3,
  b = 4
}
non-identifier keys:
{ --[[0x4]]
  [\"foo-bar\"] = 1
}
circular refs:
{ --[[0x5]]
  1,
  2,
  circular_ref = <table: 0x5>
}
nesting:
{ --[[0x6]]
  1,
  false,
  { --[[0x7]]
    a = 1
  },
  { --[[0x8]]
    [{ --[[0x9]]
      \"table\",
      \"key\"
    }] = 1
  },
  \"a\"
}
")

(deftest pprint-test
  (test-util/with-loaded-project "test/resources/editor_extensions/pprint-test"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-pprint-output out))))

(def expected-http-test-output
  "GET http://localhost:23000 => error (ConnectException)
GET not-an-url => error (URI with undefined scheme)
HEAD http://localhost:23456 => 200
GET http://localhost:23456 => 200
GET http://localhost:23456/redirect/foo as string => 200
\"successfully redirected\"
GET http://localhost:23456/json as json => 200
{ --[[0x0]]
  a = 1,
  b = { --[[0x1]]
    true
  }
}
POST http://localhost:23456/echo {\"y\":\"foo\",\"x\":4} as json => 200
{ --[[0x2]]
  y = \"foo\",
  x = 4
}
POST http://localhost:23456/echo hello world! as string => 200
\"hello world!\"
GET http://localhost:23456/download as string => error ({as = \"string\", path = \"downloaded.txt\"} does not satisfy any of its requirements:
- {as = \"string\", path = \"downloaded.txt\"} specifies mutually exclusive 'as' and 'path' options
- {as = \"string\", path = \"downloaded.txt\"} is not nil)
download into project => 200
resource exists before/after: false/true
\"downloaded content\"
download outside project => 200
path matches: true
")

(deftest http-test
  (test-util/with-temp-dir! outside-directory
    (test-util/with-scratch-project "test/resources/editor_extensions/http_project"
      (let [outside-path (path/of outside-directory "downloaded.txt")
            server (http-server/start!
                     (http-server/router-handler
                       {"/redirect/foo" {"GET" (constantly (http-server/redirect "/foo"))}
                        "/foo" {"GET" (constantly (http-server/response 200 "successfully redirected"))}
                        "/" {"GET" (constantly (http-server/response 200 ""))}
                        "/json" {"GET" (constantly (http-server/json-response {:a 1 :b [true]}))}
                        "/echo" {"POST" (fn [request] (http-server/response 200 (:body request)))}
                        "/download" {"GET" (constantly (http-server/response 200 "downloaded content"))}
                        "/outside-path" {"GET" (constantly (http-server/response 200 (str outside-path)))}})
                     :port 23456)
            out (StringBuilder.)]
        (try
          (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
          ;; See test.editor_script: the test invokes http.request with various options and prints results
          (run-edit-menu-test-command!)
          (expect-script-output expected-http-test-output out)
          (finally
            (http-server/stop! server 0)))))))

(def ^:private resource-io-test-output
  "editor.create_resources({{\"/test/config.json\", \"{\\\"test\\\": true}\"}}) => ok!
/test
  /config.json
/test/config.json:
{ --[[0x0]]
  text = \"{\\\"test\\\": true}\"
}
editor.create_resources({\"/test/npc.go\", \"/test/npc.collection\"}) => ok!
/test
  /config.json
  /npc.collection
  /npc.go
/test/npc.go:
{ --[[0x1]]
  components = {} --[[0x2]]
}
/test/npc.collection:
{ --[[0x3]]
  name = \"npc\"
}
editor.create_resources({\"/test/UPPER.COLLECTION\"}) => ok!
/test
  /config.json
  /npc.collection
  /npc.go
  /UPPER.COLLECTION
/test/UPPER.COLLECTION:
{ --[[0x4]]
  name = \"UPPER\"
}
editor.create_resources({\"/test/../../../outside.txt\"}) => Can't create /test/../../../outside.txt: outside of project directory
/test
  /config.json
  /npc.collection
  /npc.go
  /UPPER.COLLECTION
editor.create_resources({\"/test/npc.go\"}) => Resource already exists: /test/npc.go
/test
  /config.json
  /npc.collection
  /npc.go
  /UPPER.COLLECTION
editor.create_resources({\"/test/repeated.go\", \"/test/repeated.go\"}) => Resource repeated more than once: /test/repeated.go
/test
  /config.json
  /npc.collection
  /npc.go
  /UPPER.COLLECTION
editor.create_resources({{\"/test/invalid.go\", \"\\\"name\\\":\\\"invalid\\\"\"}}) => Created resources are invalid: /test/invalid.go
/test
  /config.json
  /invalid.go
  /npc.collection
  /npc.go
  /UPPER.COLLECTION
editor.tx.set(\"/test/invalid.go\", \"text\", ...) => Cannot edit defective resource: /test/invalid.go
editor.tx.add(\"/test/invalid.go\", \"components\", ...) => Cannot edit defective resource: /test/invalid.go
editor.tx.clear(\"/test/invalid.go\", \"components\") => Cannot edit defective resource: /test/invalid.go
editor.tx.remove(\"/test/invalid.go\", \"components\", ...) => Cannot edit defective resource: /test/invalid.go
editor.tx.reorder(\"/test/invalid.go\", \"components\", ...) => Cannot edit defective resource: /test/invalid.go
editor.tx.reset(\"/test/invalid.go\", \"text\") => Cannot edit defective resource: /test/invalid.go
")

(deftest resources-io-test
  (log/without-logging
    (test-util/with-scratch-project "test/resources/editor_extensions/resources_io_project"
      (let [out (StringBuilder.)]
        (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
        (run-edit-menu-test-command!)
        (expect-script-output resource-io-test-output out)))))

;; Resource creation must report load-fn failures even when parsing succeeds.
;; An unresolved collection child is validated only when the node is loaded.
(deftest create-resources-reports-load-errors-test
  (log/without-logging
    (test-util/with-scratch-project "test/resources/empty_project"
      (reload-editor-scripts! project)
      (g/let-ec [rt (:rt (extensions/ext-state project evaluation-context))

                 create-invalid-collection
                 (->> (rt/read "local ok, message = pcall(editor.create_resources, {
                              {'/invalid.collection', [[
                                  name: 'invalid'
                                  embedded_instances {
                                      id: 'parent'
                                      data: ''
                                      children: 'missing'
                                  }
                              ]]}
                          })
                          return {ok, message}")
                      (rt/bind rt))]
        (is (= [false "Created resources are invalid: /invalid.collection"]
               (rt/->clj rt @(rt/invoke-suspending-1 rt create-invalid-collection))))
        (let [node-id (project/get-resource-node project "/invalid.collection")]
          (is (= "invalid" (:name (g/node-value node-id :source-value))))
          (is (resource-node/loaded? node-id))
          (is (g/defective? node-id))
          (is (= "Unresolved child id 'missing' referenced by parent 'parent'."
                 (some-> (g/node-value node-id :save-value) :user-data :exception ex-message))))))))

(defn- expected-zip-test-output [root]
  (str "Testing zip.pack...
A file:
zip.pack('gitignore.zip', {'.gitignore'}) => ok
A directory:
zip.pack('foo.zip', {'foo'}) => ok
Multiple:
zip.pack('multiple.zip', {'foo', {'foo', 'bar'}, '.gitignore', {'game.project', 'settings.ini'}}) => ok
Outside:
zip.pack('outside.zip', {{'" (System/getenv "PWD") "/project.clj', 'project.clj'}}) => ok
Stored method:
zip.pack('stored.zip', {method = 'stored'}, {'foo'}) => ok
Compression level 0:
zip.pack('level_0.zip', {level = 0}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 1:
zip.pack('level_1.zip', {level = 1}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 2:
zip.pack('level_2.zip', {level = 2}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 3:
zip.pack('level_3.zip', {level = 3}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 4:
zip.pack('level_4.zip', {level = 4}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 5:
zip.pack('level_5.zip', {level = 5}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 6:
zip.pack('level_6.zip', {level = 6}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 7:
zip.pack('level_7.zip', {level = 7}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 8:
zip.pack('level_8.zip', {level = 8}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Compression level 9:
zip.pack('level_9.zip', {level = 9}, {'foo', {'foo', 'bar'}, '.gitignore', 'game.project'}) => ok
Unix:
zip.pack('script.zip', {'script.sh'}) => ok
Mixed compression settings:
zip.pack('mixed.zip', {{'foo', '9', level = 9}, {'foo', '1', level = 1}, {'foo', '0', level = 0}, {'foo', 'stored', method = 'stored'}}) => ok
Archive path is a directory:
zip.pack('foo', {'game.project'}) => error: Output path is a directory: foo
Source path does not exist:
zip.pack('error.zip', {'does-not-exist.txt'}) => error: Source path does not exist: " (path/of root "does-not-exist.txt") "
Target path is absolute:
zip.pack('error.zip', {'" (System/getenv "HOME") "'}) => error: Target path must be relative: " (System/getenv "HOME") "
Target path is a relative path above root:
zip.pack('error.zip', {{'game.project', '../../game.project'}}) => error: Target path is above archive root: " (path/of "../../game.project") "
zip.pack('error.zip', {{'game.project', 'foo/bar/../../../../game.project'}}) => error: Target path is above archive root: " (path/of "../../game.project") "
Testing zip.unpack...
zip.unpack('script.zip', 'build', {'script.sh'}) => ok
Default conflict resolution is error:
zip.unpack('script.zip', 'build', {'script.sh'}) => error: Path already exists: " (path/of root "build/script.sh") "
Overwrite option:
zip.unpack('script.zip', 'build', {on_conflict = 'overwrite'}, {'script.sh'}) => ok
Skip:
zip.unpack('foo.zip', 'build/skip') => ok
build/skip/foo exists: true
build/skip/bar exists: false
zip.unpack('multiple.zip', 'build/skip', {on_conflict = 'skip'}) => ok
build/skip/foo exists: true
build/skip/bar exists: true
Overwrite can't replace directory with a file:
zip.unpack('script.zip', 'build/dir_conflict', {on_conflict = 'overwrite'}) => error: Can't overwrite directory: " (path/of root "build/dir_conflict/script.sh") "
Partial unpack:
zip.unpack('multiple.zip', 'build/subset', {'settings.ini'}) => ok
build/subset/settings.ini exists: true
build/subset/bar exists: false
build/subset/foo exists: false
Archive validation:
zip.unpack('does-not-exist.zip') => error: Archive path does not exist: " (path/of root "does-not-exist.zip") "
zip.unpack('foo') => error: Archive path is a directory: " (path/of root "foo") "
Paths validation:
zip.unpack('script.zip', 'build', {on_conflict = 'skip'}, {'foo/../../../bar'}) => error: Invalid argument:
- \"foo/../../../bar\" is above root
- {\"foo/../../../bar\"} is unexpected
zip.unpack('script.zip', 'build', {on_conflict = 'skip'}, {'/tmp'}) => error: Invalid argument:
- \"/tmp\" is absolute
- {\"/tmp\"} is unexpected
zip.unpack('script.zip', 'build', {on_conflict = 'skip'}, {'tmp/..'}) => error: Invalid argument:
- \"tmp/..\" is empty
- {\"tmp/..\"} is unexpected
Extract to parent:
zip.pack('build/nested/archive.zip', {'game.project'}) => ok
zip.unpack('build/nested/archive.zip') => ok
build/nested/game.project exists: true
"))

(deftest zip-test
  (test-util/with-scratch-project "test/resources/editor_extensions/zip_project"
    (let [root (workspace/project-directory workspace)
          list-entries (fn list-entries [path-str]
                         (with-open [zis (ZipArchiveInputStream. (io/input-stream (path/of root path-str)))]
                           (loop [acc (transient #{})]
                             (if-let [e (.getNextZipEntry zis)]
                               (recur (conj! acc (.getName e)))
                               (persistent! acc)))))
          size (fn size [path-str]
                 (path/byte-size (path/of root path-str)))
          list-methods (fn list-methods [path-str]
                         (with-open [zis (ZipArchiveInputStream. (io/input-stream (path/of root path-str)))]
                           (loop [acc (transient {})]
                             (if-let [e (.getNextZipEntry zis)]
                               (recur (assoc! acc (.getName e) (condp = (.getMethod e)
                                                                 ZipEntry/STORED :stored
                                                                 ZipEntry/DEFLATED :deflated)))
                               (persistent! acc)))))
          out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      ;; See test.editor_script: the script creates a bunch of archives and logs pack
      ;; arguments with the result of execution
      (expect-script-output (expected-zip-test-output root) out)
      (is (= #{".gitignore"} (list-entries "gitignore.zip")))
      (is (= #{"foo/bar.txt" "foo/long.txt" "foo/subdir/baz.txt"} (list-entries "foo.zip")))
      (is (= #{"foo/bar.txt" "foo/long.txt" "foo/subdir/baz.txt"
               "bar/bar.txt" "bar/long.txt" "bar/subdir/baz.txt"
               "settings.ini"
               ".gitignore"}
             (list-entries "multiple.zip")))
      (is (= #{"project.clj"} (list-entries "outside.zip")))
      ;; foo.zip and stored.zip are same archives with different compression methods
      (is (and (= (list-entries "foo.zip") (list-entries "stored.zip"))
               (< (size "foo.zip") (size "stored.zip"))))
      (is (<= (size "level_9.zip")
              (size "level_8.zip")
              (size "level_7.zip")
              (size "level_6.zip")
              (size "level_5.zip")
              (size "level_4.zip")
              (size "level_3.zip")
              (size "level_2.zip")
              (size "level_1.zip")
              (size "level_0.zip")))
      (is (= {"0/bar.txt" :deflated
              "0/long.txt" :deflated
              "0/subdir/baz.txt" :deflated
              "1/bar.txt" :deflated
              "1/long.txt" :deflated
              "1/subdir/baz.txt" :deflated
              "9/bar.txt" :deflated
              "9/long.txt" :deflated
              "9/subdir/baz.txt" :deflated
              "stored/bar.txt" :stored
              "stored/long.txt" :stored
              "stored/subdir/baz.txt" :stored}
             (list-methods "mixed.zip")))
      (when-not (os/is-win32?)
        (is (contains?
              (path/posix-file-permissions (path/of root "build" "script.sh"))
              PosixFilePermission/OWNER_EXECUTE))))))

(def expected-zlib-test-output
  "inflate zlib: hello
inflate gzip: hello
deflate hello: \\120\\94\\203\\72\\205\\201\\201\\7\\0\\6\\44\\2\\21
same as expected zlib buf: true
roundtrip: true
zlib.inflate(false) => bad argument: string expected, got boolean
zlib.deflate(false) => bad argument: string expected, got boolean
zlib.inflate('') => Failed to inflate buffer (Unexpected end of ZLIB input stream)
zlib.inflate('not-a-buf') => Failed to inflate buffer (incorrect header check)
")

(deftest zlib-test
  (test-util/with-scratch-project "test/resources/editor_extensions/zlib_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-zlib-test-output out))))

(def expected-http-server-test-output
  "Omitting conflicting routes for 'GET /test/conflict/same-path-and-method' defined in /test.editor_script
Omitting conflicting routes for '/command/{param}' defined in /test.editor_script (conflict with the editor's built-in routes)
Omitting conflicting routes for '/test/conflict/{param}' and '/test/conflict/no-param' defined in /test.editor_script
POST /test/echo/string 'hello' as string => 200
< content-length: 5
< content-type: text/plain; charset=utf-8
\"hello\"
POST /test/echo/json '{\"a\": 1}' as json => 200
< content-length: 7
< content-type: application/json
{ --[[0x0]]
  a = 1
}
GET /test/route-merging as string => 200
< content-length: 3
< content-type: text/plain; charset=utf-8
\"get\"
POST /test/route-merging as string => 200
< content-length: 4
< content-type: text/plain; charset=utf-8
\"post\"
PUT /test/route-merging as string => 200
< content-length: 3
< content-type: text/plain; charset=utf-8
\"put\"
GET /test/path-pattern/foo/bar as string => 200
< content-length: 22
< content-type: text/plain; charset=utf-8
\"key = foo, value = bar\"
GET /test/rest-pattern/a/b/c as string => 200
< content-length: 5
< content-type: text/plain; charset=utf-8
\"a/b/c\"
GET /test/files/not-found.txt as string => 404
< content-length: 0
\"\"
GET /test/files/test.txt as string => 200
< content-length: 9
< content-type: text/plain
\"test file\"
GET /test/files/test.json as json => 200
< content-length: 14
< content-type: application/json
{ --[[0x1]]
  test = true
}
GET /test/resources/not-found.txt as string => 404
< content-length: 0
\"\"
GET /test/resources/test.txt as string => 200
< content-length: 9
< content-type: text/plain
\"test file\"
GET /test/resources/test.json as json => 200
< content-length: 14
< content-type: application/json
{ --[[0x2]]
  test = true
}
POST /test/openapi/foo '{}' as string => 200
< content-length: 6
< content-type: text/plain; charset=utf-8
\"ok:foo\"
GET /openapi.json as json => 200
openapi route summary => OpenAPI route from script
openapi route has 200 => true
")

(deftest http-server-test
  (test-util/with-loaded-project "test/resources/editor_extensions/http_server_project"
    (with-open [server (http-server/start!
                         (web-server/make-dynamic-handler
                           ;; for testing conflicts with the built-in handlers
                           (merge (web-server/built-in-routes project)
                                  {"/command/{command}" {"POST" (constantly http-server/not-found)}})))]
      (let [out (StringBuilder.)]
        (reload-editor-scripts! project
                                :display-output! #(doto out (.append %2) (.append \newline))
                                :web-server server)
        (run-edit-menu-test-command!)
        (expect-script-output expected-http-server-test-output out)))))

(def ^:private expected-image-test-output
  "size image: 32,32
top-left: 255,0,0,255
top-right: 0,255,0,255
bottom-left: 0,0,255,255
bottom-right: 255,255,255,128
pixels: count=1024 checksum=620288
load_file missing: Image file does not exist: assets/missing.png
load_file unsupported: Unsupported image file: assets/not_image.txt
pixel x low: Pixel coordinate out of bounds: 0, 1
pixel x high: Pixel coordinate out of bounds: 33, 1
pixel y low: Pixel coordinate out of bounds: 1, 0
pixel y high: Pixel coordinate out of bounds: 1, 33
")

(deftest image-test
  (test-util/with-loaded-project "test/resources/editor_extensions/image_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-image-test-output out))))

(deftest eval-route-test
  (test-util/with-loaded-project
    (let [token "test-token"
          line-separator (System/lineSeparator)
          handler (web-server/make-dynamic-handler (ext.server/routes project token))
          displayed-output (atom [])]
      (with-open [server (http-server/start! handler)]
        (let [eval-lua! (fn eval-lua! [body]
                          @(http/request (str (http-server/local-url server) "/eval")
                                         :method "POST"
                                         :headers {"authorization" (str "Bearer " token)}
                                         :body body
                                         :as :string))]
          (testing "Requires initialized editor extension runtime."
            (let [{:keys [status body]} (eval-lua! "return 1")]
              (is (= 503 status))
              (is (= "Editor extension runtime is not ready\n" body))))
          (reload-editor-scripts! project
                                  :display-output! #(swap! displayed-output conj [%1 %2])
                                  :web-server server)
          (testing "Requires bearer token."
            (let [{:keys [status headers body]} @(http/request (str (http-server/local-url server) "/eval") :method "POST" :body "return 1" :as :string)]
              (is (= 401 status))
              (is (= "Bearer" (get headers "www-authenticate")))
              (is (= "Unauthorized\n" body)))
            (let [{:keys [status]} @(http/request (str (http-server/local-url server) "/eval")
                                                  :method "POST"
                                                  :headers {"authorization" "Bearer wrong-token"}
                                                  :body "return 1"
                                                  :as :string)]
              (is (= 401 status))))
          (testing "Prints and returned values."
            (let [{:keys [status headers body]} (eval-lua! "print('hello')\nio.stderr:write('err\\n')\nreturn 1, 'x', true")]
              (is (= 200 status))
              (is (= "text/plain; charset=utf-8" (get headers "content-type")))
              (is (= (str "hello" line-separator "err\n=> 1\n=> x\n=> true\n") body))))
          (testing "Return with no values."
            (let [{:keys [status body]} (eval-lua! "return")]
              (is (= 200 status))
              (is (= "" body))))
          (testing "Return nil."
            (let [{:keys [status body]} (eval-lua! "return nil")]
              (is (= 200 status))
              (is (= "=> nil\n" body))))
          (testing "Compile errors."
            (let [{:keys [status body]} (eval-lua! "return function(")]
              (is (= 422 status))
              (is (not (string/blank? body)))))
          (testing "Runtime errors include previous output."
            (let [{:keys [status body]} (eval-lua! "print('before')\nerror('boom')")]
              (is (= 422 status))
              (is (string/starts-with? body (str "before" line-separator)))
              (is (string/includes? body "boom"))))
          (testing "Suspending editor functions retain output capture."
            (let [{:keys [status body]} (eval-lua! "return editor.execute('git', 'status', {out = 'capture'})")]
              (is (= 200 status))
              (is (string/starts-with? body "=> "))))
          (testing "Output is captured in the response only."
            (reset! displayed-output [])
            (let [{:keys [status body]} (eval-lua! "print('captured')")]
              (is (= 200 status))
              (is (= (str "captured" line-separator) body))
              (is (= [] @displayed-output)))))))))

;; Generated material attribute properties must be readable and writable through
;; their Lua names, including names containing underscores or hyphens.
(deftest vertex-attribute-property-test
  (test-util/with-loaded-project "test/resources/editor_extensions/property_availability_project"
    (reload-editor-scripts! project)
    (let [material-node-id (project/get-resource-node project "/builtins/materials/particlefx.material")
          particlefx-node-id (project/get-resource-node project "/main/main.particlefx")
          emitter-node-id (-> (g/node-value particlefx-node-id :node-outline) :children first :node-id)
          original-value [1.0 1.0 1.0 1.0]
          override-value [0.25 0.5 0.75 0.875]]
      (doseq [attribute-name ["color" "tint_color" "tint-color"]]
        (testing attribute-name
          (g/set-property! material-node-id :attributes
            [{:name attribute-name
              :semantic-type :semantic-type-color
              :data-type :type-unsigned-byte
              :vector-type :vector-type-vec4
              :normalize true
              :values original-value}])
          (let [ext-key (str "attribute_0_" (string/replace attribute-name \- \_))]
            (g/with-auto-evaluation-context ec
              (let [{:keys [rt]} (extensions/ext-state project ec)
                    getter (graph/ext-value-getter emitter-node-id ext-key project ec)
                    setter (graph/ext-lua-value-setter emitter-node-id ext-key rt project ec)]
                (is (coll/any? #{ext-key} (graph/ext-readable-properties emitter-node-id project ec)))
                (is (some? getter))
                (is (some? setter))
                (when getter
                  (is (= original-value (getter))))
                (when setter
                  (g/transact (setter (rt/->lua override-value))))))
            (g/with-auto-evaluation-context ec
              (when-let [getter (graph/ext-value-getter emitter-node-id ext-key project ec)]
                (is (= override-value (getter))))))
          (is (= override-value
                 (get-in (g/node-value emitter-node-id :vertex-attribute-overrides)
                         [(graphics.types/attribute-name-key attribute-name) :values])))
          (is (= {:name attribute-name
                  :double-values {:v override-value}}
                 (select-keys (get-in (g/node-value particlefx-node-id :save-value)
                                      [:emitters 0 :attributes 0])
                              [:name :double-values])))
          (g/set-property! emitter-node-id :vertex-attribute-overrides {}))))))

(deftest property-availability-test
  (test-util/with-loaded-project "test/resources/editor_extensions/property_availability_project"
    (reload-editor-scripts! project)
    (g/with-auto-evaluation-context ec
      (let [{:keys [rt]} (extensions/ext-state project ec)]
        (->> (g/node-value project :node-id+resources ec)
             (e/map #(g/node-value (% 0) :node-outline ec))
             (e/mapcat #(tree-seq :children :children %))
             (e/mapcat (fn [outline]
                         (->> [(g/node-value (:node-id outline) :_properties ec)]
                              properties/coalesce
                              :properties
                              vals
                              (e/map #(assoc % :outline outline)))))
             (run! (fn [{:keys [outline key] :as p}]
                     (let [{:keys [node-id]} outline
                           ext-key (string/replace (name key) \- \_)]
                       (is (some? (graph/ext-value-getter node-id ext-key project ec)))
                       (when-not (properties/read-only? p)
                         (is (some? (graph/ext-lua-value-setter node-id ext-key rt project ec))))))))))))

(def ^:private attachment-materialization-test-resources
  {"/test.go" {}

   "/test.collection"
   {:name "test"
    :instances [{:id "child" :prototype "/test.go"}]}

   "/test.atlas"
   {:images [{:image "/builtins/graphics/particle_blob.png"}]}

   "/test.gui"
   {:layers [{:name "foreground"}]}

   "/test.font"
   {:font "/builtins/fonts/vera_mo_bd.ttf"
    :material "/builtins/fonts/font.material"
    :styles [{:name "highlight" :markup "<color=#00ff00>"}]}})

;; Looking up and invoking a resource path getter must leave its shell intact,
;; so editor-script command availability checks do not load selected assets.
(deftest resource-path-query-does-not-materialize-test
  (test-util/with-temp-project-content attachment-materialization-test-resources
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (doseq [[proj-path _] attachment-materialization-test-resources]
        (testing proj-path
          (let [node-id (project/get-resource-node project proj-path evaluation-context)
                {:keys [basis-ref]} evaluation-context]
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (let [path-getter (graph/ext-value-getter node-id "path" project evaluation-context)]
              (is (some? path-getter))
              (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
              (when path-getter
                (is (= proj-path (path-getter))))
              (is (instance? ShellNode (g/node-by-id @basis-ref node-id))))))))))

;; Resource path capability checks must stay lazy, including rejecting writes
;; and resets without inspecting outline properties or attachment alternatives.
(deftest resource-path-capability-query-does-not-materialize-test
  (doseq [[method expected-result]
          [["can_get" true]
           ["can_set" false]
           ["can_reset" false]
           ["can_add" false]
           ["can_reorder" false]]]
    (testing method
      (test-util/with-temp-project-content
        (assoc attachment-materialization-test-resources
          "/test.script" "go.property(\"path\", 17)")
        (reload-editor-scripts! project)
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [rt (:rt (extensions/ext-state project evaluation-context))
                {:keys [basis-ref]} evaluation-context

                query-path-availability
                (->> (rt/read "return function(node, method) return editor[method](node, 'path') end")
                     (rt/bind rt)
                     (rt/invoke-immediate-1 rt))]
            (doseq [proj-path ["/test.go" "/test.collection" "/test.atlas" "/test.gui" "/test.font" "/test.script"]]
              (testing proj-path
                (let [node-id (project/get-resource-node project proj-path evaluation-context)]
                  (doseq [lua-node [(rt/wrap-userdata node-id) (rt/->lua proj-path)]]
                    (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
                    (is (= expected-result
                           (rt/->clj rt
                                     (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                            query-path-availability lua-node (rt/->lua method)))))
                    (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))))))))

;; Reference paths are editable properties, so rejecting resource path metadata
;; must preserve their setter and override-reset capabilities.
(deftest reference-path-capability-test
  (test-util/with-temp-project-content
    {"/test.go" {}
     "/other.go" {}

     "/test.collection"
     {:name "test"
      :instances [{:id "child" :prototype "/test.go"}]}

     "/parent.collection"
     {:name "parent"
      :collection-instances [{:id "test" :collection "/test.collection"}]}}
    (reload-editor-scripts! project)
    (let [rt
          (g/with-auto-evaluation-context evaluation-context
            (:rt (extensions/ext-state project evaluation-context)))

          edit-path
          (rt/bind rt
                   (rt/read "local collection = editor.get('/parent.collection', 'children')[1]
                             local node = editor.get(collection, 'children')[1]
                             local function state()
                                 return {
                                     editor.can_set(node, 'path'),
                                     editor.can_reset(node, 'path'),
                                     editor.get(node, 'path')
                                 }
                             end
                             local before = state()
                             editor.transact({editor.tx.set(node, 'path', '/other.go')})
                             local after_set = state()
                             editor.transact({editor.tx.reset(node, 'path')})
                             return {before, after_set, state()}"))]
      (is (= [[true false "/test.go"]
              [true true "/other.go"]
              [true false "/test.go"]]
             (rt/->clj rt @(rt/invoke-suspending-1 rt edit-path)))))))

;; Missing type capability checks must return false without loading shells,
;; including resources whose attachment alternatives require materialization.
(deftest unavailable-node-type-query-does-not-materialize-test
  (test-util/with-temp-project-content
    (assoc attachment-materialization-test-resources
      "/test.script" "go.property(\"type\", 17)")
    (reload-editor-scripts! project)
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (let [rt (:rt (extensions/ext-state project evaluation-context))
            {:keys [basis-ref]} evaluation-context

            query-type-availability
            (->> (rt/read "return function(node, method) return editor[method](node, 'type') end")
                 (rt/bind rt)
                 (rt/invoke-immediate-1 rt))]
        (doseq [proj-path ["/test.go" "/test.collection" "/test.atlas" "/test.gui" "/test.font" "/test.script"]]
          (testing proj-path
            (let [node-id (project/get-resource-node project proj-path evaluation-context)]
              (is (nil? (node-types/->name (g/node-type* @basis-ref node-id))))
              (doseq [method ["can_get" "can_set" "can_reset" "can_add" "can_reorder"]]
                (testing method
                  (doseq [lua-node [(rt/wrap-userdata node-id) (rt/->lua proj-path)]]
                    (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
                    (is (false?
                          (rt/->clj rt
                                    (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                           query-type-availability lua-node (rt/->lua method)))))
                    (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))))))))

;; Registered type names are read-only metadata on real GUI nodes, while a
;; resource's stored type property is materialized, readable, and writable.
(deftest node-type-query-materialization-test
  (test-util/with-temp-project-content
    {"/test.gui" {:nodes [{:id "box" :type :type-box}]}
     "/test.collisionobject"
     {:type :collision-object-type-kinematic
      :mass 0.0
      :friction 0.1
      :restitution 0.5
      :group "default"}}
    (reload-editor-scripts! project)
    (let [rt
          (g/with-auto-evaluation-context evaluation-context
            (:rt (extensions/ext-state project evaluation-context)))

          query-type
          (->> (rt/read "return function(node)
                            return {
                                editor.can_add(node, 'type'),
                                editor.can_reorder(node, 'type'),
                                editor.can_reset(node, 'type'),
                                editor.can_set(node, 'type'),
                                editor.can_get(node, 'type'),
                                editor.get(node, 'type')
                            }
                        end")
               (rt/bind rt)
               (rt/invoke-immediate-1 rt))]
      (testing "Registered node type metadata"
        (let [node-id
              (g/with-auto-evaluation-context evaluation-context
                (first (attachment/get workspace
                                       (project/get-resource-node project "/test.gui" evaluation-context)
                                       :nodes evaluation-context)))

              type-name "gui-node-type-box"]
          (is (= (node-types/->type type-name) (g/node-type* node-id)))
          (is (= [false false false false true type-name]
                 (rt/->clj rt (rt/invoke-immediate-1 rt query-type (rt/wrap-userdata node-id)))))))
      (testing "Resource type property"
        (let [node-id (project/get-resource-node project "/test.collisionobject")

              set-type
              (rt/bind rt (rt/read "editor.transact({
                                       editor.tx.set('/test.collisionobject', 'type', 'collision-object-type-static')
                                   })"))]
          (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
            (is (instance? ShellNode (g/node-by-id @(:basis-ref evaluation-context) node-id)))
            (is (= [false false false true true "collision-object-type-kinematic"]
                   (rt/->clj rt (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                       query-type (rt/wrap-userdata node-id)))))
            (is (not (instance? ShellNode (g/node-by-id @(:basis-ref evaluation-context) node-id)))))
          @(rt/invoke-suspending-1 rt set-type)
          (is (= :collision-object-type-static (g/node-value node-id :type))))))))

;; Attachment capabilities, including declared alternatives, must stay lazy.
;; A list registered on an unrelated type must not load a resource either.
(deftest attachment-capability-query-materialization-test
  (doseq [[proj-path property expected-capabilities]
          [["/test.font" "path" [false false]]
           ["/test.font" "undefined_list" [false false]]
           ["/test.font" "images" [false false]]
           ["/test.collection" "children" [true false]]
           ["/test.gui" "layers" [true true]]
           ["/test.font" "styles" [true false]]]]
    (testing (str proj-path " " property)
      (test-util/with-temp-project-content attachment-materialization-test-resources
        (reload-editor-scripts! project)
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [node-id (project/get-resource-node project proj-path evaluation-context)
                rt (:rt (extensions/ext-state project evaluation-context))
                {:keys [basis-ref]} evaluation-context

                query-capabilities
                (->> (rt/read "return function(node, property)
                                  return {
                                      editor.can_add(node, property),
                                      editor.can_reorder(node, property)
                                  }
                              end")
                     (rt/bind rt)
                     (rt/invoke-immediate-1 rt))]
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (is (= expected-capabilities
                   (rt/->clj rt
                             (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} query-capabilities
                                                    (rt/wrap-userdata node-id)
                                                    (rt/->lua property)))))
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))))

;; Metadata and statically declared property capabilities must not evaluate
;; resource contents merely to determine whether a Lua operation is available.
(deftest resource-shell-property-access-test
  (test-util/with-temp-project-content
    (assoc attachment-materialization-test-resources "/test.script" "go.property(\"number\", 17)")
    (reload-editor-scripts! project)
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (let [rt (:rt (extensions/ext-state project evaluation-context))
            {:keys [basis-ref]} evaluation-context

            query-capabilities
            (->> (rt/read "return function(node, property)
                              return {editor.can_get(node, property),
                                      editor.can_set(node, property),
                                      editor.can_reset(node, property)}
                          end")
                 (rt/bind rt)
                 (rt/invoke-immediate-1 rt))]
        (doseq [[proj-path property expected]
                [["/test.go" "parent" [false false false]]
                 ["/test.go" "undefined_property" [false false false]]
                 ["/test.font" "undefined_property" [false false false]]
                 ["/test.go" "resource" [false false false]]
                 ["/test.go" "loaded" [false false false]]
                 ["/test.go" "_node_id" [false false false]]
                 ["/test.go" "_output_jammers" [false false false]]
                 ["/test.go" "components" [true false false]]
                 ["/test.gui" "layers" [true false false]]
                 ["/test.font" "styles" [true false false]]
                 ["/test.collection" "name" [true true false]]
                 ["/test.go" "text" [true false false]]
                 ["/test.script" "text" [true true false]]
                 ["/builtins/graphics/particle_blob.png" "text" [false false false]]]]
          (testing (str proj-path " " property)
            (let [node-id (project/get-resource-node project proj-path evaluation-context)]
              (doseq [lua-node [(rt/wrap-userdata node-id) (rt/->lua proj-path)]]
                (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
                (is (= expected
                       (rt/->clj rt
                                 (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                        query-capabilities lua-node (rt/->lua property)))))
                (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))
        (testing "A declared property with dynamic visibility has no override to reset"
          (let [node-id (project/get-resource-node project "/test.font" evaluation-context)
                query (rt/bind rt (rt/read "return editor.can_reset('/test.font', 'vector_font_mode')"))]
            (is (false? (rt/->clj rt (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} query))))
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))
        (testing "Parent metadata and static property enumeration"
          (let [node-id (project/get-resource-node project "/test.go" evaluation-context)
                parent-node-id (project/get-resource-node project "/test.collection" evaluation-context)

                query-parent
                (->> (rt/read "return function(node)
                                  return {editor.get(editor.get(node, 'parent'), 'path'),
                                          editor.can_get(node, 'parent'),
                                          editor.can_set(node, 'parent'),
                                          editor.can_reset(node, 'parent'),
                                          editor.properties(node)}
                              end")
                     (rt/bind rt)
                     (rt/invoke-immediate-1 rt))]
            (is (= ["/test.collection" true false false ["components" "parent" "path" "text"]]
                   (rt/->clj rt
                             (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                    query-parent
                                                    (rt/wrap-userdata (graph/node-id-with-ancestors node-id [parent-node-id]))))))
            (is (= ["components" "path" "text"]
                   (graph/ext-readable-properties node-id project evaluation-context)))
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (is (instance? ShellNode (g/node-by-id @basis-ref parent-node-id)))))))))

;; Editor scripts can read and edit empty text files with an unknown extension.
;; Binary files of the same type must never advertise or accept text access.
(deftest placeholder-text-property-test
  (test-util/with-temp-project-content
    {"/empty.unknown" ""
     "/binary.unknown" (byte-array [0 0 1 2 3])}
    (reload-editor-scripts! project)
    (doseq [materialize [false true]
            [proj-path expected-text] [["/empty.unknown" ""] ["/binary.unknown" nil]]]
      (testing (str proj-path " materialized=" materialize)
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [node-id
                (project/get-resource-node project proj-path evaluation-context)

                rt (:rt (extensions/ext-state project evaluation-context))

                query
                (fn query [expression]
                  (let [chunk
                        (rt/bind rt (rt/read (str "local node = ...; return " expression)))]
                    (rt/->clj rt
                              (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                     chunk (rt/->lua proj-path)))))]
            (when materialize
              (g/materialize-node! node-id evaluation-context))
            (is (= (if expected-text [true true ["path" "text"]] [false false ["path"]])
                   (query "{editor.can_get(node, 'text'), editor.can_set(node, 'text'), editor.properties(node)}")))
            (is (= (not materialize) (g/shell-node? (g/node-by-id @(:basis-ref evaluation-context) node-id))))
            (if expected-text
              (is (= expected-text (query "editor.get(node, 'text')")))
              (do
                (is (thrown-with-msg? LuaError #"has no .* property" (query "editor.get(node, 'text')")))
                (is (thrown-with-msg? LuaError #"Can't set property" (query "editor.tx.set(node, 'text', 'replacement')")))
                (is (= (not materialize) (g/shell-node? (g/node-by-id @(:basis-ref evaluation-context) node-id))))))))))))

;; Rejected reads and transaction steps must not materialize even transiently.
;; Check the caller's evaluation-context basis: failures do not commit it.
(deftest unavailable-resource-shell-operation-test
  (test-util/with-temp-project-content attachment-materialization-test-resources
    (reload-editor-scripts! project)
    (doseq [[proj-path expression error-pattern]
            [["/test.go" "editor.get(node, 'parent')" #"has no .* property"]
             ["/test.font" "editor.get(node, 'undefined_property')" #"has no .* property"]
             ["/test.font" "editor.get(node, 'type')" #"has no .* property"]
             ["/test.font" "editor.tx.set(node, 'path', '/other.font')" #"Can't set property"]
             ["/test.font" "editor.tx.reset(node, 'path')" #"Can't reset property"]
             ["/test.font" "editor.tx.set(node, 'type', 'unknown')" #"Can't set property"]
             ["/test.font" "editor.tx.reset(node, 'type')" #"Can't reset property"]
             ["/test.go" "editor.tx.set(node, 'text', '')" #"Can't set property"]
             ["/test.collection" "editor.tx.reset(node, 'name')" #"Can't reset property"]
             ["/test.font" "editor.tx.reset(node, 'vector_font_mode')" #"Can't reset property"]
             ["/test.font" "editor.tx.add(node, 'images', {})" #"is undefined"]
             ["/test.font" "editor.tx.clear(node, 'undefined_list')" #"is undefined"]
             ["/test.font" "editor.tx.remove(node, 'undefined_list', '/test.go')" #"is undefined"]
             ["/test.font" "editor.tx.reorder(node, 'styles', {})" #"is not reorderable"]]]
      (testing expression
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [node-id (project/get-resource-node project proj-path evaluation-context)
                rt (:rt (extensions/ext-state project evaluation-context))
                {:keys [basis-ref]} evaluation-context
                query (rt/bind rt (rt/read (format "local node = '%s'; return %s" proj-path expression)))]
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (is (thrown-with-msg? LuaError error-pattern
                                  (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} query)))
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))))

;; Editing failures must retain the caller's path or node-id diagnostic, whether
;; defects were already known or discovered while resolving dynamic properties.
(deftest defective-resource-edit-diagnostic-test
  (log/without-logging
    (test-util/with-temp-project-content
      {"/invalid.go" "invalid protobuf"
       "/invalid.collection" "invalid protobuf"
       "/invalid.sprite" "invalid protobuf"
       "/invalid.gui" "invalid protobuf"}
      (reload-editor-scripts! project)
      (doseq [[proj-path expression]
              [["/invalid.collection" "editor.tx.set(node, 'name', 'test')"]
               ["/invalid.go" "editor.tx.add(node, 'components', {type = 'label'})"]
               ["/invalid.go" "editor.tx.clear(node, 'components')"]
               ["/invalid.go" "editor.tx.remove(node, 'components', node)"]
               ["/invalid.gui" "editor.tx.reorder(node, 'layers', {})"]
               ["/invalid.sprite" "editor.tx.set(node, 'attribute_0_custom', 1)"]
               ["/invalid.sprite" "editor.tx.reset(node, 'attribute_0_custom')"]]
              use-path [false true]
              materialize-before-call [false true]]
        (testing (str expression ", use-path: " use-path ", materialize-before-call: " materialize-before-call)
          (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
            (let [node-id (project/get-resource-node project proj-path evaluation-context)
                  rt (:rt (extensions/ext-state project evaluation-context))
                  {:keys [basis-ref]} evaluation-context
                  lua-node (if use-path (rt/->lua proj-path) (rt/wrap-userdata node-id))

                  expected-message
                  (if use-path
                    (str "Cannot edit defective resource: " proj-path)
                    (str "Cannot edit defective node of type " (name (g/node-type-kw @basis-ref node-id))))

                  query
                  (->> (rt/read (str "return function(node) " expression " end"))
                       (rt/bind rt)
                       (rt/invoke-immediate-1 rt))]
              (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
              (when materialize-before-call
                (g/materialize-node! node-id evaluation-context))
              (is (= materialize-before-call (g/defective? @basis-ref node-id)))
              (is (thrown-with-msg? LuaError (re-pattern (Pattern/quote expected-message))
                                    (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} query lua-node)))
              (is (g/defective? @basis-ref node-id)))))))))

;; Dynamic vertex attributes are absent from the declared node properties.
;; Resolving them must load the resource and preserve reads, writes, and resets.
(deftest resource-shell-dynamic-property-test
  (test-util/with-temp-project-content
    (assoc attachment-materialization-test-resources
      "/test.material" {:name "test"
                        :vertex-program "/builtins/materials/sprite.vp"
                        :fragment-program "/builtins/materials/sprite.fp"
                        :samplers [{:name "texture_sampler"
                                    :wrap-u :wrap-mode-clamp-to-edge
                                    :wrap-v :wrap-mode-clamp-to-edge
                                    :filter-min :filter-mode-min-linear
                                    :filter-mag :filter-mode-mag-linear}]
                        :attributes [{:name "custom"
                                      :semantic-type :semantic-type-none
                                      :data-type :type-float
                                      :vector-type :vector-type-scalar
                                      :double-values {:v [1.0]}}]}
      "/test.sprite" {:default-animation "particle_blob"
                      :material "/test.material"
                      :textures [{:sampler "texture_sampler" :texture "/test.atlas"}]
                      :attributes [{:name "custom" :double-values {:v [0.25]}}]})
    (reload-editor-scripts! project)
    (doseq [[expression expected]
            [["editor.can_get(node, 'attribute_0_custom')" true]
             ["editor.can_set(node, 'attribute_0_custom')" true]
             ["editor.can_reset(node, 'attribute_0_custom')" true]
             ["editor.get(node, 'attribute_0_custom')" 0.25]
             ["(function() for _, p in ipairs(editor.properties(node)) do
                   if p == 'attribute_0_custom' then return true end
               end return false end)()" true]]]
      (testing expression
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (let [node-id (project/get-resource-node project "/test.sprite" evaluation-context)
                rt (:rt (extensions/ext-state project evaluation-context))
                {:keys [basis-ref]} evaluation-context
                query (rt/bind rt (rt/read (str "local node = '/test.sprite'; return " expression)))]
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (is (not (g/has-property? (g/node-type* @basis-ref node-id) :attribute-0-custom)))
            (is (= expected (rt/->clj rt (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context} query))))
            (is (not (instance? ShellNode (g/node-by-id @basis-ref node-id))))))))
    (let [rt (g/with-auto-evaluation-context evaluation-context
               (:rt (extensions/ext-state project evaluation-context)))

          edit-attribute
          (rt/bind rt (rt/read "local node = '/test.sprite'
                               editor.transact({editor.tx.set(node, 'attribute_0_custom', 0.75)})
                               local edited = editor.get(node, 'attribute_0_custom')
                               editor.transact({editor.tx.reset(node, 'attribute_0_custom')})
                               return {edited, editor.get(node, 'attribute_0_custom'),
                                       editor.can_reset(node, 'attribute_0_custom')}"))]
      (is (= [0.75 1 false] (rt/->clj rt @(rt/invoke-suspending-1 rt edit-attribute)))))))

;; Disk state is unavailable on resource shells, including partially read
;; shells. A script property query must leave a shell unread and the backing
;; property hidden at every stage of loading.
(deftest resource-shell-disk-state-access-test
  (let [project-path (test-util/make-temp-project-copy! "test/resources/empty_project")]
    (with-open [_project-directory-deleter (test-util/make-directory-deleter project-path)]
      (test-support/with-clean-system
        (let [workspace (test-util/setup-workspace! project-path)]
          (g/transact
            (workspace/register-resource-type workspace
              :ext "disk-state"
              :node-type resource-node/ResourceNode
              :read-fn (fn read-disk-state [_read-opts _resource readable] (slurp readable))
              :load-fn (fn load-disk-state [_load-opts _node-load-info] [])))
          (test-util/write-file-resource! workspace "/test.disk-state" "disk content")
          (workspace/resource-sync! workspace)
          (let [project (test-util/setup-project! workspace)]
            (test-util/setup-app-view! project)
            (reload-editor-scripts! project)
            (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
              (let [node-id
                    (project/get-resource-node project "/test.disk-state" evaluation-context)

                    rt (:rt (extensions/ext-state project evaluation-context))
                    {:keys [basis-ref]} evaluation-context

                    query-capabilities
                    (->> (rt/read "return function(node, property)
                              return {editor.can_get(node, property),
                                      editor.can_set(node, property),
                                      editor.can_reset(node, property)}
                          end")
                         (rt/bind rt)
                         (rt/invoke-immediate-1 rt))]
                (doseq [partially-read [false true]]
                  (testing (if partially-read "Partially initialized shell" "Unread shell")
                    (when partially-read
                      (is (= "disk content"
                             (g/node-value node-id :source-value evaluation-context)))
                      (is (string? (resource-node/cached-disk-sha256 @basis-ref node-id))))
                    (doseq [property ["disk_sha256" "source_value" "source_value+disk_sha256"]]
                      (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
                      (is (= [false false false]
                             (rt/->clj rt
                                       (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                              query-capabilities (rt/wrap-userdata node-id) (rt/->lua property)))))
                      (is (thrown-with-msg? LuaError #"has no .* property"
                                            (rt/invoke-immediate-1 rt {:evaluation-context evaluation-context}
                                                                   (rt/bind rt (rt/read (format "return editor.get('/test.disk-state', '%s')" property))))))
                      (is (instance? ShellNode (g/node-by-id @basis-ref node-id))))
                    (is (= ["path"] (graph/ext-readable-properties node-id project evaluation-context)))
                    (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))))
                (g/materialize-node! node-id evaluation-context)
                (is (not (instance? ShellNode (g/node-by-id @basis-ref node-id))))
                (is (= ["path"] (graph/ext-readable-properties node-id project evaluation-context)))
                (doseq [property ["disk_sha256" "source_value" "source_value+disk_sha256"]]
                  (is (nil? (graph/ext-value-getter node-id property project evaluation-context))))))))))))

;; Attachment reads must materialize shells before inspecting raw child arcs,
;; including filtered lists, GUI containers, and alternative nodes.
(deftest attachment-structure-query-materializes-test
  (test-util/with-temp-project-content attachment-materialization-test-resources
    (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
      (doseq [[proj-path list-kw child-node-type-kw]
              [["/test.collection" :children :editor.collection/ReferencedGOInstanceNode]
               ["/test.atlas" :images :editor.atlas/AtlasImage]
               ["/test.gui" :layers :editor.gui/LayerNode]
               ["/test.font" :styles :editor.font/FontStyle]]]
        (testing proj-path
          (let [node-id (project/get-resource-node project proj-path evaluation-context)
                {:keys [basis-ref]} evaluation-context]
            (is (instance? ShellNode (g/node-by-id @basis-ref node-id)))
            (let [children (attachment/get workspace node-id list-kw evaluation-context)]
              (is (= [child-node-type-kw]
                     (mapv #(g/node-type-kw @basis-ref %) children)))
              (is (not (instance? ShellNode (g/node-by-id @basis-ref node-id)))))))))))

;; Attachment edits must load their parent before undoable transactions inspect
;; container nodes, preserving existing attachments when adding new ones.
(deftest attachment-edit-materializes-parent-test
  (doseq [[transaction-step expected-layer-names]
          [["editor.tx.add('/test.gui', 'layers', {name = 'added'})" ["foreground" "added"]]
           ["editor.tx.clear('/test.gui', 'layers')" []]]]
    (testing transaction-step
      (test-util/with-temp-project-content {"/test.gui" {:layers [{:name "foreground"}]}}
        (reload-editor-scripts! project)
        (let [node-id (project/get-resource-node project "/test.gui")

              rt
              (g/with-auto-evaluation-context evaluation-context
                (:rt (extensions/ext-state project evaluation-context)))

              edit-layers
              (rt/bind rt (rt/read (str "editor.transact({" transaction-step "})")))]
          (is (instance? ShellNode (g/node-by-id (g/now) node-id)))
          @(rt/invoke-suspending-1 rt edit-layers)
          (is (= expected-layer-names
                 (mapv :name (:layers (g/node-value node-id :save-value))))))))))

(deftest textual-resource-text-property-test
  (test-util/with-loaded-project "test/resources/editor_extensions/property_availability_project"
    (g/with-auto-evaluation-context ec
      (let [resource-node-id (project/get-resource-node project "/input/game.input_binding" ec)
            text-property-getter (graph/ext-value-getter resource-node-id "text" project ec)
            text (text-property-getter)]
        (is (some #{"text"} (graph/ext-readable-properties resource-node-id project ec)))
        (is (string/includes? text "mouse_trigger"))
        (is (string/includes? text "action: \"touch\""))))))

(def ^:private expected-tilemap-test-output
  "new => {
}
fill 3x3 => {
  [1, 1] = 2
  [2, 1] = 2
  [3, 1] = 2
  [1, 2] = 2
  [2, 2] = 2
  [3, 2] = 2
  [1, 3] = 2
  [2, 3] = 2
  [3, 3] = 2
}
remove center => {
  [1, 1] = 2
  [2, 1] = 2
  [3, 1] = 2
  [1, 2] = 2
  [3, 2] = 2
  [1, 3] = 2
  [2, 3] = 2
  [3, 3] = 2
}
clear => {
}
set using table => {
  [8, 8] = 1
}
get tile: 1
get info:
  h_flip: true
  index: 1
  v_flip: true
  rotate_90: true
non-existent tile: nil
non-existent info: nil
negative keys => {
  [-100, -100] = 1
  [8, 8] = 1
}
create a layer with tiles...
tiles from the graph => {
  [-100, -100] = 1
  [8, 8] = 1
}
set layer tiles to new value...
new tiles from the graph => {
  [8, 8] = 2
}
")

(deftest tile-map-editing-test
  (test-util/with-loaded-project "test/resources/editor_extensions/tilemap_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-tilemap-test-output out))))

(def ^:private expected-embedded-sprite-default-animation-output
  "direct default_animation: logo
nested default_animation: logo
")

(deftest embedded-sprite-default-animation-test
  (test-util/with-loaded-project "test/resources/editor_extensions/embedded_sprite_default_animation_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-embedded-sprite-default-animation-output out))))

(def ^:private expected-attachment-test-output
  "Atlas initial state:
  images: 0
  animations: 0
  can add images: true
  can add animations: true
Transaction: add image and animation
After transaction (add):
  images: 1
    image: /builtins/assets/images/logo/logo_256.png
  animations: 1
    animation id: logos
    animation images: 2
      animation image: /builtins/assets/images/logo/logo_blue_256.png
      animation image: /builtins/assets/images/logo/logo_256.png
Transaction: remove image
After transaction (remove image):
  images: 0
  animations: 1
    animation id: logos
    animation images: 2
      animation image: /builtins/assets/images/logo/logo_blue_256.png
      animation image: /builtins/assets/images/logo/logo_256.png
Transaction: clear animation images
After transaction (clear):
  images: 0
  animations: 1
    animation id: logos
    animation images: 0
Transaction: remove animation
After transaction (remove animation):
  images: 0
  animations: 0
Expected errors:
  Wrong list name to add => \"layers\" is undefined
  Wrong list name to remove => \"layers\" is undefined
  Wrong list item to remove => /test.atlas is not in the \"images\" list of /test.atlas
  Wrong list name to clear => \"layers\" is undefined
  Wrong child property name => Can't set property \"no_such_prop\" of AtlasAnimation
  Added value is not a table => \"/foo.png\" is not a table
  Added nested value is not a table => \"/foo.png\" is not a table
  Added node has invalid property value => \"invalid-pivot\" is not a tuple
  Added resource has wrong type => resource extension should be jpeg, jpg or png
Tilesource initial state:
  animations: 0
  collision groups: 0
  tile collision groups: 0
Transaction: add animations and collision groups
After transaction (add animations and collision groups):
  animations: 2
    animation: idle
    frames: {1}
    animation: walk
    frames: {2, 3, 4, 5, 6}
  collision groups: 4
    collision group: obstacle
    collision group: character
    collision group: collision_group
    collision group: collision_group1
  tile collision groups: 2
    tile collision group: 1 obstacle
    tile collision group: 3 character
Frames before setting modified array: {2, 3, 4, 5, 6}
Frames after setting modified array: {2, 3, 4, 5, 6, 2}
Frames after clearing: {}
Transaction: set tile_collision_groups to its current value
After transaction (tile_collision_groups roundtrip):
  animations: 2
    animation: idle
    frames: {1}
    animation: walk
    frames: {2, 3, 4, 5, 6, 2}
  collision groups: 4
    collision group: obstacle
    collision group: character
    collision group: collision_group
    collision group: collision_group1
  tile collision groups: 2
    tile collision group: 1 obstacle
    tile collision group: 3 character
Expected errors
  Frames string => \"2-6\" is not an array
  Fractional frame => 2.5 is not an integer
  String frame => \"2\" is not an integer
  Added animation with invalid frames => false is not an integer
Frames after rejected edits: {2, 3, 4, 5, 6, 2}
Animations after rejected attachment: 2
  Using non-existent collision group => Collision group \"does-not-exist\" is not defined in the tilesource
Transaction: clear tilesource
After transaction (clear):
  animations: 0
  collision groups: 0
  tile collision groups: 0
Tilemap initial state:
  layers: 0
Transaction: add 2 layers
After transaction (add 2 layers):
  layers: 2
    layer: background
    tiles: {
      [1, 1] = 1
      [2, 1] = 2
      [3, 1] = 3
      [1, 2] = 2
      [2, 2] = 2
      [3, 2] = 3
      [1, 3] = 3
      [2, 3] = 3
      [3, 3] = 3
    }
    layer: items
    tiles: {
      [2, 2] = 3
    }
Transaction: clear tilemap
After transaction (clear):
  layers: 0
Particlefx initial state:
  emitters: 0
  modifiers: 0
Transaction: add emitter and modifier
After transaction (add emitter and modifier):
  emitters: 1
    emitter: emitter
    modifiers: 2
      modifier: modifier-type-vortex
      modifier: modifier-type-drag
  modifiers: 1
    modifier: modifier-type-acceleration
Transaction: clear particlefx
After transaction (clear):
  emitters: 0
  modifiers: 0
Collision object initial state:
  collision_type: collision-object-type-dynamic
  shapes: 0
Transaction: add 5 shapes
After transaction (add 5 shapes):
  collision_type: collision-object-type-static
  shapes: 5
  - id: box
    type: shape-type-box
    dimensions: 20 20 20
  - id: sphere
    type: shape-type-sphere
    diameter: 20
  - id: capsule
    type: shape-type-capsule
    diameter: 20
    height: 40
  - id: hull
    type: shape-type-hull
  - id: mesh
    type: shape-type-mesh
Transaction: clear
After transaction (clear):
  collision_type: collision-object-type-dynamic
  shapes: 0
Expected errors:
  missing type => type is required
  wrong type => box is not shape-type-box, shape-type-capsule, shape-type-hull, shape-type-mesh or shape-type-sphere
GUI initial state:
  layers: 0
  materials: 0
  particlefxs: 0
  textures: 0
  layouts: 0
  spine scenes: 0
  fonts: 0
  nodes: 0
  can add undefined list: false
  can reorder undefined list: false
Transaction: edit GUI
After transaction (edit):
  layers: 2
    layer: bg
    layer: fg
  materials: 4
    material: material
    material: test /test.material
    material: test1 /test.material
    material: material1
  particlefxs: 3
    particlefx: particlefx
    particlefx: test /test.particlefx
    particlefx: particlefx1
  textures: 2
    texture: test /test.tilesource
    texture: test1 /test.atlas
  layouts: 2
    layout: Landscape
    layout: Portrait
  spine scenes: 4
    spine scene: spine_scene
    spine scene: explicit name
    spine scene: template /defold-spine/assets/template/template.spinescene
    spine scene: spine_scene1
  fonts: 3
    font: test /test.font
    font: font
    font: font1
  nodes: 2
  - type: gui-node-type-box
    id: box
    nodes: 5
    - type: gui-node-type-pie
      id: pie
      nodes: 0
    - type: gui-node-type-text
      id: text
      nodes: 0
    - type: gui-node-type-template
      id: button
      nodes: 2
      - type: gui-node-type-box
        id: button/box
        nodes: 0
      - type: gui-node-type-text
        id: button/text
        nodes: 0
    - type: gui-node-type-particlefx
      id: particlefx
      nodes: 0
    - type: gui-node-type-spine
      id: spine
      nodes: 1
      - type: gui-node-type-box
        id: box1
        nodes: 0
  - type: gui-node-type-text
    id: text1
    nodes: 0
Preconfigured spine node: spine_scene idle
Transaction: set Landscape position
  position = {10, 10, 10}, can reset = false
  Landscape:position = {20, 20, 20}, can reset = true
  Portrait:position = {10, 10, 10}, can reset = false
Transaction: reset Landscape position
  position = {10, 10, 10}, can reset = false
  Landscape:position = {10, 10, 10}, can reset = false
  Portrait:position = {10, 10, 10}, can reset = false
Template node: button
  can add: false
  can reorder: false
Override text node: button/text
  can add: false
  can reorder: false
Transaction: set override node property
  text: custom text
  can reset: true
Transaction: reset override node property
  text: -text-
  can reset: false
Transaction: set override position and layout position properties
  position = {10, 10, 10}, can reset = true
  Landscape:position = {20, 20, 20}, can reset = true
  Portrait:position = {10, 10, 10}, can reset = false
can reorder layers: true
can reorder nodes: true
Transaction: reorder
After transaction (reorder):
  layers: 2
    layer: fg
    layer: bg
  materials: 4
    material: material
    material: test /test.material
    material: test1 /test.material
    material: material1
  particlefxs: 3
    particlefx: particlefx
    particlefx: test /test.particlefx
    particlefx: particlefx1
  textures: 2
    texture: test /test.tilesource
    texture: test1 /test.atlas
  layouts: 2
    layout: Landscape
    layout: Portrait
  spine scenes: 4
    spine scene: spine_scene
    spine scene: explicit name
    spine scene: template /defold-spine/assets/template/template.spinescene
    spine scene: spine_scene1
  fonts: 3
    font: test /test.font
    font: font
    font: font1
  nodes: 2
  - type: gui-node-type-text
    id: text1
    nodes: 0
  - type: gui-node-type-box
    id: box
    nodes: 5
    - type: gui-node-type-pie
      id: pie
      nodes: 0
    - type: gui-node-type-text
      id: text
      nodes: 0
    - type: gui-node-type-template
      id: button
      nodes: 2
      - type: gui-node-type-box
        id: button/box
        nodes: 0
      - type: gui-node-type-text
        id: button/text
        nodes: 0
    - type: gui-node-type-particlefx
      id: particlefx
      nodes: 0
    - type: gui-node-type-spine
      id: spine
      nodes: 1
      - type: gui-node-type-box
        id: box1
        nodes: 0
Expected reorder errors:
  undefined property => \"not-a-property\" is undefined
  reorder not defined => \"shapes\" is not reorderable
  duplicates => Reordered child nodes are not the same as current child nodes
  missing children => Reordered child nodes are not the same as current child nodes
  wrong child nodes => Reordered child nodes are not the same as current child nodes
  add to template node => \"nodes\" is read-only
  reorder template node => \"nodes\" is read-only
  add to overridden text node => \"nodes\" is read-only
  reorder overridden text node => \"nodes\" is read-only
  reset unresettable => Can't reset property \"text\" of TextNode
Transaction: clear GUI
Expected layout errors:
  no name => layout name is required
  unknown profile => \"Not a profile\" is not \"Landscape\" or \"Portrait\"
  duplicates => \"Landscape\" is not \"Portrait\"
After transaction (clear):
  layers: 0
  materials: 0
  particlefxs: 0
  textures: 0
  layouts: 0
  spine scenes: 0
  fonts: 0
  nodes: 0
Go initial state:
  components: 0
Transaction: add go components
After transaction (add go components):
  components: 15
  - type: camera
    id: camera
  - type: collectionfactory
    id: collectionfactory
  - type: collectionproxy
    id: collectionproxy
  - type: collectionproxy
    id: collectionproxy1
  - type: collisionobject
    id: collisionobject-embedded
    collision_type: collision-object-type-static
    shapes: 1
    - id: box
      type: shape-type-box
      dimensions: 2.5 2.5 2.5
  - type: factory
    id: factory
  - type: label
    id: label
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {0.05, 0.05, 0.05}
  - type: mesh
    id: mesh
    position: {0, 0, 0}
    rotation: {0, 0, 0}
  - type: model
    id: model
    position: {0, 0, 0}
    rotation: {0, 0, 0}
  - type: sound
    id: boom
  - type: spinemodel
    id: spinemodel
    position: {3.14, 3.14, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
  - type: sprite
    id: blob
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
  - type: component-reference
    id: test
  - type: component-reference
    id: collisionobject-referenced
  - type: component-reference
    id: referenced-tilemap
    position: {0, 0, 0}
    rotation: {0, 0, 0}
Collision object components found:
  referenced: true
  embedded: true
Collision object components have shapes property:
  referenced: false
  embedded: true
Transaction: clear go components
After transaction (clear go components):
  components: 0
Collection initial state
  children: 0 (editable)
Transaction: add gos and collections
After transaction (add gos and collections):
  children: 5 (editable)
  - id: go
    url: /go
    type: go
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {0.5, 0.5, 0.5}
    components: 0
    children: 4 (editable)
    - id: go1
      url: /go1
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
    - id: ref
      url: /ref
      type: go-reference
      path: /ref.go
      position: {3.14, 3.14, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
    - id: go2
      url: /go2
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 1 (editable)
      - id: char
        url: /char
        type: go
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
        components: 3
        - type: sprite
          id: sprite
          position: {0.5, 0.5, 0.5}
          rotation: {0, 0, 0}
          scale: {1, 1, 1}
        - type: collisionobject
          id: collisionobject
          collision_type: collision-object-type-dynamic
          shapes: 1
          - id: box
            type: shape-type-box
            dimensions: 2.5 2.5 2.5
        - type: component-reference
          id: test
        children: 0 (editable)
    - id: empty-ref
      url: /empty-ref
      type: go-reference
      path: -
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      children: 0 (editable)
  - id: empty-collection
    url: /empty-collection
    type: collection-reference
    path: -
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
  - id: ref1
    url: /ref1
    type: collection-reference
    path: /ref.collection
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    children: 1 (readonly)
    - id: go
      url: /ref1/go
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 1
      - type: sprite
        id: sprite
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
      children: 1 (readonly)
      - id: ref
        url: /ref1/ref
        type: go-reference
        path: /ref.go
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
        components: 0
        children: 0 (readonly)
  - id: readonly
    url: /readonly
    type: collection-reference
    path: /readonly/readonly.collection
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    children: 0 (readonly)
  - id: readonly1
    url: /readonly1
    type: go-reference
    path: /readonly/readonly.go
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    components: 0
    children: 1 (editable)
    - id: allowed-child-of-readonly-go
      url: /allowed-child-of-readonly-go
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
Transaction: edit already existing collection elements
After transaction (edit already existing collection elements):
  children: 5 (editable)
  - id: go
    url: /go
    type: go
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {0.5, 0.5, 0.5}
    components: 0
    children: 5 (editable)
    - id: go1
      url: /go1
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
    - id: ref
      url: /ref
      type: go-reference
      path: /ref.go
      position: {3.14, 3.14, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 1 (editable)
      - id: new-referenced-go-child
        url: /new-referenced-go-child
        type: go
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
        components: 0
        children: 0 (editable)
    - id: go2
      url: /go2
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 1 (editable)
      - id: char
        url: /char
        type: go
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
        components: 3
        - type: sprite
          id: sprite
          position: {0.5, 0.5, 0.5}
          rotation: {0, 0, 0}
          scale: {1, 1, 1}
        - type: collisionobject
          id: collisionobject
          collision_type: collision-object-type-dynamic
          shapes: 1
          - id: box
            type: shape-type-box
            dimensions: 2.5 2.5 2.5
        - type: component-reference
          id: test
        children: 0 (editable)
    - id: empty-ref
      url: /empty-ref
      type: go-reference
      path: -
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      children: 0 (editable)
    - id: new-embedded-go-child
      url: /new-embedded-go-child
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
  - id: empty-collection
    url: /empty-collection
    type: collection-reference
    path: -
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
  - id: ref1
    url: /ref1
    type: collection-reference
    path: /ref.collection
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    children: 1 (readonly)
    - id: go
      url: /ref1/go
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 1
      - type: sprite
        id: sprite
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
      children: 1 (readonly)
      - id: ref
        url: /ref1/ref
        type: go-reference
        path: /ref.go
        position: {0, 0, 0}
        rotation: {0, 0, 0}
        scale: {1, 1, 1}
        components: 0
        children: 0 (readonly)
  - id: readonly
    url: /readonly
    type: collection-reference
    path: /readonly/readonly.collection
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    children: 0 (readonly)
  - id: readonly1
    url: /readonly1
    type: go-reference
    path: /readonly/readonly.go
    position: {0, 0, 0}
    rotation: {0, 0, 0}
    scale: {1, 1, 1}
    components: 0
    children: 2 (editable)
    - id: allowed-child-of-readonly-go
      url: /allowed-child-of-readonly-go
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
    - id: new-readonly-referenced-go-child
      url: /new-readonly-referenced-go-child
      type: go
      position: {0, 0, 0}
      rotation: {0, 0, 0}
      scale: {1, 1, 1}
      components: 0
      children: 0 (editable)
Expected collection errors:
  add child to referenced collection => \"children\" is read-only
  remove child of referenced collection => \"children\" is read-only
  add child to go in referenced collection => \"children\" is read-only
  clear children of a go in referenced collection => \"children\" is read-only
  add child to readonly referenced collection => \"children\" is read-only
Transaction: clear collection
After transaction (clear collection)
  children: 0 (editable)
Font initial state:
  styles: 1
    id: style1
    markup: [<color=#00ff00>]
  can get styles: true
  can add styles: true
  can set styles: false
Transaction: add and edit font styles
After transaction (add and edit font styles):
  styles: 4
    id: notice
    markup: [<color=#aa3300>\\n<ul>]
    id: style
    markup: []
    id: style2
    markup: []
    id: accent
    markup: [<color=#ff6600>]
Transaction: remove font style
After transaction (remove font style):
  styles: 3
    id: notice
    markup: [<color=#aa3300>\\n<ul>]
    id: style2
    markup: []
    id: accent
    markup: [<color=#ff6600>]
Transaction: clear font styles
After transaction (clear font styles):
  styles: 0
Transaction: add font styles after clear
After transaction (add font styles after clear):
  styles: 2
    id: notice
    markup: [<color=#aa3300>\\n<ul>]
    id: accent
    markup: [<color=#ff6600>]
glTF lists:
  meshes: 1, can add: false, can set: false, can reorder: false
  materials: 1, can add: false, can set: false, can reorder: false
  textures: 1, can add: false, can set: false, can reorder: false
  mesh: gltf-mesh, Triangle, index: 0, primitives: 1, vertices: 3
  material: gltf-material, Paint, /assets/triangle.gltf/materials/Paint_0.material
  texture: gltf-texture, AlbedoTexture, /assets/triangle.gltf/images/Albedo_0.png
  mesh name writable: false
  image path: /assets/triangle.gltf/images/Albedo_0.png
")

(deftest attachment-properties-test
  (test-util/with-loaded-project "test/resources/editor_extensions/transact_attachment_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-attachment-test-output out))))

(def ^:private expected-resources-as-nodes-test-output
  "Directory read:
  can get path: true
  can set path: false
  can get children: true
  can set children: false
  can add children: false
Assets path:
  /assets
Assets images:
  /assets/a.png
  /assets/b.png
Expected errors:
  Setting a property => /assets is not a file resource
")

(deftest resources-as-nodes-test
  (test-util/with-loaded-project "test/resources/editor_extensions/resources_as_nodes_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-resources-as-nodes-test-output out))))

(def ^:private expected-particlefx-test-output
  "Initial state:
emitters: 0
After setup:
emitters: 1
  type: emitter-type-circle
  blend mode: blend-mode-add
  spawn rate: {0, 100, 1, 0}
  initial red: {0, 0.5, 1, 0}
  initial green: {0, 0.8, 1, 0}
  initial blue: {0, 1, 1, 0}
  initial alpha: {0, 0.2, 1, 0}
  life alpha: {0, 0, 0.1, 0.995} {0.2, 1, 1, 0} {1, 0, 1, 0}
  modifiers: 1
    type: modifier-type-acceleration
    magnitude: {0, 1, 1, 0}
    rotation: {0, 0, 180}
Expected errors:
  empty points => {points = {}} does not satisfy any of its requirements:
    - {points = {}} is not a number
    - {} needs at least 1 element
  x outside of range => {points = {{y = 1, tx = 1, x = -1, ty = 0}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = 1, x = -1, ty = 0}}} is not a number
    - -1 is not between 0 and 1
  tx outside of range => {points = {{y = 1, tx = -0.5, x = 0, ty = 0}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = -0.5, x = 0, ty = 0}}} is not a number
    - -0.5 is not between 0 and 1
  ty outside of range => {points = {{y = 1, tx = 1, x = 0, ty = 2}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = 1, x = 0, ty = 2}}} is not a number
    - 2 is not between -1 and 1
  xs not from 0 to 1 (upper) => {points = {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0.5, ty = 0}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0.5, ty = 0}}} is not a number
    - {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0.5, ty = 0}} does not increase xs monotonically from 0 to 1
  xs not from 0 to 1 (lower) => {points = {{y = 1, tx = 1, x = 0.5, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = 1, x = 0.5, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}}} is not a number
    - {{y = 1, tx = 1, x = 0.5, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}} does not increase xs monotonically from 0 to 1
  xs not from 0 to 1 (duplicates) => {points = {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}}} does not satisfy any of its requirements:
    - {points = {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}}} is not a number
    - {{y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 0, ty = 0}, {y = 1, tx = 1, x = 1, ty = 0}} does not increase xs monotonically from 0 to 1
After clear:
emitters: 0
")

(deftest particlefx-test
  (test-util/with-loaded-project "test/resources/editor_extensions/particlefx_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-particlefx-test-output out))))

(deftest inheritance-chain-test
  (testing "hierarchy adherence"
    (let [h-ref (atom (-> (make-hierarchy)
                          (derive :mammal :animal)
                          (derive :bird :animal)
                          (derive :dog :mammal)
                          (derive :cat :mammal)
                          (derive :sparrow :bird)
                          (derive :eagle :bird)))
          sound-chain (graph/make-inheritance-chain :hierarchy-ref h-ref)]
      (sound-chain :animal (constantly :grunt))
      (sound-chain :mammal (constantly :roar))
      (sound-chain :bird (constantly :chirp))
      (sound-chain :cat #(when (:happy %) :meow))
      (sound-chain :eagle (constantly :screech))
      (is (= :chirp ((sound-chain :sparrow) {})))
      (is (= :screech ((sound-chain :eagle) {})))
      (is (= :roar ((sound-chain :dog) {})))
      (is (= :roar ((sound-chain :cat) {})))
      (is (= :meow ((sound-chain :cat) {:happy true})))))
  (testing "hierarchy modification"
    (let [h-ref (atom (derive (make-hierarchy) :mammal :animal))
          sound-chain (graph/make-inheritance-chain :hierarchy-ref h-ref)]
      (sound-chain :animal (constantly :grunt))
      (sound-chain :mammal (constantly :roar))
      (is (= :roar ((sound-chain :mammal) {})))
      (is (nil? ((sound-chain :cat) {})))
      ;; hierarchy is modified
      (swap! h-ref derive :cat :mammal)
      (is (= :roar ((sound-chain :cat) {})))
      ;; chain is modified
      (sound-chain :cat (constantly :meow))
      (is (= :meow ((sound-chain :cat) {}))))))

(def ^:private expected-game-project-properties-test-output
  "Initial state:
  project.title: unnamed
  sound.gain: 1
  display.width: 960
  display.fullscreen: false
  input.game_binding: /input/game.input_binding
  physics.type: 2D
  project.dependencies: -
Set settings...
After transaction:
  project.title: Set from Editor Script!
  sound.gain: 0.5
  display.width: 1000
  display.fullscreen: true
  input.game_binding: /builtins/input/all.input_binding
  physics.type: 3D
  project.dependencies: https://github.com/defold/extension-spine/archive/refs/tags/3.10.0.zip
Expected errors:
  set undefined property => Can't set property \"gooboo.gaabaa\" of GameProjectNode
  not a string type => 1 is not a string
  not a number type => \"max\" is not a number
  not an integer type => 0.5 is not an integer
  not a boolean type => 1 is not a boolean
  not a valid resource type => resource extension should be input_binding
  not a valid enum value => \"2D+3D\" is not \"2D\" or \"3D\"
  not an array => \"https://defold.com/\" is not an array
  not a valid url => \"latest spine\" is not a valid URL
")

(deftest game-project-properties-test
  (test-util/with-scratch-project "test/resources/editor_extensions/game_project_properties_test"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-game-project-properties-test-output out))))

(def ^:private expected-properties-game-project-test-output
  "game.project targeted checks:
  sorted_and_unique = ok
  contains project.title = ok
  contains display.width = ok
  contains physics.type = ok
  all listed are readable = ok
test.collection targeted checks:
  sorted_and_unique = ok
  contains children = ok
  contains name = ok
  contains path = ok
  all listed are readable = ok
test.go targeted checks:
  sorted_and_unique = ok
  contains components = ok
  contains path = ok
  all listed are readable = ok
  has component nodes = ok
  contains component-reference component = ok
  contains label component = ok
  contains collisionobject component = ok
  all component nodes have type = ok
  all component nodes are readable = ok
  collisionobject has collision_type = ok
  collisionobject has shapes = ok
  collisionobject has shape nodes = ok
  collision shape has type = ok
  collision shape is readable = ok
test.gui targeted checks:
  sorted_and_unique = ok
  contains nodes = ok
  contains materials = ok
  contains textures = ok
  contains path = ok
  all listed are readable = ok
  contains gui nodes = ok
  gui node has Landscape:position = ok
  gui node does not have Portrait:position = ok
  gui node is readable = ok
test.particlefx targeted checks:
  sorted_and_unique = ok
  contains emitters = ok
  contains modifiers = ok
  contains path = ok
  all listed are readable = ok
  contains emitters = ok
  emitter has modifiers = ok
  emitter modifier has type = ok
  emitter modifier is readable = ok
test.tilemap targeted checks:
  sorted_and_unique = ok
  contains layers = ok
  contains tile_source = ok
  contains path = ok
  all listed are readable = ok
  contains layer nodes = ok
  layer has tiles = ok
  layer is readable = ok
test.tilesource targeted checks:
  sorted_and_unique = ok
  contains animations = ok
  contains collision_groups = ok
  contains tile_collision_groups = ok
  contains path = ok
  all listed are readable = ok
  contains animation nodes = ok
  animation has id = ok
  animation is readable = ok
test.input_binding targeted checks:
  sorted_and_unique = ok
  contains path = ok
  contains text = ok
  all listed are readable = ok
test.editor_script targeted checks:
  sorted_and_unique = ok
  contains path = ok
  contains text = ok
  all listed are readable = ok
")

(deftest properties-game-project-test
  (test-util/with-loaded-project "test/resources/editor_extensions/properties_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-properties-game-project-test-output out))))

(def ^:private expected-localization-output
  "message => Build
localization.and_list({1, 2, message}) => 1, 2, and Build
localization.or_list({1, 2, message}) => 1, 2, or Build
localization.concat({1, 2, message}) => 12Build
localization.concat({1, 2, message}, '/') => 1/2/Build
localization.concat({1, 2, message}, message) => 1Build2BuildBuild
localization.message('progress.loading-resource') => Loading {resource}
localization.message('progress.loading-resource', {resource = 1}) => Loading 1
localization.message('progress.loading-resource', {resource = message}) => Loading Build
")

(deftest localization-test
  (test-util/with-loaded-project "test/resources/editor_extensions/localization_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run-edit-menu-test-command!)
      (expect-script-output expected-localization-output out))))

(deftest editor-script-active-view-commands-test
  (test-util/with-loaded-project "test/resources/editor_extensions/active_view_project"
    (let [out (StringBuilder.)]
      (reload-editor-scripts! project :display-output! #(doto out (.append %2) (.append \newline)))
      (run!
        (fn [[proj-path view-node-type view-node-args label]]
          (let [resource-node (test-util/resource-node project proj-path)
                view-node (first (g/take-node-ids 1))]
            (g/transact
              {:undoable false}
              (e/concat
                (g/add-node (apply g/construct view-node-type :_node-id view-node view-node-args))
                (view/connect-resource-node view-node resource-node)
                (g/set-property app-view :active-view view-node)))
            (let [command-contexts (g/with-auto-evaluation-context evaluation-context
                                     (handler/eval-contexts
                                       [(handler/->context :global {:app-view app-view})]
                                       false
                                       evaluation-context))
                  handler+context (->> (handler/realize-menu :editor.app-view/view-end)
                                       (e/keep :command)
                                       (e/filter handler/synthetic-command?)
                                       (e/keep #(handler/active % command-contexts {}))
                                       (coll/first-where #(= label (handler/label %))))]
              (assert handler+context "Test bug: undefined test command")
              (is (handler/enabled? handler+context))
              @(handler/run handler+context))))
        [["/main/main.script" code-view/CodeEditorView [:gutter-view (code-view/->CodeEditorGutterView)] "Inspect Active Code View"]
         ["/main/main.collection" scene/SceneView [] "Inspect Active Scene View"]
         ["/README.md" html-view/HtmlViewNode [] "Inspect Active HTML View"]
         ["/game.project" cljfx-form-view/CljfxFormView [] "Inspect Active Form View"]])
      (expect-script-output
        "type=code resource=/main/main.script dirty=false
type=scene resource=/main/main.collection dirty=false
type=html resource=/README.md dirty=false
type=form resource=/game.project dirty=false
"
        out))))
