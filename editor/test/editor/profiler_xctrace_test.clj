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

(ns editor.profiler-xctrace-test
  (:require [cljfx.plorer :as p]
            [clojure.java.io :as io]
            [clojure.test :refer [deftest is testing]]
            [editor.defold-project :as project]
            [editor.editor-extensions :as extensions]
            [editor.editor-extensions.runtime :as rt]
            [editor.fs :as fs]
            [editor.future :as future]
            [editor.handler :as handler]
            [editor.os :as os]
            [editor.prefs :as prefs]
            [editor.ui :as ui]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.http-server :as http-server]
            [util.http-server.types :as http-server.types]
            [util.path :as path])
  (:import [java.io OutputStream]
           [javafx.beans InvalidationListener]
           [javafx.beans.value ChangeListener]
           [javafx.scene.control Button CheckBox Label TextField]
           [javafx.stage Stage Window]))

(set! *warn-on-reflection* true)

(defn- click! [window text]
  (let [button (p/one window {:fx.plorer/class Button :text text})]
    (p/mouse-click! window (p/point button 0.5 0.5) :primary)))

(defn- open-xctrace! [command executable]
  (let [opened (promise)

        listener
        (reify InvalidationListener
          (invalidated [_ _]
            (when-let [window (first (p/all {:fx.plorer/class Stage :title "XcTrace"}))]
              (deliver opened window))))]
    (test-support/with-cleared-system-properties! ["DM_PROFILE_NATIVE_XCTRACE"]
      (test-support/set-system-property! "DM_PROFILE_NATIVE_XCTRACE" executable)
      (ui/run-now (.addListener (Window/getWindows) listener))
      (try
        [(handler/run command) (deref opened 10000 ::timeout)]
        (finally
          (ui/run-now (.removeListener (Window/getWindows) listener)))))))

(defn- edit-setting! [window index key button]
  (click! window "Settings…")
  (let [settings (p/one {:fx.plorer/class Stage :title "XcTrace Settings"})
        field (nth (p/all settings TextField) index)]
    (p/mouse-click! settings (p/point field 0.5 0.5) :primary)
    (p/key-chord! settings [:meta :a])
    (p/key-tap! settings key)
    ;; In a focused window, Apply must commit the last edit without Enter.
    (when-not (:focused (p/props settings :only [:focused]))
      (p/key-tap! settings :enter))
    (click! settings button)))

(defn- await-status! [^Label label text action]
  (let [changed (promise)

        listener
        (reify ChangeListener
          (changed [_ _ _ value]
            (when (= text value)
              (deliver changed value))))]
    (ui/run-now (.addListener (.textProperty label) listener))
    (try
      (action)
      (is (= text (deref changed 10000 ::timeout)))
      (finally
        (ui/run-now (.removeListener (.textProperty label) listener))))))

;; Non-macOS editors must not register commands/preferences or require a UI API.
(deftest unavailable-on-other-platforms
  (test-support/with-clean-system
    (doseq [platform ["x86_64-linux" "arm64-linux" "x86_64-win32"]]
      (let [runtime (rt/make :env {"editor" {"platform" platform}})

            module
            (rt/invoke-immediate-1 runtime
                                   (rt/bind runtime (rt/read (io/resource "profiler_xctrace.editor_script"))))]
        (is (= {} (rt/->clj runtime module)))))))

