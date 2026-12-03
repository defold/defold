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

(ns editor.headless-test
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer [deftest is testing]]
            [editor.fs :as fs]
            [editor.os :as os]
            [editor.process :as process]
            [support.process-util :as process-util]
            [util.coll :as coll]
            [util.http-client :as http]
            [util.http-server :as http-server])
  (:import [com.defold.editor.test HeadlessTestHelper]
           [java.io BufferedReader ByteArrayOutputStream Writer]
           [java.lang.management ManagementFactory]
           [java.nio.charset StandardCharsets]
           [java.util.zip ZipEntry ZipOutputStream]
           [org.apache.commons.io FileUtils]))

(set! *warn-on-reflection* true)

(defn- child-options [directory]
  {:dir directory
   :err :stdout
   :timeout-ms 180000
   :env {"DISPLAY" ":65535"
         "WAYLAND_DISPLAY" "defold-nonexistent-headless-test-display"
         "XAUTHORITY" nil
         "DBUS_SESSION_BUS_ADDRESS" nil
         "DEFOLD_HEADLESS_TEST_DIRECTORY" (str directory)
         "JDK_JAVA_OPTIONS" (coll/join-to-string
                              " "
                              (coll/into->
                                (.getInputArguments (ManagementFactory/getRuntimeMXBean))
                                ["-Xmx1g"]
                                (filter #(string/starts-with? % "--add-opens="))))}})

(defn- await-marker! [^BufferedReader reader marker]
  (loop [output []]
    (if-let [line (.readLine reader)]
      (if (= marker line)
        output
        (recur (conj output line)))
      (throw (ex-info "Editor exited before the expected signal."
                      {:marker marker :output output})))))

(defn- write-project! [directory]
  (doseq [[path contents]
          {"game.project" "[project]\ntitle = Headless acceptance\n[bootstrap]\nmain_collection = /main.collectionc\n[input]\ngame_binding = /game.input_bindingc\n"
           "game.input_binding" ""
           "main.collection" "name: \"main\"\ninstances { id: \"main\" prototype: \"/main.go\" }\n"
           "main.go" "components { id: \"script\" component: \"/main.script\" }\n"
           "main.script" "function init(self)\nend\n"
           "notes.txt" "Original text"}]
    (spit (io/file directory path) contents)))

;; Exercise the public HTTP workflows in a real editor process, guarding against
;; project operations depending on a Stage, dialogs, a display, or OpenGL.
(deftest headless-http-workflows
  (when (or (os/is-linux?) (os/is-win32?))
    (let [directory (fs/create-temp-directory! "headless-http")
          _ (write-project! directory)
          project-file (str (io/file directory "game.project"))
          previous-port (atom nil)]
      (process-util/with-child-process (child-options directory)
        HeadlessTestHelper ["--headless" project-file]
        (with-open [reader (io/reader (process/out process))
                    writer (io/writer (process/in process))]
          (await-marker! reader "HEADLESS_READY")
          (let [port (slurp (io/file directory ".internal/editor.port"))
                token (slurp (io/file directory ".internal/editor.token"))

                request!
                (fn request! [path method body]
                  @(http/request (str "http://127.0.0.1:" port path)
                                 :method method :body body :as :string
                                 :headers {"authorization" (str "Bearer " token)}))

                eval! (fn eval! [source] (request! "/eval" "POST" source))]
            (reset! previous-port port)
            (testing "Discovery and Lua evaluation"
              (let [response (request! "/openapi.json" "GET" nil)
                    paths (get (json/read-str (:body response)) "paths")]
                (is (= 200 (:status response)))
                (is (contains? paths "/command/compile"))
                (is (not (contains? paths "/preview/{path}")))
                (is (not (contains? paths "/command/show-console"))))
              (is (= {:status 200 :body "=> 42\n"}
                     (select-keys (eval! "return 6 * 7") [:status :body])))
              (is (= 401 (:status @(http/request (str "http://127.0.0.1:" port "/eval")
                                                 :method "POST" :body "return 1"))))
              (is (= 422 (:status (eval! "error('deliberate failure')"))))
              (is (= 200 (:status (eval! "return true")))))

            (testing "External edits, compile diagnostics, and recovery"
              (is (= 200 (:status (request! "/command/compile" "POST" nil))))
              (is (.isFile (io/file directory "build/default/main.scriptc")))
              (spit (io/file directory "main.script") "function init(self)\n  local value =\nend\n")
              (let [response (request! "/command/compile" "POST" nil)
                    result (json/read-str (:body response))

                    issue
                    (coll/first-where #(= "/main.script" (get % "resource")) (get result "issues"))]
                (is (= 422 (:status response)) (:body response))
                (is (= false (get result "success")))
                (is (string? (get issue "message")) result)
                (is (map? (get issue "range")) result))
              (spit (io/file directory "main.script") "function init(self)\nend\n")
              (is (= 200 (:status (request! "/command/compile" "POST" nil))))
              (is (= 200 (:status (request! "/command/clean-build" "POST" nil)))))

            (testing "Resource transactions and saving"
              (is (string/includes? (:body (eval! "return editor.get('/notes.txt', 'text')")) "Original text"))
              (let [response
                    (eval! "editor.transact({editor.tx.set('/notes.txt', 'text', 'Saved by headless')})\neditor.save()\nreturn editor.get('/notes.txt', 'text')")]
                (is (= 200 (:status response)) (:body response)))
              (is (= "Saved by headless" (slurp (io/file directory "notes.txt")))))

            (testing "Unavailable UI operations return errors and leave the server usable"
              (is (= 501 (:status (request! "/preview/main.collection" "GET" nil))))
              (doseq [path ["/command/show-console" "/command/run" "/command/documentation"]]
                (is (= 501 (:status (request! path "POST" nil)))))
              (doseq [source ["editor.ui.show_dialog({})"
                              "editor.ui.show_external_file_dialog({})"
                              "editor.browse('https://defold.com')"]]
                (let [response (eval! source)]
                  (is (= 422 (:status response)) (:body response))
                  (is (string/includes? (:body response) "unavailable in headless mode")))))

            (testing "Extension reload, library refresh, and Bob build"
              (is (= 200 (:status (request! "/command/reload-extensions" "POST" nil))))
              (is (= 200 (:status (request! "/command/fetch-libraries" "POST" nil))))
              (let [response
                    (request! "/bob" "POST" (json/write-str {:options {:platform (if (os/is-win32?) "x86_64-win32" "x86_64-linux")
                                                                       :archive true
                                                                       :output "build/headless-bob"
                                                                       :bundle-output (str directory "-bundle")}
                                                             :commands ["build" "bundle"]}))]
                (is (= 200 (:status response)) (:body response)))
              (is (.isFile (io/file directory "build/headless-bob/main.scriptc")))
              (let [bundle-directory (io/file (str directory "-bundle"))]
                (is (.isDirectory bundle-directory))
                (when (.isDirectory bundle-directory)
                  (is (coll/not-empty (FileUtils/listFiles bundle-directory ^"[Ljava.lang.String;" (into-array String ["arcd"]) true)))))
              (is (= 200 (:status (request! "/console" "GET" nil)))))

            (.write ^Writer writer "verify\n")
            (.flush ^Writer writer)
            (await-marker! reader "HEADLESS_VERIFIED")
            (if (os/is-linux?)
              (do
                (.destroy process)
                (is (= 143 (process/await-exit-code process))))
              (do
                (.write ^Writer writer "stop\n")
                (.flush ^Writer writer)
                (is (= 0 (process/await-exit-code process)))))))
        (is (not (.exists (io/file directory ".internal/editor.port"))))
        (is (not (.exists (io/file directory ".internal/editor.token")))))
      (is (= "done" (slurp (io/file directory "shutdown-signal"))))

      (testing "Restart reloads saved changes and releases the configured port"
        (process-util/with-child-process (child-options directory)
          HeadlessTestHelper ["--headless" "--port" @previous-port project-file]
          (with-open [reader (io/reader (process/out process))
                      writer (io/writer (process/in process))]
            (await-marker! reader "HEADLESS_READY")
            (let [port (slurp (io/file directory ".internal/editor.port"))
                  token (slurp (io/file directory ".internal/editor.token"))

                  response
                  @(http/request (str "http://127.0.0.1:" port "/eval")
                                 :method "POST" :as :string
                                 :headers {"authorization" (str "Bearer " token)}
                                 :body "return editor.get('/notes.txt', 'text')")]
              (is (= 200 (:status response)))
              (is (= @previous-port port))
              (is (string/includes? (:body response) "Saved by headless")))
            (.write ^Writer writer "stop\n")
            (.flush ^Writer writer)
            (is (= 0 (process/await-exit-code process)))))))))

(defn- library-response [version]
  (let [buffer (ByteArrayOutputStream.)]
    (with-open [zip (ZipOutputStream. buffer)]
      (doseq [[name contents] {"game.project" "[project]\ntitle = Headless library\n[library]\ninclude_dirs = library\n"
                               "library/value.txt" version}]
        (.putNextEntry zip (ZipEntry. ^String name))
        (.write zip (.getBytes ^String contents StandardCharsets/UTF_8))
        (.closeEntry zip)))
    (http-server/response 200 {"etag" version} (.toByteArray buffer))))

(defn- write-extension! [directory version]
  (spit (io/file directory "test.editor_script")
        (str "local M = {}\nfunction M.get_http_server_routes()\n"
             "return {http.server.route('/headless-extension', 'GET', function(request)\n"
             "return '" version "' end)}\nend\nreturn M\n")))

;; Updating dependencies and editor scripts must refresh the project model and
;; extension HTTP routes without relying on desktop notifications or menus.
(deftest headless-library-and-extension-workflow
  (when (or (os/is-linux?) (os/is-win32?))
    (let [directory (fs/create-temp-directory! "headless-libraries")
          version (atom "library version one")]
      (write-project! directory)
      (write-extension! directory "extension one")
      (with-open [library-server (http-server/start!
                                   (http-server/router-handler
                                     {"/library.zip" {"GET" (fn serve-library [_] (library-response @version))}})
                                   :host "127.0.0.1")]
        (process-util/with-child-process (child-options directory)
          HeadlessTestHelper ["--headless" (str (io/file directory "game.project"))]
          (with-open [reader (io/reader (process/out process))
                      writer (io/writer (process/in process))]
            (await-marker! reader "HEADLESS_READY")
            (let [port (slurp (io/file directory ".internal/editor.port"))
                  token (slurp (io/file directory ".internal/editor.token"))

                  request!
                  (fn request! [path method body]
                    @(http/request (str "http://127.0.0.1:" port path)
                                   :method method :body body :as :string
                                   :headers {"authorization" (str "Bearer " token)}))

                  project-file (io/file directory "game.project")

                  dependency-url
                  (str (http-server/local-url library-server) "/library.zip")]
              (testing "Load and reload actual extension code"
                (is (= "extension one" (:body (request! "/headless-extension" "GET" nil))))
                (write-extension! directory "extension two updated")
                (is (= 200 (:status (request! "/command/reload-extensions" "POST" nil))))
                (is (= "extension two updated" (:body (request! "/headless-extension" "GET" nil)))))

              (testing "Fetch a new dependency and refresh a changed archive"
                (spit project-file (string/replace (slurp project-file) "[project]"
                                                   (str "[project]\ndependencies = " dependency-url)))
                (let [response (request! "/command/fetch-libraries" "POST" nil)]
                  (is (= 200 (:status response)) (:body response)))
                (is (string/includes?
                      (:body (request! "/eval" "POST" "return editor.get('/library/value.txt', 'text')"))
                      "library version one"))
                (reset! version "library version two updated")
                (let [response (request! "/command/fetch-libraries" "POST" nil)]
                  (is (= 200 (:status response)) (:body response)))
                (is (string/includes?
                      (:body (request! "/eval" "POST" "return editor.get('/library/value.txt', 'text')"))
                      "library version two updated")))

              (testing "Dependency failures return an error and allow recovery"
                (spit project-file (string/replace (slurp project-file) dependency-url (str dependency-url "/missing")))
                (is (= 422 (:status (request! "/command/fetch-libraries" "POST" nil))))
                (spit project-file (string/replace (slurp project-file) (str dependency-url "/missing") dependency-url))
                (is (= 200 (:status (request! "/command/fetch-libraries" "POST" nil))))))
            (.write ^Writer writer "verify\n")
            (.flush ^Writer writer)
            (await-marker! reader "HEADLESS_VERIFIED")
            (.write ^Writer writer "stop\n")
            (.flush ^Writer writer)
            (is (= 0 (process/await-exit-code process)))))))))

;; Invalid startup must terminate instead of opening project selection or an
;; error dialog, and must not publish readiness files.
(deftest headless-invalid-arguments
  (when (or (os/is-linux?) (os/is-win32?))
    (doseq [arguments [["--headless"]
                       ["--headless" "/nonexistent/game.project"]
                       ["--headless" "--unknown"]]]
      (let [directory (fs/create-temp-directory! "headless-invalid")]
        (process-util/with-child-process (child-options directory)
          HeadlessTestHelper arguments
          (let [output (slurp (process/out process))]
            (is (= 1 (process/await-exit-code process)) output)
            (is (not (string/includes? output "HEADLESS_READY")))))))))
