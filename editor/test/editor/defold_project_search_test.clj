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

(ns editor.defold-project-search-test
  (:require [clojure.edn :as edn]
            [clojure.java.io :as io]
            [clojure.set :as set]
            [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.defold-project :as project]
            [editor.defold-project-search :as project-search]
            [editor.resource :as resource]
            [editor.resource-node :as resource-node]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [service.log :as log]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll]
            [util.fn :as fn]
            [util.thread-util :as thread-util])
  (:import [java.util.concurrent LinkedBlockingQueue TimeUnit]))

(def ^:const search-project-path "test/resources/search_project")
(def ^:const timeout-ms 1000)

(defn- make-consumer [report-error!]
  {:consumed-atom (atom [])
   :future-atom (atom nil)
   :report-error! report-error!})

(defn- consumer-stop! [consumer]
  (some-> consumer :future-atom deref future-cancel)
  consumer)

(defn- consumer-start! [{:keys [consumed-atom future-atom report-error!] :as consumer} results-fn!]
  ;; Stop the consumer if it is already running.
  (consumer-stop! consumer)

  ;; Clear the consumed list and re-create a future that appends to it.
  (reset! consumed-atom [])
  (reset! future-atom
          (future
            (try
              (loop [last-response-time (System/nanoTime)]
                (thread-util/throw-if-interrupted!)
                (let [poll-time (System/nanoTime)
                      ret (loop [[result & more] (results-fn!)]
                            ;; The call to results-fn! will return whatever is
                            ;; in its buffer - it will not block to await more
                            ;; results.
                            (cond
                              (nil? result)
                              ::not-done

                              (= ::project-search/done result)
                              ::done

                              :else
                              (do (swap! consumed-atom conj result)
                                  (recur more))))]
                  (when (and (= ret ::not-done)
                             (< (- poll-time last-response-time)
                                (* 1000000 timeout-ms)))
                    (Thread/sleep 10)
                    (recur last-response-time))))
              (catch InterruptedException _
                nil)
              (catch Throwable error
                (report-error! error)
                nil))))

  ;; Return the started consumer.
  consumer)

(defn- consumer-started? [consumer]
  (-> consumer :future-atom deref some?))

(defn- consumer-finished? [consumer]
  (if-let [pending-future (-> consumer :future-atom deref)]
    (and (future-done? pending-future)
         (not (future-cancelled? pending-future)))
    false))

(defn- consumer-stopped? [consumer]
  (if-let [pending-future (-> consumer :future-atom deref)]
    (or (future-cancelled? pending-future)
        (future-done? pending-future))
    true))

(defn- consumer-consumed [consumer]
  (-> consumer :consumed-atom deref))

(defn- match->value [match]
  (case (:match-type match)
    :match-type-text (string/trim (:text match)) ; Trim lines to disregard indentation in tests below.
    :match-type-protobuf (:value match)
    :match-type-setting (:value match)))

(defn- matched-text-by-proj-path [consumed]
  (mapv (fn [{:keys [resource matches]}]
          [(resource/proj-path resource) (mapv match->value matches)])
        consumed))

(defn- match-proj-paths [consumed]
  (into #{}
        (map (comp resource/proj-path :resource))
        consumed))

