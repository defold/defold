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

(ns editor.targets-test
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.test :refer :all]
            [editor.console :as console]
            [editor.debug-view]
            [editor.engine :as engine]
            [editor.handler :as handler]
            [editor.prefs :as prefs]
            [editor.process :as process]
            [editor.targets :as targets]
            [editor.ui :as ui]
            [editor.web-server :as web-server]
            [integration.test-util :as test-util]
            [support.process-util :as process-util]
            [support.test-support :as test-support]
            [util.fn :as fn]
            [util.http-client :as http]
            [util.http-server :as http-server])
  (:import [com.dynamo.system.proto System$Exit]
           [java.io BufferedReader IOException InputStream]
           [java.util.concurrent TimeUnit TimeoutException]
           [javafx.scene Group Scene]
           [javafx.stage Stage]
           [util.http_server ServerWithHandler]))

(set! *warn-on-reflection* true)

(def ^:private local-target
  {:name "Local"
   :url "http://127.0.0.1:8001"
   :address "127.0.0.1"
   :local-address "127.0.0.1"})

(defn- make-context
  []
  {:targets-atom (atom #{local-target})
   :log-fn (fn/make-call-logger)
   :on-targets-changed-fn (fn/make-call-logger)})

(defn- make-device-info
  [id name host port local-address]
  {:id id
   :name name
   :instance-name name
   :service-name (str name "._defold._tcp.local")
   :host host
   :address host
   :local-address local-address
   :port port
   :log-port "12345"
   :txt {"id" id
         "name" name
         "log_port" "12345"}})

(def ^:private make-local-device-info (partial make-device-info "local-id" "Local" "127.0.0.1" 8001 "127.0.0.1"))
(def ^:private make-iphone-device-info (partial make-device-info "iphone-id" "iPhone" "192.168.0.10" 8001 "127.0.0.1"))
(def ^:private make-tablet-device-info (partial make-device-info "tablet-id" "Tablet" "192.168.0.11" 8001 "127.0.0.1"))

(defn- targets-hostnames
  [targets]
  (->> targets (map :address) sort vec))

(def ^:private call-count (comp count fn/call-logger-calls))

(deftest update-targets-with-new-devices
  (let [{:keys [targets-atom
                on-targets-changed-fn] :as context} (make-context)]
    (testing "iPhone joins"
      (targets/update-targets! context [(make-local-device-info) (make-iphone-device-info)])
      (is (= ["127.0.0.1" "192.168.0.10"] (targets-hostnames @targets-atom)))
      (is (= 1 (call-count on-targets-changed-fn))))
    (testing "iPhone remains, tablet joins"
      (targets/update-targets! context [(make-local-device-info) (make-iphone-device-info) (make-tablet-device-info)])
      (is (= ["127.0.0.1" "192.168.0.10" "192.168.0.11"] (targets-hostnames @targets-atom)))
      (is (= 2 (call-count on-targets-changed-fn))))))

(deftest update-targets-with-known-devices
  (let [{:keys [targets-atom
                on-targets-changed-fn] :as context} (make-context)]
    (testing "iPhone joins, then remains"
      (targets/update-targets! context [(make-local-device-info) (make-iphone-device-info)])
      (targets/update-targets! context [(make-local-device-info) (make-iphone-device-info)])
      (is (= ["127.0.0.1" "192.168.0.10"] (targets-hostnames @targets-atom)))
      (is (= 1 (call-count on-targets-changed-fn))))))

(deftest update-targets-rejects-devices-with-missing-required-fields
  (let [{:keys [targets-atom
                on-targets-changed-fn] :as context} (make-context)
        malformed-device {:id "broken" :name "Broken" :address "192.168.0.99"}]
    (targets/update-targets! context [(make-local-device-info) malformed-device])
    (is (= ["127.0.0.1"] (targets-hostnames @targets-atom)))
    (is (= 1 (call-count on-targets-changed-fn)))))

(deftest update-targets-deduplicates-manual-and-discovered-targets
  (let [{:keys [targets-atom] :as context} (make-context)
        manual-device-atom (deref #'editor.targets/manual-device)
        manual-device (#'editor.targets/manual-target-device "192.168.0.10" "8001" "127.0.0.1" {:log_port "12345"})]
    (try
      (reset! manual-device-atom manual-device)
      (targets/update-targets! context [(make-local-device-info) (make-iphone-device-info)])
      (is (= ["127.0.0.1" "192.168.0.10"] (targets-hostnames @targets-atom)))
      (let [iphone-target (some #(when (= "192.168.0.10" (:address %)) %) @targets-atom)]
        (is (= "manual-192.168.0.10:8001" (:id iphone-target)))
        (is (= "iPhone" (:name iphone-target)))
        (is (= 8001 (:port iphone-target))))
      (finally
        (reset! manual-device-atom nil)))))

(deftest selected-target-restores-manual-target-from-discovered-entry
  (let [mdns-targets-atom (deref #'editor.targets/mdns-targets)
        discovered-target (#'editor.targets/device->target (make-iphone-device-info))]
    (try
      (#'editor.targets/clear-selected-target-hint!)
      (reset! mdns-targets-atom [discovered-target])
      (with-redefs [prefs/get (fn [_ path]
                                (when (= [:run :selected-target-id] path)
                                  "manual-192.168.0.10:8001"))]
        (let [selected-target (targets/selected-target nil)]
          (is (= "192.168.0.10" (:address selected-target)))
          (is (= 8001 (:port selected-target)))
          (is (= "iphone-id" (:id selected-target)))))
      (finally
        (reset! mdns-targets-atom [])
        (#'editor.targets/clear-selected-target-hint!)))))

(deftest select-target-clears-log-service-stream-when-unreachable
  (let [selected-stream (atom ::unset)]
    (with-redefs [engine/get-log-service-stream (constantly nil)
                  console/set-log-service-stream (fn [stream] (reset! selected-stream stream))
                  prefs/set! (fn [& _] nil)]
      (targets/select-target! nil (make-iphone-device-info))
      (is (nil? @selected-stream)))))

(defmacro ^:private with-launched-target
  "Bind process and target with an HTTP exit service handled by handler."
  [handler & body]
  `(process-util/with-child-process {:err :inherit}
     ;; Process.destroy may close stdin before delivering its signal.
     ;; Only an exit-service byte should let the child exit successfully.
     '(do
        (println "ready")
        (flush)
        (when (= -1 (.read System/in))
          @(promise))) []
     (with-open [reader# (io/reader (process/out ~'process))]
       (is (= "ready" (.readLine ^BufferedReader reader#))))
     (with-open [server# (http-server/start!
                           (http-server/router-handler
                             {"/post/@system/exit" {"POST" ~handler}})
                           :host "127.0.0.1")]
       (let [prefs# (test-util/make-test-prefs)
             ^Stage stage# (ui/run-now (doto (Stage.) (.setScene (Scene. (Group.)))))]
         (try
           (binding [ui/*main-stage* (atom stage#)]
             (let [~'target (targets/add-launched-target! prefs# 0
                                                          {:process ~'process :url (http-server/local-url server#)})]
               (try
                 ~@body
                 (finally
                   ;; Log fixtures can report ports outside this test.
                   (targets/update-launched-target! ~'target {:url nil})
                   (targets/kill-launched-target! ~'target)))))
           (finally
             (ui/run-now (.close stage#))))))))

;; Apply the saved resolution once per service announcement. A reboot can
;; reuse the port or choose another one while the target still has the old URL.
(deftest launched-log-sink-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [launched-target (targets/update-launched-target! target {:url nil})
          version-line "INFO:ENGINE: Defold Engine 1.14.4 (0123456)"
          reboot-line "INFO:ENGINE: Engine service started on port 9001"
          service-url (:url local-target)
          reboot-url "http://127.0.0.1:9001"
          urls (atom [])

          sink
          (targets/make-launched-log-sink
            launched-target
            (fn record-service-url [updated-target]
              (swap! urls conj (:url updated-target))))]
      (testing "Initial launch"
        (sink version-line)
        (is (= [] @urls))
        (sink "INFO:ENGINE: Engine service started on port 8001")
        (is (= [service-url] @urls)))

      (testing "Reboot on a different port"
        (sink version-line)
        (sink "INFO:DLIB: Log server started on port 8002")
        (sink "Lua DAP debugger listening on 127.0.0.1:49152")
        (is (= [service-url] @urls))
        (sink reboot-line)
        (is (= [service-url reboot-url] @urls))
        (let [updated-target (targets/latest launched-target)]
          (is (= reboot-url (:url updated-target)))
          (is (= "8002" (:log-port updated-target)))
          (is (= 49152 (:debugger-port updated-target)))))

      (testing "Reboot with the version line filtered out and the same port"
        (sink reboot-line)
        (is (= [service-url reboot-url reboot-url] @urls))))))

;; If a reboot loses the service port, stop sending commands to its previous
;; owner until the engine announces another listener.
(deftest launched-target-service-failure-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [urls (atom [])

          sink
          (targets/make-launched-log-sink
            target
            (fn record-service-url [updated-target]
              (swap! urls conj (:url updated-target))))]
      (sink "INFO:ENGINE: Engine service started on port 8001")
      (sink "INFO:DLIB: Log server started on port 8002")
      (is (targets/controllable-target? (targets/latest target)))

      (sink "ERROR:ENGINE: Failed to start the engine web server on port 8001 (result -1).")
      (let [updated-target (targets/latest target)]
        (is (nil? (:url updated-target)))
        (is (not (targets/controllable-target? updated-target)))
        (is (= "8002" (:log-port updated-target))))
      (is (= [(:url local-target)] @urls))

      (sink "INFO:ENGINE: Engine service started on port 9001")
      (is (targets/controllable-target? (targets/latest target)))
      (is (= [(:url local-target) "http://127.0.0.1:9001"] @urls)))))

(defn- start-request-server!
  ^ServerWithHandler [requests]
  (http-server/start!
    (fn record-request [{:keys [body method path]}]
      (slurp body)
      (swap! requests conj [method path])
      (if (= "/post/@system/exit" path)
        http-server/internal-server-error
        http-server/ok))
    :host "127.0.0.1"))

;; Delay applying the saved resolution until after reboot or Stop. Only the
;; current service should receive a request, even when it reuses the port.
(deftest delayed-launched-target-resolution-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [settings (test-util/make-test-prefs)
          requests (atom [])
          pending (atom [])

          sink
          (targets/make-launched-log-sink
            target
            (fn queue-resize [updated-target]
              (swap! pending conj updated-target)))]
      (prefs/set! settings [:run :simulated-resolution] {:width 640 :height 360})
      (with-open [server (start-request-server! requests)]
        (let [announcement
              (str "INFO:ENGINE: Engine service started on port " (http-server/port server))]
          (testing "A same-port reboot supersedes a pending resize"
            (sink announcement)
            (sink announcement)
            (sink "INFO:DLIB: Log server started on port 8002")
            (sink "Lua DAP debugger listening on 127.0.0.1:49152")
            (is (= 2 (count @pending)))
            (targets/apply-launched-target-resolution! settings (first @pending))
            (is (= [] @requests))
            (targets/apply-launched-target-resolution! settings (second @pending))
            (is (= [["POST" "/window/resize"]] @requests)))

          (testing "A failed restart discards the pending resize"
            (reset! requests [])
            (sink announcement)
            (is (= 3 (count @pending)))
            (sink (str "ERROR:ENGINE: Failed to start the engine web server on port "
                       (http-server/port server)
                       " (result -1)."))
            (targets/apply-launched-target-resolution! settings (peek @pending))
            (is (= [] @requests)))

          (testing "Stop asks the current listener to exit and discards the pending resize"
            (sink announcement)
            (is (= 4 (count @pending)))
            (targets/kill-launched-target! target)
            (targets/apply-launched-target-resolution! settings (peek @pending))
            (is (= [["POST" "/post/@system/exit"]] @requests))))))))

;; A game can call sys.reboot() without going through the editor. Stop
;; publishing the old URL until the replacement listener reports its port.
(deftest game-initiated-reboot-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [sink (targets/make-launched-log-sink target (constantly nil))]
      (sink "INFO:ENGINE: Engine service started on port 8001")
      (sink "INFO:DLIB: Log server started on port 8002")
      (sink "Lua DAP debugger listening on 127.0.0.1:49152")
      (sink "INFO:ENGINE: Engine service stopping on port 8001")
      (let [current (targets/latest target)]
        (is (nil? (:url current)))
        (is (nil? (:debugger-port current)))
        (is (= "8002" (:log-port current))))
      (sink "INFO:ENGINE: Engine service started on port 9001")
      (is (= "http://127.0.0.1:9001" (:url (targets/latest target)))))))

;; An accepted local reboot must wait for the next service announcement.
;; A rejected request leaves the original listener available.
(deftest reboot-command-target-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [requests (atom [])
          sink (targets/make-launched-log-sink target (constantly nil))]
      (is (thrown? IOException (targets/reboot! target "http://editor:8000" false false)))
      (is (= (:url target) (:url (targets/latest target))))
      (with-open [server (start-request-server! requests)]
        (let [started
              (str "INFO:ENGINE: Engine service started on port " (http-server/port server))]
          (sink started)
          (let [pending
                (targets/reboot! target "http://editor:8000" false false)

                reported (promise)
                cancel! (targets/when-url-or-removed (:id pending) reported)]
            (try
              (is (nil? (:url pending)))
              (is (nil? (:url (targets/latest target))))
              (sink "Lua DAP debugger listening on 127.0.0.1:49152")
              (is (thrown? IOException (targets/reboot! target "http://editor:8000" false false)))
              (is (= 49152 (:debugger-port (targets/latest target))))
              (is (= [["POST" "/post/@system/reboot"]] @requests))
              (is (not (realized? reported)))
              (sink started)
              (is (= (http-server/url server) (deref reported 0 nil)))
              (finally
                (cancel!)))))))))

;; The log pump can report a replacement on the same port before the old
;; listener's reboot response reaches the editor. Keep that replacement.
(deftest service-announced-during-reboot-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [sink (targets/make-launched-log-sink target (constantly nil))
          started (promise)]
      (with-open [server
                  (http-server/start!
                    (bound-fn [{:keys [body]}]
                      (slurp body)
                      (sink @started)
                      http-server/ok)
                    :host "127.0.0.1")]
        (deliver started (str "INFO:ENGINE: Engine service started on port " (http-server/port server)))
        (sink @started)
        (let [pending
              (targets/reboot! (targets/latest target) "http://editor:8000" false false)]
          (is (= (http-server/url server) (:url (targets/latest pending)))))))))

;; Debugger Stop retains a target while disconnecting. A listener failure
;; during that wait must prevent an exit request to the old port.
(deftest stop-after-listener-failure-test
  (let [requests (atom [])]
    (with-launched-target
      (fn record-exit [{:keys [path]}]
        (swap! requests conj path)
        http-server/internal-server-error)
      (let [sink (targets/make-launched-log-sink target (constantly nil))]
        (sink "ERROR:ENGINE: Failed to start the engine web server on port 8001 (result -1).")
        (targets/kill-launched-target! target)
        (is (.waitFor process 10 TimeUnit/SECONDS))
        (is (= [] @requests))))))

;; A player that lost its listener must not prevent later players from
;; receiving a simulated resolution change.
(deftest resolution-with-unavailable-player-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [sink (targets/make-launched-log-sink target (constantly nil))]
      (sink "ERROR:ENGINE: Failed to start the engine web server on port 8001 (result -1).")
      (is (.isAlive process)))
    (process-util/with-child-process {} '(.read System/in) []
      (let [settings (test-util/make-test-prefs)
            requests (atom [])]
        (with-open [server (start-request-server! requests)]
          (let [other
                (targets/add-launched-target! settings 2 {:process process})

                all (targets/selected-target settings)
                sink (targets/make-launched-log-sink other (constantly nil))]
            (try
              (sink (str "INFO:ENGINE: Engine service started on port " (http-server/port server)))
              (is (targets/all-launched-targets? all))
              (test-support/with-clean-system
                (let [command
                      (handler/active :run.set-resolution
                                      [(handler/->context :global {:project nil
                                                                   :prefs settings
                                                                   :localization test-util/localization})]
                                      {:width 640 :height 360})]
                  (is command)
                  (handler/run command)
                  (is (= [["POST" "/window/resize"]] @requests))
                  (targets/select-target! settings (targets/latest target))
                  (handler/run command)
                  (is (= [["POST" "/window/resize"]] @requests))))
              (finally
                (targets/kill-launched-target! other)))))))))

;; Discovered devices expose their display name and engine URL only.
(deftest remote-target-info-test
  (let [{:keys [targets-atom] :as context} (make-context)]
    (targets/update-targets! context [(make-iphone-device-info)])
    (is (= {:name "iPhone" :url "http://192.168.0.10:8001"}
           (web-server/target-info (first @targets-atom))))))

(defn- get-targets [url]
  (let [{:keys [status headers body]}
        @(http/request (str url "/targets") :as :string)]
    (is (= 200 status))
    (is (= "application/json" (get headers "content-type")))
    (json/read-str body :key-fn keyword)))

;; /targets distinguishes multiple instances by name, keeps single launches
;; unnumbered and lists the child PID even before the engine reports its URL.
;; The debugger endpoint appears when reported and disappears on reboot.
(deftest launched-targets-endpoint-test
  (with-open [server (http-server/start!
                       (http-server/router-handler (web-server/built-in-routes nil)))]
    (let [url (http-server/local-url server)]
      (when (is (= [] (get-targets url)))
        (with-launched-target (constantly http-server/internal-server-error)
          (let [pid (.pid process)]
            (targets/update-launched-target! target {:name "dmengine" :url nil})
            (is (= [{:name "dmengine" :pid pid}] (get-targets url)))
            (targets/update-launched-target!
              target
              {:url (:url target) :address "127.0.0.1" :log-port "12345"})
            (is (= [{:name "dmengine" :pid pid :url (:url target)}] (get-targets url)))
            (targets/update-launched-target!
              target
              (engine/parse-launched-target-info "Lua DAP debugger listening on 127.0.0.1:49152"))
            (let [expected
                  {:name "dmengine"
                   :pid pid
                   :url (:url target)
                   :debugger {:host "127.0.0.1" :port 49152}}]
              (is (= [expected] (get-targets url)))
              (is (= expected
                     (web-server/target-info (targets/latest target)))))
            (targets/update-launched-target! target {:debugger-port nil})
            (doseq [[instance-index expected-name] [[1 "dmengine (1)"]
                                                    [2 "dmengine (2)"]]]
              (targets/update-launched-target! target {:instance-index instance-index})
              (is (= [{:name expected-name :pid pid :url (:url target)}]
                     (get-targets url))))))
        (is (= [] (get-targets url)))))))

;; An unregistered target still acknowledges input after Stop, guarding against
;; stale stop requests without relying on the scheduling of process destruction.
(deftest kill-unregistered-target-test
  (process-util/with-child-process {:err :inherit}
    '(do (println "ready") (flush) (println (str "ack:" (read-line)))) []
    (with-open [reader (io/reader (process/out process))
                writer (io/writer (process/in process))]
      (is (= "ready" (.readLine ^BufferedReader reader)))
      (targets/kill-launched-target! {:process process})
      (.write writer "after-stop\n")
      (.flush writer)
      (is (= "ack:after-stop" (.readLine ^BufferedReader reader))))))

;; Stop must use the target's exit service and preserve its exit code,
;; guarding against replacing graceful shutdown with process destruction.
(deftest kill-launched-target-prefers-clean-exit-when-service-url-is-known
  (let [exit-code (atom nil)]
    (with-launched-target
      (fn exit-target [{:keys [body]}]
        (reset! exit-code (.getCode (System$Exit/parseFrom ^InputStream body)))
        (.write (process/in process) (int 1))
        (.flush (process/in process))
        ;; Complete the response after the child exits so the production grace
        ;; period does not depend on how quickly CI schedules the child.
        (when-not (.waitFor process 10 TimeUnit/SECONDS)
          (throw (TimeoutException. "Child did not respond to the exit request within 10 seconds.")))
        http-server/ok)
      (targets/kill-launched-target! target)
      (is (= 0 @exit-code))
      (is (.waitFor process 10 TimeUnit/SECONDS))
      (is (zero? (.exitValue process))))))

;; A failed exit-service request must fall back to terminating the real process,
;; guarding against leaving registered targets running after Stop.
(deftest kill-launched-target-falls-back-to-process-destroy-when-clean-exit-fails
  (let [exit-code (atom nil)]
    (with-launched-target
      (fn reject-exit [{:keys [body]}]
        (reset! exit-code (.getCode (System$Exit/parseFrom ^InputStream body)))
        http-server/internal-server-error)
      (targets/kill-launched-target! target)
      (is (= 0 @exit-code))
      (is (.waitFor process 10 TimeUnit/SECONDS))
      (is (not (zero? (.exitValue process)))))))
