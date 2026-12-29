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

(ns editor.targets
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.string :as str]
            [editor.console :as console]
            [editor.dialogs :as dialogs]
            [editor.engine :as engine]
            [editor.error-reporting :as error-reporting]
            [editor.future :as future]
            [editor.handler :as handler]
            [editor.localization :as localization]
            [editor.notifications :as notifications]
            [editor.os :as os]
            [editor.prefs :as prefs]
            [editor.process :as process]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [util.coll :as coll])
  (:import [com.dynamo.discovery MDNS MDNS$Logger MDNSServiceInfo]
           [java.io ByteArrayOutputStream IOException]
           [java.net InetAddress NetworkInterface URL URLConnection]
           [java.util UUID]
           [java.util.concurrent TimeUnit]))

(set! *warn-on-reflection* true)

(defonce ^:private launched-targets (atom []))
(defonce ^:private mdns-targets (atom []))
;; We cache the selected target in an atom to avoid garbage from parsing prefs.
;; Must clear when launched-targets or mdns-targets change.
(defonce ^:private selected-target-atom (atom ::undefined))
(defonce ^:private manual-device (atom nil))
(defonce ^:private last-search (atom 0))
(defonce ^:private running (atom false))
(defonce ^:private worker (atom nil))
(defonce ^:private event-log (atom []))
(defonce ^:private mdns-service (atom nil))

(def ^:const search-interval-disconnected (* 5 1000))
(def ^:const search-interval-connected (* 30 1000))
(def ^:const update-interval 1000)
(def ^:const timeout 200)
(def ^:const graceful-exit-timeout 500)
(def ^:const max-log-entries 512)

(defn- clear-selected-target-hint! []
  (reset! selected-target-atom ::undefined))

(defn- invalidate-target-menu! []
  (ui/invalidate-menubar-item! ::target))

