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

(ns integration.web-server-test
  (:require [cljfx.api :as fx]
            [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.code.view :as view]
            [editor.command-requests :as command-requests]
            [editor.console :as console]
            [editor.doc :as doc]
            [editor.engine-profiler :as engine-profiler]
            [editor.fs :as fs]
            [editor.gl :as gl]
            [editor.handler :as handler]
            [editor.hot-reload :as hot-reload]
            [editor.http-server.prefs :as http-server.prefs]
            [editor.pipeline.bob :as bob]
            [editor.prefs :as prefs]
            [editor.progress :as progress]
            [editor.scene :as scene]
            [editor.ui :as ui]
            [editor.web-server :as web-server]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.test-support :refer [with-clean-system]]
            [util.coll :as coll]
            [util.eduction :as e]
            [util.http-client :as http]
            [util.http-server :as http-server]
            [util.http-server.types :as http-server.types]
            [util.path :as path])
  (:import [java.io BufferedReader ByteArrayInputStream ByteArrayOutputStream InputStream InputStreamReader OutputStream SequenceInputStream]
           [java.lang ProcessHandle]
           [java.nio.charset StandardCharsets]
           [javafx.scene Scene]
           [javafx.scene.layout Region]
           [javafx.stage Stage]
           [javax.imageio ImageIO]))

(set! *warn-on-reflection* true)

(defn count-bytes [response]
  (if (is (instance? byte/1 (:body response)))
    (update response :body count)
    response))

(defn ignore-date [response]
  (if (is (contains? (:headers response) "date"))
    (update response :headers dissoc "date")
    response))

(deftest response-construction-test
  (is (= {:status 200} (http-server/response 200)))
  ;; text
  (is (= {:status 200
          :headers {"content-type" "text/plain; charset=utf-8"
                    "content-length" "12"}
          :body 12}
         (count-bytes (http-server/response 200 "Hello world!"))))
  (is (= {:status 200
          :headers {"content-type" "application/octet-stream"
                    "content-length" "6"}
          :body 6}
         (count-bytes (http-server/response 200 (.getBytes "Binary" StandardCharsets/UTF_8)))))
  (is (= {:status 200
          :headers {"content-type" "application/octet-stream"
                    "content-length" "16"}
          :body 16}
         (count-bytes (http-server/response 200 {"content-type" "application/octet-stream"} "Text, but binary"))))
  ;; file->path
  (is (= {:status 200
          :headers {"content-type" "text/plain"}
          :body (path/of "project.clj")}
         (http-server/response 200 (io/file "project.clj"))))
  ;; resource: jar file url
  (is (= {:status 200
          :headers {"content-type" "text/plain"}
          :body (io/resource "cljfx/api.clj")}
         (http-server/response 200 (io/resource "cljfx/api.clj"))))
  ;; resource: file url
  (is (= {:status 200
          :body (io/resource "about.fxml")}
         (http-server/response 200 (io/resource "about.fxml"))))

  (test-util/with-loaded-project
    ;; editor resources: file->path
    (is (= {:status 200
            :headers {"content-type" "text/plain"}
            :body (path/of (workspace/project-directory workspace) "game.project")}
           (http-server/response 200 (workspace/find-resource workspace "/game.project"))))
    ;; editor resources: zip as is
    (is (= {:status 200
            :headers {"content-type" "text/plain"}
            :body (workspace/find-resource workspace "/builtins/docs/licenses.md")}
           (http-server/response 200 (workspace/find-resource workspace "/builtins/docs/licenses.md"))))))

(defn- get-written-response [response & http-client-args]
  (with-open [server (http-server/start! (http-server/router-handler {"/" {"GET" (constantly response)}}))]
    (ignore-date @(apply http/request (http-server/local-url server) http-client-args))))

(defn- count-resource-bytes [resource]
  (let [baos (ByteArrayOutputStream.)
        _ (with-open [is (io/input-stream resource)]
            (io/copy is baos))]
    (count (.toByteArray baos))))