;; Exercise the built-in script, UI, preferences and HTTP transport, including
;; message/path encoding, busy handling and cancellation when its dialog closes.
(deftest recording-dialog
  (when (os/is-mac-os?)
    (test-support/with-clean-system
      (let [directory (fs/create-temp-directory! "xctrace-editor-test")
            test-prefs (prefs/project directory (test-util/make-test-prefs))

            workspace
            (workspace/make-workspace directory {} {} test-util/localization)

            project (project/make-project workspace (extensions/make))
            mode (atom :recording)
            state (atom "idle")
            bodies (atom [])
            deletes (atom 0)
            finished (atom (promise))
            trace-path "/tmp/å & traces/game.trace"]
        (prefs/set! test-prefs [:code :enable-lua-language-server] false)
        (with-open [recorder
                    (http-server/start!
                      (fn handle-request [{:keys [method path body]}]
                        (when-not (= "/profiler/trace" path)
                          (throw (http-server/error http-server/not-found)))
                        (case method
                          "POST" (do
                                   (swap! bodies conj (slurp body))
                                   (reset! state "recording"))
                          "DELETE" (do
                                     (swap! deletes inc)
                                     (reset! state "cancelled"))
                          "GET" (when (= :complete @mode) (reset! state "complete")))
                        (let [response
                              (http-server/json-response
                                {:state @state :path trace-path :message ""}
                                (cond
                                  (= :busy @mode) 409
                                  (and (= :disconnected @mode) (= "GET" method)) 404
                                  (= "GET" method) 200
                                  :else 202))]
                          (if-not (and (= "GET" method) (= "cancelled" @state))
                            response
                            (assoc response :body
                                   (reify http-server.types/ConnectionWrite
                                     (connection-write! [_ output]
                                       (with-open [^OutputStream output output]
                                         (.write output ^bytes (:body response)))
                                       (deliver @finished true)))))))
                      :host "127.0.0.1")

                    web-server
                    (http-server/start!
                      (web-server/make-dynamic-handler
                        {"/command/debugger-start"
                         {"POST" (fn start-debugger [_]
                                   (case @mode
                                     :debug-failure http-server/forbidden
                                     :missing-target (http-server/json-response {:success true})
                                     (http-server/json-response
                                       {:success true :target {:url (http-server/url recorder)}})))}})
                      :host "127.0.0.1")]
          (try
            (extensions/reload! project :all
                                :prefs test-prefs
                                :localization test-util/localization
                                :set-panes! (fn set-panes [_])
                                :web-server web-server
                                :reload-resources! (fn reload-resources []
                                                     (workspace/resource-sync! workspace)
                                                     (future/completed nil))
                                :display-output! println
                                :save! (fn save [] (future/completed nil))
                                :open-resource! (fn open-resource [_ _] (future/completed nil))
                                :fetch-libraries! (fn fetch-libraries [] (future/completed [[] true]))
                                :invoke-bob! (fn invoke-bob [_ _] (throw (Exception. "Unexpected build invocation"))))
            (let [menu (handler/realize-menu :editor.debug-view/debug-end)

                  command
                  (handler/active :defold.xctrace [(handler/->context :global {})])

                  config
                  {:port (http-server/port recorder)
                   :output "/tmp/å & traces"
                   :delay 4294967295.0
                   :duration 5000
                   :receiver "main:/controller#script"
                   :messages "reset, start_test"
                   :energy false
                   :open false}]
              (is (coll/any? #(= :defold.xctrace (:command %)) menu))
              (is (handler/enabled? command))
              (prefs/set! test-prefs [:profiler :xctrace] config)
              ;; LuaJ checks the real environment before the JVM property.
              (when-not (System/getenv "DM_PROFILE_NATIVE_XCTRACE")
                (testing "a missing tool disables everything except Close"
                  (let [[dialog window]
                        (open-xctrace! command (str (io/file directory "missing-xctrace")))]
                    (try
                      (doseq [control-class [Button CheckBox]
                              control (p/all window control-class)]
                        (let [{:keys [text disabled]}
                              (p/props control :only [:text :disabled])]
                          (is (= (not= "Close" text) disabled) text)))
                      (finally
                        (click! window "Close")))
                    (is (not= ::timeout (deref dialog 10000 ::timeout))))))
              (let [[dialog window] (open-xctrace! command "/usr/bin/true")
                    status (p/one window {:fx.plorer/class Label :text "Ready"})]
                (try
                  (testing "checkboxes persist without starting a recording"
                    (doseq [[box key] (mapv vector (p/all window CheckBox) [:energy :open])]
                      (p/mouse-click! window (p/point box 0.5 0.5) :primary)
                      (is (true? (prefs/get test-prefs [:profiler :xctrace key])))
                      (p/mouse-click! window (p/point box 0.5 0.5) :primary)))
                  (testing "Cancel leaves the running game's port unchanged"
                    (edit-setting! window 0 :digit1 "Cancel")
                    (is (= config (prefs/get test-prefs [:profiler :xctrace]))))
                  (testing "an absent debugger target never falls back to the manual port"
                    (reset! mode :missing-target)
                    (await-status! status "Recording failed" #(click! window "Debug and Record"))
                    (is (= [] @bodies)))
                  (testing "settings are committed and sent, including Unicode and message URLs"
                    (reset! mode :recording)
                    (await-status! status "Ready" #(edit-setting! window 3 :digit0 "Apply"))
                    (is (p/one window {:fx.plorer/class Label :text #(re-find #"until stopped" %)}))
                    (await-status! status "Recording…" #(click! window "Start Recording"))
                    (is (= [(str "delay_ms=4294967295&duration_ms=0&energy=0&path=%2Ftmp%2F%C3%A5%20%26%20traces"
                                 "&receiver=main%3A%2Fcontroller%23script&messages=reset%2C%20start_test")]
                           @bodies))
                    (is (= (assoc config :duration 0) (prefs/get test-prefs [:profiler :xctrace])))
                    (await-status! status "Recording cancelled" #(click! window "Stop Recording"))
                    (is (= 1 @deletes)))
                  (testing "busy requests do not stop another recording"
                    (reset! mode :busy)
                    (await-status! status "Recording failed" #(click! window "Start Recording"))
                    (is (= 1 @deletes)))
                  (testing "completion exposes the saved path"
                    (reset! mode :complete)
                    (await-status! status "Recording saved" #(click! window "Start Recording"))
                    (is (p/one window {:fx.plorer/class TextField :text trace-path})))
                  (testing "a failed debugger command never records on the configured port"
                    (reset! mode :debug-failure)
                    (let [requests @bodies]
                      (await-status! status "Recording failed" #(click! window "Debug and Record"))
                      (is (= requests @bodies))))
                  (testing "a lost engine during polling releases the recording controls"
                    (reset! mode :disconnected)
                    (await-status! status "Recording failed" #(click! window "Start Recording"))
                    (let [settings
                          (p/one window {:fx.plorer/class Button :text "Settings…"})]
                      (is (false? (:disabled (p/props settings :only [:disabled])))))
                    (is (= 1 @deletes)))
                  (testing "debugging uses the editor's target for recording and stopping, ignoring the manual port"
                    (await-status! status "Ready" #(edit-setting! window 0 :digit1 "Apply"))
                    (is (= 1 (prefs/get test-prefs [:profiler :xctrace :port])))
                    (reset! mode :recording)
                    (reset! finished (promise))
                    (await-status! status "Recording…" #(click! window "Debug and Record"))
                    (is (= (http-server/port recorder) (prefs/get test-prefs [:profiler :xctrace :port])))
                    (click! window "Close")
                    (is (= true (deref @finished 10000 ::timeout)))
                    (is (= 2 @deletes)))
                  (finally
                    (when-not (future/done? dialog)
                      (click! window "Close"))))))
            (finally
              (handler/unregister! ::extensions/commands)
              (prefs/unregister-schema! (path/real directory))
              (prefs/sync!)
              (fs/delete-directory! directory))))))))