(defn- find-by-id [targets id]
  (coll/first-where #(= (:id %) id) targets))

(defn- kill-launched-target-process! [target]
  (let [^Process process (:process target)]
    (when (.isAlive process)
      (when (:url target)
        (try
          (engine/exit! target 0)
          (.waitFor process graceful-exit-timeout TimeUnit/MILLISECONDS)
          (catch Exception _ nil)))
      (when (.isAlive process)
        (.destroy process)))))

(defn kill-launched-target! [target]
  ;; Remove before terminating so the monitor recognizes an intentional exit.
  ;; The listener may have changed while the debugger was disconnecting.
  (let [id (:id target)
        [old _] (swap-vals! launched-targets coll/filterv-> #(not= id (:id %)))]
    (when-let [removed (find-by-id old id)]
      (clear-selected-target-hint!)
      (invalidate-target-menu!)
      (kill-launched-target-process! removed))))

(defn kill-launched-targets! []
  (let [[targets _] (reset-vals! launched-targets [])]
    (when (coll/not-empty targets)
      (clear-selected-target-hint!)
      (invalidate-target-menu!))
    (doseq [target targets]
      (kill-launched-target-process! target))))

(def ^:private kill-lingering-launched-targets-hook
  (Thread. (fn [] (kill-launched-targets!))))

(defn launched-target? [target]
  (contains? target :process))

(defn remote-target? [target]
  (not (launched-target? target)))

(defn latest [target]
  (or (find-by-id @launched-targets (:id target))
      target))

(defn- same-announcement? [target current]
  (identical? (::service-announcement target) (::service-announcement current)))

(defn apply-launched-target-resolution! [prefs target]
  (let [current (find-by-id @launched-targets (:id target))]
    (when (and (:url current) (same-announcement? target current))
      (engine/apply-simulated-resolution! prefs current))))

(defn when-url-or-removed [id callback]
  (let [key (Object.)
        completed (atom false)
        watcher (fn [key ref _ targets]
                  (let [target (find-by-id targets id)
                        url (:url target)]
                    (when (and (or url (nil? target))
                               (compare-and-set! completed false true))
                      (remove-watch ref key)
                      (callback url))))]
    (add-watch launched-targets key watcher)
    (watcher key launched-targets nil @launched-targets)
    (fn cancel-url-watch! []
      (when (compare-and-set! completed false true)
        (remove-watch launched-targets key)))))

(defn when-url [id callback]
  (when-url-or-removed id #(when % (callback %))))

(defn- update-launched-target-by-id! [id f]
  (let [[old new]
        (swap-vals!
          launched-targets
          coll/mapv->
          (fn [current]
            (if (= id (:id current))
              (f current)
              current)))]
    (when (not= old new)
      (clear-selected-target-hint!)
      (invalidate-target-menu!))
    (find-by-id new id)))

(defn update-launched-target! [target target-info]
  ;; A new listener may reuse the same URL after a reboot.
  (update-launched-target-by-id!
    (:id target)
    (fn apply-target-info [current]
      (cond-> (merge current target-info)
        (:url target-info) (assoc ::service-announcement (Object.))))))

(defn make-launched-log-sink [launched-target on-service-url-found]
  (fn launched-log-sink [line]
    ;; Metadata may arrive after startup, e.g. when attaching a debugger.
    (when-let [target-info (engine/parse-launched-target-info line)]
      (when-let [updated-target (update-launched-target! launched-target target-info)]
        ;; Each reboot announces its port, even when it reuses the previous URL.
        (when (:url target-info)
          (on-service-url-found updated-target))))

    (when (console/current-stream? (:log-stream launched-target))
      (console/append-console-line! line))))

(defn- prepare-reboot [target]
  ;; A reboot already in progress may have reported its new debugger port.
  (cond-> target
    (:url target) (assoc :debugger-port nil)))

(defn reboot! [target local-url debug focus]
  (let [launched (launched-target? target)

        target
        (if launched
          (update-launched-target-by-id! (:id target) prepare-reboot)
          (prepare-reboot target))]
    (when-not (:url target)
      (throw (IOException. "Engine service is unavailable.")))
    (engine/reboot! target local-url debug focus)
    (if-not launched
      target
      (do
        ;; Retire the old URL only after the reboot succeeds. The log pump
        ;; may have already reported the new listener, even on the same port.
        (update-launched-target-by-id!
          (:id target)
          (fn clear-previous-url [current]
            (if (same-announcement? target current)
              (dissoc current :url)
              current)))
        ;; Wait for an announcement newer than the one we rebooted.
        (dissoc target :url)))))

(defn launched-targets? []
  (seq @launched-targets))

(defn all-launched-targets []
  @launched-targets)

(defn- http-get [^URL url]
  (let [conn   ^URLConnection (doto (.openConnection url)
                                (.setRequestProperty "Connection" "close")
                                (.setConnectTimeout timeout)
                                (.setReadTimeout timeout))
        input  (.getInputStream conn)
        output (ByteArrayOutputStream.)]
    (try
      (io/copy input output)
      (.toString output "UTF8")
      (finally
        (.close input)))))

(defn- http-get-json [^URL url]
  (json/read-str (http-get url) :key-fn keyword))

(defn- log [message]
  (swap! event-log (fn [xs]
                     (if (not= (last xs) message)
                       (let [discard (max 0 (inc (- (count xs) max-log-entries)))]
                         (-> xs
                             (conj message)
                             (subvec discard)))
                       xs)))
  nil)

(def ^:private update-targets-context
  {:targets-atom mdns-targets
   :log-fn log
   :on-targets-changed-fn invalidate-target-menu!})

(defn- device->target [device]
  (let [address (:address device)
        port (:port device)
        local-address (or (:local-address device) address)
        name (or (:name device) (:instance-name device) address)
        port-str (some-> port str)
        url (when (and (some? address) (some? port-str))
              (format "http://%s:%s" address port-str))
        id (or (:id device) (:service-name device) url)]
    (when (and id name url address local-address)
      (cond-> {:name name
               :url url
               :id id
               :address address
               :local-address local-address
               :port port}
        (:log-port device)
        (assoc :log-port (:log-port device))))))

(defn- manual-target-device [ip port local-address info]
  (let [log-port (some-> (:log_port info) str)]
    (cond-> {:id (format "manual-%s:%s" ip port)
             :name (format "%s:%s" ip port)
             :instance-name ip
             :address ip
             :local-address local-address
             :port (Integer/parseInt port)}
      log-port
      (assoc :log-port log-port))))

(defn- manual-target-id? [target]
  (str/starts-with? (str (:id target)) "manual-"))

(defn- manual-target-id->address-port [target-id]
  (when-let [[_ address port] (re-matches #"manual-(.+):(\d+)" (str target-id))]
    {:address address
     :port (Long/parseLong port)}))

(defn- merge-target [existing incoming]
  (let [existing-manual? (manual-target-id? existing)
        incoming-manual? (manual-target-id? incoming)
        manual-target (cond
                        existing-manual? existing
                        incoming-manual? incoming
                        :else nil)
        discovered-target (cond
                            (not existing-manual?) existing
                            (not incoming-manual?) incoming
                            :else nil)]
    (cond-> (merge existing incoming)
      manual-target
      (assoc :id (:id manual-target))

      discovered-target
      (assoc :name (:name discovered-target)))))

(defn- dedupe-targets-by-url [targets]
  (coll/vals
    (reduce (fn [targets-by-url target]
              (update targets-by-url (:url target)
                      (fn [existing]
                        (if existing
                          (merge-target existing target)
                          target))))
            (array-map)
            targets)))

(defn- local-target? [target]
  (or (= (:address target) (:local-address target))
      (launched-target? target)))

(defn update-targets! [{:keys [targets-atom on-targets-changed-fn]} devices]
  (let [devices (if-let [manual-device @manual-device]
                  (cons manual-device devices)
                  devices)
        old-targets @targets-atom
        targets (->> devices
                     (pmap device->target)
                     (filter some?)
                     (dedupe-targets-by-url))
        {external-targets false local-targets true} (group-by local-target? targets)
        targets (into [] (comp cat (distinct)) [(sort-by :url local-targets)
                                                (sort-by :url external-targets)])]
    (reset! targets-atom targets)
    (when (not= targets old-targets)
      (clear-selected-target-hint!)
      (on-targets-changed-fn))))

(defn- search-interval [^MDNS mdns]
  (if (.isConnected mdns)
    search-interval-connected
    search-interval-disconnected))

(defn- device->map [^MDNSServiceInfo device]
  {:id (.id device)
   :name (.instanceName device)
   :service-name (.serviceName device)
   :host (.host device)
   :address (.address device)
   :local-address (.localAddress device)
   :port (.port device)
   :log-port (.logPort device)
   :txt (.txt device)
   :expires (.expires device)})

(defn- devices [^MDNS mdns]
  (map device->map (.getDevices mdns)))

(defn- targets-worker []
  (let [mdns-service' (MDNS. (reify MDNS$Logger
                               (log [_this msg] (log msg))))]
    (try
      (if (.setup mdns-service')
        (do
          (reset! mdns-service mdns-service')
          (while @running
            (Thread/sleep update-interval)
            (let [now      (System/currentTimeMillis)
                  search?  (>= now (+ @last-search (search-interval mdns-service')))
                  changed? (.update mdns-service' search?)]
              (when search?
                (reset! last-search now))
              (when (or search? changed?)
                (update-targets! update-targets-context (devices mdns-service'))))))
        (reset! running false))
      (catch Exception e
        (prn e))
      (finally
        (.dispose mdns-service')
        (reset! mdns-service nil)))))

(defn- update! []
  (when-let [^MDNS mdns @mdns-service]
    (update-targets! update-targets-context (devices mdns))))

(defn start []
  (when (not @running)
    (reset! running true)
    (reset! worker (future (targets-worker)))
    (doto (Runtime/getRuntime)
      (.removeShutdownHook kill-lingering-launched-targets-hook)
      (.addShutdownHook kill-lingering-launched-targets-hook))))

(defn stop []
  (reset! running false)
  (when-let [f @worker]
    @f
    (reset! worker nil))
  nil)

(defn restart []
  (log "Restarting service")
  (stop)
  (start))

(defn all-targets []
  (concat [{:id :all-launched-targets}] @launched-targets @mdns-targets))

(defn selected-target [prefs]
  (swap! selected-target-atom
         (fn [selected-target]
           (if (not= ::undefined selected-target)
             selected-target
             (let [target-id (prefs/get prefs [:run :selected-target-id])
                   targets (all-targets)]
               (or (find-by-id targets target-id)
                   (when-let [{:keys [address port]} (manual-target-id->address-port target-id)]
                     (coll/first-where (fn [target]
                                         (and (remote-target? target)
                                              (= address (:address target))
                                              (= port (:port target))))
                                       targets))))))))

(defn controllable-target? [target]
  (some? (:url target)))

(defn all-launched-targets? [target]
  (= :all-launched-targets (:id target)))

(defn- show-error-message [exception workspace]
  (ui/run-later
    (notifications/show!
      (workspace/notifications workspace)
      {:type :error
       :id ::target-connection-error
       :message (localization/message
                  "notification.targets.selected-target-unavailable.error"
                  {"error" (or (ex-message exception) (.getSimpleName (class exception)))})})))

(defn select-target! [prefs target]
  (reset! selected-target-atom target)
  (prefs/set! prefs [:run :selected-target-id] (:id target))
  (if (and (remote-target? target) (not (all-launched-targets? target)))
    (console/set-log-service-stream (engine/get-log-service-stream target))
    (when-let [log-stream (:log-stream (if (all-launched-targets? target)
                                         (peek @launched-targets)
                                         target))]
      (when-not (console/current-stream? log-stream)
        (console/reset-console-stream! log-stream))
      (console/reset-remote-log-pump-thread! nil)))
  target)

(defn add-launched-target! [prefs instance-index target]
  (assert (launched-target? target))
  (let [launched-target (assoc target
                          :local-address "127.0.0.1"
                          :id (str (UUID/randomUUID))
                          :instance-index instance-index)]
    (when (= instance-index 0)
      (kill-launched-targets!))
    (swap! launched-targets conj launched-target)
    (clear-selected-target-hint!)
    (invalidate-target-menu!)
    (console/reset-console-stream! (:log-stream launched-target))
    (select-target! prefs (if (zero? instance-index)
                            launched-target
                            {:id :all-launched-targets}))
    (future/io
      (error-reporting/catch-all!
        (try
          ;; A child may keep stdout open, so do not wait for the log pump.
          (let [exit-code (process/await-exit-code (:process launched-target))]
            (when (and (not (zero? exit-code))
                       (console/current-stream? (:log-stream launched-target))
                       (coll/any? #(= (:id launched-target) (:id %)) @launched-targets))
              (console/append-console-line!
                (format "ERROR:EDITOR: Application exited with code %s."
                        (if (os/is-win32?)
                          (format "0x%08X" (bit-and exit-code 0xffffffff))
                          (str exit-code))))))
          (finally
            (let [[old new] (swap-vals! launched-targets coll/filterv-> #(not= (:id %) (:id launched-target)))]
              (when (not= old new)
                (clear-selected-target-hint!)
                (invalidate-target-menu!)))))))
    launched-target))

(defn- url-message
  "Returns localization MessagePattern (or string)"
  [url-string]
  (try
    (if (nil? url-string)
      (localization/message "engine.url.unavailable")
      (let [url (URL. url-string)
            host (.getHost url)
            port (.getPort url)]
        (str host (when (not= port -1) (str ":" port)))))
    (catch Exception _
      (localization/message "engine.url.invalid-host"))))

(defn target-message
  "Returns localization MessagePattern (or string)"
  [target]
  (let [{:keys [url name]} target
        name-message (if (local-target? target)
                       (localization/message "engine.name.local" {"name" name})
                       name)]
    (if (some? url)
      (localization/message "engine.name.with-url" {"name" name-message "url" (url-message url)})
      name-message)))

(defn target-menu-item-message
  "Returns localization MessagePattern (or string)"
  [target]
  (let [instance-index (:instance-index target)
        target-message (target-message target)]
    (if (or (nil? instance-index) (= instance-index 0))
      target-message
      (localization/message "engine.name.with-instance" {"name" target-message "instance" instance-index}))))

(defn- target-option [target]
  {:label     (target-menu-item-message target)
   :command   :run.select-target
   :check     true
   :user-data target})

(def ^:private separator {:label :separator})

(handler/defhandler :run.select-target :global
  (run [user-data prefs workspace]
    (when user-data
      (try
        (select-target! prefs (if (= user-data :new-local-engine) nil user-data))
        (catch Exception e
          (show-error-message e workspace)))))
  (state [user-data prefs]
    (let [selected-target (selected-target prefs)]
      (or (= user-data selected-target)
          (= (:id user-data) (:id selected-target) :all-launched-targets)
          (and (nil? selected-target)
               (= user-data :new-local-engine)))))
  (options [user-data]
    (when-not user-data
      (let [launched-options (mapv target-option @launched-targets)
            mdns-options (mapv target-option @mdns-targets)]
        (cond
          (seq launched-options)
          (if (> (count launched-options) 1)
            (into [{:label (localization/message "command.run.select-target.option.all-launched-instances")
                    :check true
                    :command :run.select-target
                    :user-data {:id :all-launched-targets}}]
                  (concat launched-options
                          [separator]
                          mdns-options))
            (into launched-options (concat [separator] mdns-options)))

          :else
          (into [{:label (localization/message "command.run.select-target.option.new-local-engine")
                  :check true
                  :command :run.select-target
                  :user-data :new-local-engine}
                 separator]
                mdns-options))))))

(defn- locate-device [ip port]
  (when (coll/not-empty ip)
    (let [port (or port "8001")
          inet-addr (InetAddress/getByName ip)
          n-ifs (MDNS/getMCastInterfaces)
          device (when-let [^NetworkInterface n-if (first (filter (fn [^NetworkInterface n-if] (.isReachable inet-addr n-if MDNS/MDNS_MCAST_TTL timeout)) n-ifs))]
                   (when-let [^InetAddress local-address (first (MDNS/getIPv4Addresses n-if))]
                     (let [info-url (URL. (format "http://%s:%s/info" ip port))
                           info (http-get-json info-url)]
                       (manual-target-device ip port (.getHostAddress local-address) info))))]
      (if device
        device
        (throw (ex-info (format "'%s' could not be reached from this host" ip) {}))))))

(handler/defhandler :run.set-target-ip :global
  (run [prefs localization]
    (ui/run-later
      (loop [manual-ip+port (dialogs/make-target-ip-dialog (prefs/get prefs [:run :manual-target-ip+port]) nil localization)]
        (when (some? manual-ip+port)
          (prefs/set! prefs [:run :manual-target-ip+port] manual-ip+port)
          (let [[manual-ip port] (str/split manual-ip+port #":")
                device (try
                         (locate-device manual-ip port)
                         (catch Exception e (.getMessage e)))
                target (when (not (string? device))
                         (device->target device))
                error-msg (or (and (string? target) target)
                              (and (string? device) device))]
            (if error-msg
              (recur (dialogs/make-target-ip-dialog manual-ip+port error-msg localization))
              (do
                (reset! manual-device device)
                (select-target! prefs target)
                (invalidate-target-menu!)))))))))

(handler/defhandler :run.show-target-log :global
  (run [localization]
    (dialogs/make-target-log-dialog event-log #(reset! event-log []) restart localization)))

(handler/defhandler :run.stop :global
  (enabled? [app-view] (launched-targets?))
  (active? [] true)
  (run []
    (kill-launched-targets!)))

(handler/register-menu! ::menubar :editor.defold-project/targets
  [{:label (localization/message "command.run.select-target")
    :id ::target
    :on-submenu-open update!
    :command :run.select-target
    :expand true}
   {:label (localization/message "command.run.stop")
    :command :run.stop}
   {:label (localization/message "command.run.set-instance-count")
    :command :run.set-instance-count
    :expand true}
   {:label (localization/message "command.run.set-target-ip")
    :command :run.set-target-ip}
   {:label (localization/message "command.run.show-target-log")
    :command :run.show-target-log}])