;; Verifies that the server URL preserves its explicit bind address and assigned
;; port, and reaches the server without relying on machine hostname resolution.
(deftest explicit-ipv4-bind-test
  (with-open [server (http-server/start!
                       (http-server/router-handler
                         {"/" {"GET" (constantly (http-server/response 200 "OK"))}})
                       :host "127.0.0.1")]
    (let [port (http-server/port server)
          url (http-server/url server)
          expected-url (str "http://127.0.0.1:" port)]
      (when (is (= expected-url url))
        (let [response @(http/request url :as :string)]
          (is (= 200 (:status response)))
          (is (= "OK" (:body response))))))))

(deftest response-write-test
  ;; file
  (let [project-clj-size (path/byte-size "project.clj")]
    (is (= {:status 200
            :headers {"content-length" (str project-clj-size)
                      "content-type" "text/plain"}
            :body project-clj-size}
           (count-bytes (get-written-response (http-server/response 200 (io/file "project.clj")) :as :byte-array)))))
  ;; jar file resource
  (let [res (io/resource "cljfx/api.clj")
        size (count-resource-bytes res)]
    (is (= {:status 200
            :headers {"content-length" (str size)
                      "content-type" "text/plain"}
            :body size}
           (count-bytes (get-written-response (http-server/response 200 res) :as :byte-array)))))
  ;; file resource
  (let [res (io/resource "about.fxml")
        size (count-resource-bytes res)]
    (is (= {:status 200
            :headers {"content-length" (str size)
                      "content-type" "application/xml"}
            :body size}
           (count-bytes (get-written-response (http-server/response 200 res) :as :byte-array)))))
  (test-util/with-loaded-project
    ;; editor file resource
    (let [res (workspace/find-resource workspace "/game.project")
          size (count-resource-bytes res)]
      (is (= {:status 200
              :headers {"content-length" (str size)
                        "content-type" "text/plain"}
              :body size}
             (count-bytes (get-written-response (http-server/response 200 res) :as :byte-array)))))
    ;; editor zip resource
    (let [res (workspace/find-resource workspace "/builtins/docs/licenses.md")
          size (count-resource-bytes res)]
      (is (= {:status 200
              :headers {"content-length" (str size)
                        "content-type" "text/plain"}
              :body size}
             (count-bytes (get-written-response (http-server/response 200 res) :as :byte-array))))))
  ;; for some valid responses we can't infer the size beforehand
  (is (= {:status 200
          :headers {"transfer-encoding" "chunked"}
          :body "input stream"}
         (get-written-response
           (http-server/response
             200
             (ByteArrayInputStream. (.getBytes "input stream" StandardCharsets/UTF_8)))
           :as :string)))
  (is (= {:status 200
          :headers {"transfer-encoding" "chunked"}
          :body "connection write"}
         (get-written-response
           (http-server/response
             200
             (reify http-server.types/ConnectionWrite
               (connection-write! [_ output-stream]
                 (.write ^OutputStream output-stream (.getBytes "connection write" StandardCharsets/UTF_8)))))
           :as :string))))

(defn- schema-leaves
  ([schema]
   (schema-leaves [] schema))
  ([path schema]
   (case (:type schema)
     :object (e/cons
               [path schema]
               (e/mapcat
                 (fn [[k v]]
                   (schema-leaves (conj path k) v))
                 (:properties schema)))
     [[path schema]])))

(defn- default-value [schema]
  (if (contains? schema :default)
    (:default schema)
    (if (= :keyword (:type schema))
      :test
      (prefs/default-value schema))))

