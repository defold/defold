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
            [editor.app-view :as app-view]
            [editor.console :as console]
            [editor.engine :as engine]
            [editor.prefs :as prefs]
            [editor.process :as process]
            [editor.targets :as targets]
            [editor.ui :as ui]
            [editor.web-server :as web-server]
            [integration.test-util :as test-util]
            [support.process-util :as process-util]
            [util.fn :as fn]
            [util.http-client :as http]
            [util.http-server :as http-server])
  (:import [com.dynamo.system.proto System$Exit]
           [java.io BufferedReader InputStream]
           [java.util.concurrent TimeUnit TimeoutException]
           [javafx.scene Group Scene]
           [javafx.stage Stage]))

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
                   (targets/kill-launched-target! ~'target)))))
           (finally
             (ui/run-now (.close stage#))))))))

;; Apply the saved resolution once both startup lines have arrived, in either
;; order, and once more on reboot without a second port announcement.
(deftest launched-log-sink-test
  (with-launched-target (constantly http-server/internal-server-error)
    (let [version-line "INFO:ENGINE: Defold Engine 1.14.4 (0123456)"
          service-line "INFO:ENGINE: Engine service started on port 8001"
          service-url (:url local-target)]
      (doseq [[first-line second-line] [[version-line service-line]
                                        [service-line version-line]]]
        (testing (str first-line " before " second-line)
          (let [launched-target
                (targets/update-launched-target! target {:url nil})

                urls (atom [])

                sink
                (#'app-view/make-launched-log-sink
                  launched-target
                  (fn record-service-url [updated-target]
                    (swap! urls conj (:url updated-target))))]
            (sink "INFO:DLIB: Log server started on port 8002")
            (sink first-line)
            (is (= [] @urls))
            (sink second-line)
            (is (= [service-url] @urls))

            (sink "Lua DAP debugger listening on 127.0.0.1:49152")
            (is (= [service-url] @urls))
            (sink version-line)
            (is (= [service-url service-url] @urls))))))))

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