(deftest mock-consumer-test
  (let [report-error! (fn/make-call-logger)
        consumer (make-consumer report-error!)
        queue (LinkedBlockingQueue. 4)
        poll-fn #(.poll queue timeout-ms TimeUnit/MILLISECONDS)]
    (is (false? (consumer-started? consumer)))
    (is (false? (consumer-finished? consumer)))
    (is (true? (consumer-stopped? consumer)))

    (consumer-start! consumer poll-fn)
    (is (true? (consumer-started? consumer)))
    (is (false? (consumer-finished? consumer)))
    (is (false? (consumer-stopped? consumer)))
    (future (.put queue ::project-search/done))
    (is (true? (test-util/block-until true? timeout-ms consumer-finished? consumer)))
    (is (true? (consumer-started? consumer)))
    (is (true? (consumer-stopped? consumer)))

    (consumer-start! consumer poll-fn)
    (consumer-stop! consumer)
    (is (true? (consumer-started? consumer)))
    (is (false? (consumer-finished? consumer)))
    (is (true? (consumer-stopped? consumer)))))

(defn- try-make-search-data-future [project]
  (let [report-error! (fn/make-call-logger)
        search-data-future (project-search/make-search-data-future report-error! project fn/constantly-true)]
    (deref search-data-future)
    (when (is (= [] (fn/call-logger-calls report-error!)))
      search-data-future)))

;; Search must reuse a blocked resource's source without rereading its file or making it saveable.
(deftest search-blocked-resource-test
  (test-util/with-loaded-project search-project-path
    (test-util/with-ui-run-later-rebound
      (let [node-id (project/get-resource-node project "/game_objects/search_test.go")
            save-error (g/node-value node-id :save-value)
            source-value (g/node-value node-id :source-value)
            blocked-resource (g/node-value node-id :resource)
            read-count (atom 0)
            original-reader io/reader
            search-data (with-redefs [io/reader (fn [input & opts]
                                                  (when (= blocked-resource input)
                                                    (swap! read-count inc))
                                                  (apply original-reader input opts))]
                          @(try-make-search-data-future project))
            entry (coll/first-where #(= "/game_objects/search_test.go" (resource/proj-path (:resource %))) search-data)
            search-fn (:search-fn (resource/resource-type (:resource entry)))]
        (is (g/error-value? save-error))
        (is (= 0 @read-count))
        (is (= source-value (:search-value entry)))
        (is (= ["peanutbutterjellytime"]
               (mapv match->value (search-fn (:search-value entry) (search-fn "peanutbutterjellytime")))))
        (is (= save-error (g/node-value node-id :save-value)))
        (is (g/error-value? (g/node-value node-id :save-data)))))))

;; Propagated save errors must fall back to saved content without changing the resource's unsaved edits.
(deftest search-falls-back-after-dependency-error-test
  (test-util/with-temp-project-content
    {"/parent.collection" {:name "saved-name"
                           :collection-instances [{:id "child" :collection "/child.collection"}]}
     "/child.collection" {:name "child"}}
    (let [parent (project/get-resource-node project "/parent.collection")
          resource (g/node-value parent :resource)
          search-value! (fn []
                          (g/with-auto-evaluation-context evaluation-context
                            (project-search/search-value parent resource evaluation-context)))]
      (is (= "saved-name" (:name (search-value!))))
      (g/set-property! parent :name "unsaved-name")
      (is (= "unsaved-name" (:name (search-value!))))
      (g/mark-defective! (:source-id (first (g/inputs (g/now) parent :ref-coll-ddf)))
                         (g/error-fatal "Failed dependency."))
      (is (g/error-value? (g/node-value parent :save-value)))
      (is (coll/empty? (g/raw-property-value (g/now) parent :_output-jammers)))
      (is (= (g/node-value parent :source-value) (search-value!)))
      (is (= "saved-name" (:name (search-value!))))
      (is (= "unsaved-name" (g/node-value parent :name))))))

(g/defnode PluginSearchResource
  (inherits resource-node/ResourceNode)
  (property value g/Any)
  (output save-value g/Any (g/fnk [value] value)))

;; Searching shells caches source-value and disk-sha256 without loading nodes or
;; discovering dependencies. Later searches and materialization reuse the read.
;; Failed reads are cached on the shell and excluded from search results.
(deftest search-caches-shell-reads-test
  (doseq [editable [false true]]
    (testing (str "editable: " editable)
      (let [project-path
            (test-util/make-temp-project-copy! "test/resources/empty_project")]
        (with-open [_ (test-util/make-directory-deleter project-path)]
          (when-not editable
            (test-util/set-non-editable-directories! project-path ["/resources"]))
          (with-clean-system
            (let [workspace (test-util/setup-workspace! project-path)
                  reads (atom {})
                  load-calls (atom [])
                  dependency-calls (atom [])
                  prerequisite-calls (atom [])
                  search-errors (atom [])

                  contents
                  {"/resources/valid.searchcache" {:value "needle"}
                   "/resources/empty.searchcache" {}
                   "/resources/nil.searchcache" nil
                   "/resources/blocked.searchcache" {:prerequisites ["/missing.searchcache"]}
                   "/resources/broken.searchcache" {:read-error true}}]
              (g/transact
                (workspace/register-resource-type workspace
                  :ext "searchcache"
                  :editable editable
                  :node-type PluginSearchResource
                  :textual? true
                  :auto-connect-save-data? false
                  :read-fn
                  (fn read-search-resource [_read-opts resource input]
                    (swap! reads update (resource/proj-path resource) (fnil inc 0))
                    (let [source-value (edn/read-string (slurp input))]
                      (if-not (:read-error source-value)
                        source-value
                        (throw (ex-info "Failed to read search resource." {})))))
                  :write-fn pr-str
                  :search-fn resource-node/default-ddf-resource-search-fn
                  :dependencies-fn
                  (fn dependencies [_read-opts resource _source-value]
                    (swap! dependency-calls conj (resource/proj-path resource))
                    [])
                  :prerequisites-fn
                  (fn prerequisites [_read-opts resource source-value]
                    (swap! prerequisite-calls conj (resource/proj-path resource))
                    (:prerequisites source-value))
                  :load-fn
                  (fn load-search-resource [_load-opts {:keys [node-id resource source-value]}]
                    (swap! load-calls conj (resource/proj-path resource))
                    (g/set-property node-id :value source-value))))
              (doseq [[proj-path source-value] contents]
                (test-util/write-file-resource! workspace proj-path source-value))
              (workspace/resource-sync! workspace)
              (let [project (test-util/setup-project! workspace)]
                (is (= {} @reads))
                (dotimes [_ 2]
                  (let [search-data
                        (log/without-logging
                          @(project-search/make-search-data-future
                             (fn report-error! [error]
                               (swap! search-errors conj error))
                             project
                             (fn search-resource? [resource]
                               (= "searchcache" (resource/type-ext resource)))))]
                    ;; Wait for search to commit its evaluation context.
                    (test-util/await-queued-ui-actions!)
                    (is (= (dissoc contents "/resources/broken.searchcache" "/resources/nil.searchcache")
                           (coll/into-> search-data {}
                             (map (fn [{:keys [resource search-value]}]
                                    (coll/pair (resource/proj-path resource) search-value))))))
                    (doseq [[proj-path source-value] contents]
                      (let [node-id (test-util/resource-node project proj-path)
                            node (g/node-by-id (g/now) node-id)]
                        (is (g/shell-node? node))
                        (is (not (resource-node/loaded? node-id)))
                        (is (= 1 (@reads proj-path)))
                        (if (:read-error source-value)
                          (is (g/error-value? (:source-value+disk-sha256 node)))
                          (is (= [source-value (resource/resource->sha256-hex (resource-node/resource node-id))]
                                 (:source-value+disk-sha256 node))))))
                    (is (= [] @load-calls))
                    (is (= [] @dependency-calls))
                    (is (= [] @prerequisite-calls))
                    (is (= [] @search-errors))))
                (let [node-id
                      (test-util/resource-node project "/resources/valid.searchcache")

                      resource (resource-node/resource node-id)]
                  (is (= {:value "needle"} (g/node-value node-id :save-value)))
                  (is (= 1 (@reads "/resources/valid.searchcache")))
                  (is (= ["/resources/valid.searchcache"] @load-calls))
                  (when editable
                    (g/set-property! node-id :value {:value "unsaved"})
                    (g/with-auto-evaluation-context evaluation-context
                      (is (= {:value "unsaved"}
                             (project-search/search-value node-id resource evaluation-context))))))
                (let [node-id
                      (test-util/resource-node project "/resources/blocked.searchcache")

                      resource (resource-node/resource node-id)]
                  (is (g/error-value? (g/node-value node-id :save-value)))
                  (g/with-auto-evaluation-context evaluation-context
                    (is (= (contents "/resources/blocked.searchcache")
                           (project-search/search-value node-id resource evaluation-context))))
                  (is (= 1 (@reads "/resources/blocked.searchcache")))
                  (is (= ["/resources/valid.searchcache"] @load-calls)))))))))))

;; A plugin matcher receives its registered reader's value. A bad value in one
;; file must leave matches from other files and the completion signal intact.
(deftest plugin-search-matcher-error-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (g/transact
      (workspace/register-resource-type workspace
        :ext "pluginsearch"
        :node-type PluginSearchResource
        :textual? true
        :read-fn (fn read-plugin-value [_read-opts _resource input] (edn/read-string (slurp input)))
        :write-fn pr-str
        :load-fn (fn load-plugin-value [_load-opts {:keys [node-id source-value]}]
                   (g/set-property node-id :value source-value))
        :search-fn (fn search-plugin-value
                     ([query] (re-pattern query))
                     ([value pattern]
                      (when (re-find pattern (:text value))
                        [{:match-type :match-type-text :text (:text value)}])))))
    (test-util/write-file-resource! workspace "/a.pluginsearch" {:text 42})
    (test-util/write-file-resource! workspace "/b.pluginsearch" {:text "needle"})
    (test-util/write-file-resource! workspace "/c.lua" "return 'needle'")
    (workspace/resource-sync! workspace)
    (g/set-property! (test-util/resource-node project "/b.pluginsearch") :value {:text "unsaved needle"})
    (let [consumer (promise)
          reported-error (promise)

          {:keys [start-search! abort-search!]}
          (project-search/make-file-searcher
            workspace project #(deliver consumer %) fn/constantly-nil #(deliver reported-error %))]
      (try
        (start-search! "needle" "pluginsearch,lua" false)
        (let [error (deref reported-error 10000 nil)
              poll-results! (deref consumer 10000 nil)
              results (when poll-results! (vec (poll-results!)))]
          (is (= "/a.pluginsearch" (:proj-path (ex-data error))))
          (is (= ::project-search/done (peek results)))
          (is (= [["/b.pluginsearch" ["unsaved needle"]] ["/c.lua" ["return 'needle'"]]]
                 (matched-text-by-proj-path (filterv map? results)))))
        (finally
          (abort-search!))))))

(deftest file-searcher-test
  (test-util/with-loaded-project search-project-path
    (test-util/with-ui-run-later-rebound
      (testing "All readable textual files are searched, including blocked resources."
        (when-some [search-data-future (try-make-search-data-future project)]
          ;; Note: This is more of a sanity-check than anything else.
          ;; As we make the search system more flexible, these assumptions might
          ;; not hold.
          (is (= (into (sorted-set)
                       (comp (map second)
                             (filter resource/loaded?)
                             (remove resource/internal?)
                             (filter #(= :file (resource/source-type %)))
                             (filter resource/textual?)
                             (map resource/proj-path))
                       (g/node-value project :node-id+resources))
                 (into (sorted-set)
                       (map (comp resource/proj-path :resource))
                       (deref search-data-future))))))

      (testing "Matches expected results"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              {:keys [start-search! abort-search!]} (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)
              perform-search! (fn [term exts]
                                (start-search! term exts true)
                                (is (true? (test-util/block-until true? timeout-ms consumer-finished? consumer)))
                                (-> consumer consumer-consumed matched-text-by-proj-path))]
          (is (= [] (perform-search! nil nil)))
          (is (= [] (perform-search! "" nil)))
          (is (= [] (perform-search! nil "")))
          (is (set/subset? #{["/modules/colors.lua" ["red = {255, 0, 0},"
                                                     "green = {0, 255, 0},"
                                                     "blue = {0, 0, 255}"]]}
                           (set (perform-search! "255" nil))))
          (is (set/subset? #{["/scripts/actors.script" ["\"Will Smith\""]]
                             ["/scripts/apples.script" ["\"Granny Smith\""]]}
                           (set (perform-search! "smith" "script"))))
          (is (set/subset? #{["/modules/colors.lua" ["return {"]]
                             ["/scripts/actors.script" ["return {"]]
                             ["/scripts/apples.script" ["return {"]]}
                           (set (perform-search! "return" "lua, script"))))
          (is (some #(.startsWith % "/builtins")
                    (map first (perform-search! "return" "lua, script"))))
          (is (= [["/foo.bar" ["Buckle my shoe;"]]] (perform-search! "buckle" nil)))
          (abort-search!)
          (is (true? (test-util/block-until true? timeout-ms consumer-stopped? consumer)))
          (is (= [] (fn/call-logger-calls report-error!)))))

      (testing "Search can be aborted"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              {:keys [start-search! abort-search!]} (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)]
          (start-search! "*" nil true)
          (is (true? (consumer-started? consumer)))
          (abort-search!)
          (is (true? (test-util/block-until true? timeout-ms consumer-stopped? consumer)))
          (is (= [] (fn/call-logger-calls report-error!)))))

      (testing "Matches among specified file extensions"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              {:keys [start-search! abort-search!]} (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)
              search-string "peaNUTbutterjellytime"
              perform-search! (fn [term exts]
                                (start-search! term exts true)
                                (is (true? (test-util/block-until true? timeout-ms consumer-finished? consumer)))
                                (-> consumer consumer-consumed matched-text-by-proj-path))]
          (are [expected-count exts]
            (= expected-count (count (perform-search! search-string exts)))
            1 "g"
            1 "go"
            1 ".go"
            1 "*.go"
            2 "go,sCR"
            2 nil
            2 ""
            0 "lua"
            1 "lua,go"
            1 " lua,  go"
            1 " lua,  GO"
            1 "script")
          (abort-search!)
          (is (true? (test-util/block-until true? timeout-ms consumer-stopped? consumer)))
          (is (= [] (fn/call-logger-calls report-error!)))))

      (testing "Include or exclude matches inside libraries"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              {:keys [start-search! abort-search!]} (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)
              perform-search! (fn [term exts include-libraries?]
                                (start-search! term exts include-libraries?)
                                (is (true? (test-util/block-until true? timeout-ms consumer-finished? consumer)))
                                (-> consumer consumer-consumed match-proj-paths))]
          (is (= #{}
                 (perform-search! "socket" "lua" false)))
          (is (= #{"/builtins/scripts/socket.lua"}
                 (perform-search! "socket" "lua" true)))
          (abort-search!)
          (is (true? (test-util/block-until true? timeout-ms consumer-stopped? consumer)))
          (is (= [] (fn/call-logger-calls report-error!)))))

      (testing "Preparation only builds search data for filter-matching resources"
        (let [report-error! (fn/make-call-logger)
              all-data (deref (project-search/make-search-data-future report-error! project fn/constantly-true))
              script-data (deref (project-search/make-search-data-future
                                   report-error! project
                                   (fn [resource] (= "script" (resource/type-ext resource)))))]
          (is (pos? (count script-data)))
          (is (< (count script-data) (count all-data)))
          (is (= #{"script"}
                 (into #{} (map (comp resource/type-ext :resource)) script-data)))
          (is (= [] (fn/call-logger-calls report-error!)))))

      (testing "Preparation is cached per filter and rebuilt only when the filter changes"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              builds (atom 0)
              real-make-future project-search/make-search-data-future]
          (with-redefs [project-search/make-search-data-future
                        (fn [& args]
                          (swap! builds inc)
                          (apply real-make-future args))]
            (let [{:keys [start-search! abort-search!]}
                  (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)]
              (is (= 0 @builds))
              (start-search! "return" "script" true)
              (is (= 1 @builds))
              (start-search! "smith" "script" true)
              (is (= 1 @builds))
              (start-search! "return" "lua" true)
              (is (= 2 @builds))
              (abort-search!)
              (is (true? (test-util/block-until true? timeout-ms consumer-stopped? consumer)))
              (is (= [] (fn/call-logger-calls report-error!)))))))

      (testing "Aborting an in-flight preparation evicts it from the cache"
        (let [report-error! (fn/make-call-logger)
              consumer (make-consumer report-error!)
              start-consumer! (partial consumer-start! consumer)
              stop-consumer! consumer-stop!
              preparation-started (promise)
              builds (atom 0)
              first-future-atom (atom nil)
              real-make-future project-search/make-search-data-future]
          (with-redefs [project-search/make-search-data-future
                        (fn [& args]
                          (if (= 1 (swap! builds inc))
                            (let [blocking-promise (promise)
                                  blocking-future (future
                                                    (deliver preparation-started true)
                                                    (deref blocking-promise))]
                              (reset! first-future-atom blocking-future)
                              blocking-future)
                            (apply real-make-future args)))]
            (let [{:keys [start-search! abort-search!]}
                  (project-search/make-file-searcher workspace project start-consumer! stop-consumer! report-error!)]
              (start-search! "255" nil true)
              (is (true? (deref preparation-started timeout-ms false)))
              (abort-search!)
              (is (future-cancelled? @first-future-atom))
              (start-search! "255" nil true)
              (is (= 2 @builds))
              (is (true? (test-util/block-until true? timeout-ms consumer-finished? consumer)))
              (is (seq (consumer-consumed consumer)))
              (abort-search!)
              (is (= [] (fn/call-logger-calls report-error!))))))))))