(defn- different-value [value schema]
  (case (:type schema)
    :boolean (not value)
    (:password :string :locale) (str value "++")
    :keyword (keyword (str (if value (name value) "foo") "++"))
    (:integer :number) (inc value)
    :one-of (let [[a b] (:schemas schema)]
              (if (prefs/valid? a value)
                (default-value b)
                (default-value a)))
    :array (let [item-schema (:item schema)
                 value (if (coll/empty? value)
                         [(default-value item-schema)]
                         value)]
             (mapv #(different-value % item-schema) value))
    :set (let [item-schema (:item schema)
               value (if (coll/empty? value)
                       #{(default-value item-schema)}
                       value)]
           (into #{} (map #(different-value % item-schema)) value))
    :object (coll/pair-map-by
              key
              (fn [[k v]]
                (different-value (k value (default-value v)) v))
              (:properties schema))
    :object-of (let [{:keys [key val]} schema
                     value (if (coll/empty? value)
                             {(default-value key) (default-value val)}
                             value)]
                 (into {}
                       (map (fn [[k v]]
                              (coll/pair (different-value k key) (different-value v val))))
                       value))
    :tuple (mapv different-value value (:items schema))
    :enum (let [{:keys [values]} schema
                [a b] values]
            (if (= value a) b a))))

(deftest prefs-endpoint-roundtrip-test
  (let [global-prefs (prefs/global (fs/create-temp-file!))

        make-project-prefs
        (fn make-project-prefs []
          (prefs/make :parent global-prefs :scopes {:project (fs/create-temp-file!)}))

        prefs (make-project-prefs)]
    (with-open [server (http-server/start! (http-server/router-handler (http-server.prefs/routes prefs)))]
      (let [url (http-server/local-url server)]
        (testing "A project preference stays local to the project that received the POST"
          (let [response
                @(http/request (str url "/prefs/run/instance-count") :method "POST" :body "2")]
            (is (= 200 (:status response)))
            (is (= 2 (prefs/get prefs [:run :instance-count])))
            (is (= 1 (prefs/get (make-project-prefs) [:run :instance-count])))))
        (doseq [[path schema] (schema-leaves (prefs/schema prefs []))]
          (let [path-str (coll/join-to-string "/" (e/map name path))
                path-url (str url "/prefs/" path-str)]
            (testing path-str
              (let [first-get @(http/request path-url :as :string)]
                (when (is (= 200 (:status first-get)))
                  (let [first-json (json/read-str (:body first-get))
                        first-clj (prefs/get prefs path)]
                    (testing "write the same value"
                      (when (is (= 200 (:status @(http/request path-url :method "POST" :body (json/write-str first-json)))))
                        (let [second-get @(http/request path-url :as :string)]
                          (when (is (= 200 (:status second-get)))
                            (let [second-json (json/read-str (:body second-get))
                                  second-clj (prefs/get prefs path)]
                              (is (= first-json second-json))
                              (is (= first-clj second-clj)))))))
                    (testing "write a different value"
                      (let [new-value (different-value (prefs/get prefs path) schema)]
                        (when (is (= 200 (:status @(http/request path-url :method "POST" :body (json/write-str new-value)))))
                          (let [second-get @(http/request path-url :as :string)]
                            (when (is (= 200 (:status second-get)))
                              (let [second-json (json/read-str (:body second-get))
                                    second-clj (prefs/get prefs path)]
                                (is (not= first-json second-json))
                                (is (not= first-clj second-clj))
                                (is (= new-value second-clj))))))))))))))))))

(deftest bob-endpoint-test
  (with-clean-system
    (let [token "test-token"
          invocations (atom [])
          bob-result (atom {})]
      (with-open [server (http-server/start!
                           (web-server/make-dynamic-handler
                             (command-requests/router
                               nil
                               test-util/localization
                               nil
                               token
                               (fn invoke-bob! [options commands]
                                 (swap! invocations conj [options commands])
                                 @bob-result))))]
        (let [request! (fn request! [body authorization]
                         @(http/request (str (http-server/local-url server) "/bob")
                                        :method "POST"
                                        :headers (cond-> {"content-type" "application/json"}
                                                   authorization (assoc "authorization" authorization))
                                        :body (json/write-str body)
                                        :as :string))]
          (testing "Requires bearer token"
            (doseq [authorization [nil "Bearer wrong-token"]]
              (let [{:keys [status]} (request! {} authorization)]
                (is (= 401 status))))
            (is (coll/empty? @invocations)))

          (testing "Validates request structure"
            (doseq [body [[]
                          {"options" []}
                          {"commands" {}}
                          {"commands" ["build" 1]}]]
              (let [{:keys [status]} (request! body (str "Bearer " token))]
                (is (= 400 status))))
            (is (coll/empty? @invocations)))

          (testing "Invokes Bob with options and commands"
            (let [options {"platform" "x86_64-linux"
                           "archive" true}
                  commands ["build" "bundle"]
                  {:keys [status body]} (request! {"options" options
                                                   "commands" commands}
                                                  (str "Bearer " token))]
              (is (= 200 status))
              (is (= {:success true :issues []} (json/read-str body :key-fn keyword)))
              (is (= [[options commands]] @invocations))))

          (testing "Reports Bob errors"
            (reset! bob-result {:error (g/error-fatal "Bob failed")})
            (let [{:keys [status body]} (request! {} (str "Bearer " token))
                  response (json/read-str body :key-fn keyword)]
              (is (= 422 status))
              (is (false? (:success response)))
              (is (= [{:message "Bob failed" :severity "error"}]
                     (:issues response))))))))))

(when (gl/supported?)
  ;; Verifies the preview endpoint renders a PNG at the requested dimensions.
  (deftest web-server-preview-test
    (test-util/with-loaded-project
      (with-open [server (http-server/start!
                           (web-server/make-dynamic-handler
                             (scene/routes project app-view)))]
        (let [{:keys [status headers body]}
              @(http/request
                 (str (http-server/local-url server) "/preview/collection/components/test.gui?width=32&height=32")
                 :as :byte-array)]
          (is (= 200 status))
          (is (= "image/png" (get headers "content-type")))
          (let [image (ImageIO/read (ByteArrayInputStream. body))]
            (is (= 32 (.getWidth image)))
            (is (= 32 (.getHeight image)))))))))

(deftest web-server-test
  (test-util/with-loaded-project
    (let [root (doto (Region.)
                 (ui/context! :global
                              {:workspace workspace
                               :changes-view workspace}
                              (reify handler/SelectionProvider
                                (selection [_this _evaluation-context])
                                (succeeding-selection [_this _evaluation-context])
                                (alt-selection [_this _evaluation-context]))))
          [_console console-view]
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [console console/ConsoleNode
                             console-view [view/CodeEditorView :gutter-view (console/->ConsoleGutterView)]]
                (g/connect console :_node-id console-view :resource-node))))]

      (binding [ui/*main-stage* (atom @(fx/on-fx-thread (doto (Stage.) (.setScene (Scene. root)))))]
        (with-open [server (http-server/start!
                             (web-server/make-dynamic-handler
                               (into [] cat [(engine-profiler/routes)
                                             (web-server/built-in-routes project)
                                             (console/routes console-view)
                                             (hot-reload/routes workspace)
                                             (bob/routes project)
                                             (scene/routes project app-view)
                                             (command-requests/router root test-util/localization progress/null-render-progress! "test-token" (fn [_ _]))
                                             (doc/routes)])))]
          (let [url (http-server/local-url server)]
            (let [{:keys [status headers body]} @(http/request (str url "/") :as :string)]
              (is (= 200 status))
              (is (= "text/html; charset=utf-8" (get headers "content-type")))
              (is (string/includes? body "Defold Editor HTTP Server"))
              (is (string/includes? body "/openapi.json")))
            (let [{:keys [status headers body]} @(http/request (str url "/info") :as :string)
                  json-body (json/read-str body)]
              (is (= 200 status))
              (is (= "application/json" (get headers "content-type")))
              (is (= (.pid (ProcessHandle/current)) (get json-body "pid")))
              (is (contains? json-body "project_title"))
              (is (not (contains? json-body "targets"))))
            (let [{:keys [status headers body]} @(http/request (str url "/openapi.json") :as :string)]
              (is (= 200 status))
              (is (= "application/json" (get headers "content-type")))
              (let [json-body (json/read-str body)]
                (is (= "3.0.3" (get json-body "openapi")))
                (is (= "Read per-session token from `.internal/editor.token`, then send it as `Authorization: Bearer <token>`."
                       (get-in json-body ["components" "securitySchemes" "token" "description"])))
                (is (contains? (get json-body "paths") "/console"))
                (is (contains? (get json-body "paths") "/console/stream"))
                (is (contains? (get json-body "paths") "/preview/{path}"))
                (is (get-in json-body ["paths" "/info" "get" "responses" "200"]))
                (is (get-in json-body ["paths" "/targets" "get" "responses" "200"]))
                (let [get-ref (get-in json-body ["paths" "/ref" "get"])
                      param-names (into #{} (map #(get % "name")) (get get-ref "parameters"))]
                  (is get-ref)
                  (is (coll/every? param-names ["environment" "language" "q"])))
                (let [paths (get json-body "paths")
                      post-build-html5 (get-in paths ["/command/build-html5" "post"])
                      post-compile (get-in paths ["/command/compile" "post"])
                      post-run (get-in paths ["/command/run" "post"])]
                  (is (not (contains? paths "/command/build")))
                  (is (get-in post-build-html5 ["responses" "default"]))
                  (is (get-in post-compile ["responses" "default"]))
                  (is (get-in post-run ["responses" "default"]))
                  (let [focus-parameter (coll/first-where #(= "focus" (get % "name")) (get post-run "parameters"))]
                    (is (= "query" (get focus-parameter "in")))
                    (is (= {"type" "boolean" "default" true} (get focus-parameter "schema")))))))
            (let [{:keys [status]} @(http/request (str url "/command/run?focus=invalid") :method "POST")]
              (is (= 400 status)))
            (let [{:keys [status headers body]} @(http/request (str url "/ref?environment=runtime&language=Lua&q=go.property") :as :string)
                  json-body (json/read-str body :key-fn keyword)]
              (is (= 200 status))
              (is (= "application/json" (get headers "content-type")))
              (is (not (coll/empty? json-body)))
              (is (coll/every? #(= "runtime" (:environment %)) json-body))
              (is (coll/every? #(= "Lua" (:language %)) json-body))
              (is (coll/any? #(= "go.property" (:name %)) json-body)))
            (let [{:keys [status headers body]} @(http/request (str url "/ref?environment=editor&q=editor.prefs.get") :as :string)
                  json-body (json/read-str body :key-fn keyword)]
              (is (= 200 status))
              (is (= "application/json" (get headers "content-type")))
              (is (not (coll/empty? json-body)))
              (is (coll/every? #(= "editor" (:environment %)) json-body))
              (is (coll/any? #(= "editor.prefs.get" (:name %)) json-body)))
            (let [{:keys [status body]} @(http/request (str url "/ref?q=game%20object") :as :string)
                  json-body (json/read-str body :key-fn keyword)]
              (is (= 200 status))
              (is (not (coll/empty? json-body))))
            (let [{:keys [status body]} @(http/request (str url "/ref?q=go.property%7Ceditor.prefs.get") :as :string)
                  json-body (json/read-str body :key-fn keyword)]
              (is (= 200 status))
              (is (coll/any? #(= "go.property" (:name %)) json-body))
              (is (coll/any? #(= "editor.prefs.get" (:name %)) json-body)))
            (let [{:keys [status body]} @(http/request (str url "/ref?environment=editor,runtime&language=Lua,C%2B%2B&q=property") :as :string)
                  json-body (json/read-str body :key-fn keyword)]
              (is (= 200 status))
              (is (coll/any? #(= "editor" (:environment %)) json-body))
              (is (coll/any? #(= "runtime" (:environment %)) json-body))
              (is (coll/any? #(= "Lua" (:language %)) json-body))
              (is (coll/any? #(= "C++" (:language %)) json-body))
              (is (coll/every? (fn [element]
                                 (#{"Lua" "C++"} (:language element)))
                               json-body)))
            (let [{:keys [status headers body]} @(http/request (str url "/engine-profiler/") :as :string)]
              (is (= 200 status))
              (is (= "text/html" (get headers "content-type")))
              (is (string/includes? body "<html")))
            (let [{:keys [status headers body]} @(http/request (str url "/engine-profiler/remotery/vis/Code/ThreadFrame.js") :as :string)]
              (is (= 200 status))
              (is (= "text/javascript" (get headers "content-type")))
              (is (string/includes? body "class ThreadFrame")))
            (let [{:keys [status headers body]} @(http/request (str url "/console") :as :string)]
              (is (= 200 status))
              (is (= "application/json" (get headers "content-type")))
              (is (string/includes? body "\"lines\":")))
            ;; Bob and the browser share the console until the next launch.
            (testing "Only the active HTML5 launch can post to the console"
              (let [prefs (test-util/make-test-prefs)
                    options (bob/build-html5-bob-options project prefs)
                    editor-log-token (:editor-log-token options)
                    bob-output (.getBytes "Bob output\n" StandardCharsets/UTF_8)

                    post!
                    (fn post! [token body]
                      (:status
                        @(http/request (str url "/console")
                                       :method "POST"
                                       :headers (when token {"x-defold-log-token" token})
                                       :body body)))]
                (try
                  (console/pipe-log-stream-to-console! (ByteArrayInputStream. bob-output) editor-log-token)
                  (is (= 403 (post! nil "unrelated")))
                  (is (= 403 (post! (:editor-log-token (bob/build-html5-bob-options project prefs)) "other launch")))
                  (is (= 413 (post! editor-log-token (byte-array (inc (* 256 1024))))))
                  (testing "An interrupted upload discards the partial batch without an editor error"
                    ;; Simulate a disconnect after one complete line.
                    (let [handle-request (http-server/handler server)
                          line (.getBytes "partial\n" StandardCharsets/UTF_8)
                          partial (ByteArrayInputStream. line)
                          closed (doto (InputStream/nullInputStream) (.close))

                          response
                          @(handle-request
                             {:method "POST"
                              :path "/console"
                              :headers {"x-defold-log-token" editor-log-token}
                              :body (SequenceInputStream. partial closed)})]
                      (is (= 400 (:status response)))))
                  (let [stream-url (str url "/console/stream")
                        response @(http/request stream-url :as :input-stream)]
                    (with-open [^InputStream body (:body response)]
                      (let [^BufferedReader reader
                            (io/reader body :encoding "UTF-8")]
                        (is (= "Bob output" (deref (future (.readLine reader)) 2000 ::timeout)))
                        (is (= 204 (post! editor-log-token "DEBUG:SCRIPT: héllo\r\n\nERROR:SCRIPT: oops\n")))
                        (is (= 204 (post! editor-log-token "last line")))
                        (is (= ["DEBUG:SCRIPT: héllo" "" "ERROR:SCRIPT: oops" "last line"]
                               (deref (future (mapv (fn [_] (.readLine reader)) (range 4))) 2000 ::timeout))))))
                  (console/set-log-service-stream nil)
                  (is (= 403 (post! editor-log-token "stale")))
                  (is (= 403 (post! nil "missing")))
                  (finally
                    (console/set-log-service-stream nil)))))
            (testing "Console streaming"
              (console/clear-console!)
              (console/append-console-line! "before")
              (let [{:keys [status headers body]} @(http/request (str url "/console/stream") :as :input-stream)]
                (is (= 200 status))
                (is (= "text/plain; charset=utf-8" (get headers "content-type")))
                (with-open [^java.io.InputStream body body
                            ^BufferedReader reader (BufferedReader. (InputStreamReader. body StandardCharsets/UTF_8))]
                  (is (= "before" (deref (future (.readLine reader)) 2000 ::timeout)))
                  (console/append-console-line! "after")
                  (is (= "after" (deref (future (.readLine reader)) 2000 ::timeout)))
                  (console/clear-console!)
                  (is (= "" (deref (future (.readLine reader)) 2000 ::timeout)))
                  (let [buffer (char-array 11)
                        read-count (deref (future (.read reader buffer 0 (alength buffer))) 2000 ::timeout)]
                    (is (= (alength buffer) read-count))
                    (is (= "\u001b[3J\u001b[H\u001b[2J" (String. buffer)))))))
            (let [{:keys [status]} @(http/request (str url "/command/") :as :string)]
              (is (= 404 status)))
            (let [{:keys [status headers body]} @(http/request (str url "/command/build-html5") :as :string)]
              (is (= 405 status))
              (is (= "OPTIONS, POST" (get headers "allow")))
              (is (= "405 Method Not Allowed\n" body)))
            (let [opened-url (promise)]
              (with-redefs [ui/open-url opened-url]
                (let [{:keys [status body]} @(http/request (str url "/command/report-issue") :method "POST" :as :string)]
                  (is (= 200 status))
                  (is (= "200 OK\n" body)))
                (when (is (realized? opened-url))
                  (is (string/includes? @opened-url "github.com/defold/defold/issues")))))))))))
