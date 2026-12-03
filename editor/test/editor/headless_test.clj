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
  (:require [clojure.java.io :as io]
            [clojure.string :as string]
            [clojure.test :refer [deftest is]]
            [editor.fs :as fs]
            [editor.os :as os]
            [editor.process :as process]
            [support.process-util :as process-util]
            [util.coll :as coll])
  (:import [com.defold.editor.test HeadlessTestHelper]
           [java.io BufferedReader]
           [java.lang.management ManagementFactory]))

(set! *warn-on-reflection* true)

(defn- child-process-options [directory]
  {:dir directory
   :err :stdout
   :env {"DISPLAY" ":65535"
         "WAYLAND_DISPLAY" "defold-nonexistent-headless-test-display"
         "XAUTHORITY" nil
         "DBUS_SESSION_BUS_ADDRESS" nil
         "DEFOLD_HEADLESS_TEST_DIRECTORY" (str directory)
         ;; Preserve module access needed by the editor, without inheriting any
         ;; JavaFX backend properties that could conceal a startup regression.
         "JDK_JAVA_OPTIONS" (coll/join-to-string
                              " "
                              (coll/into->
                                (.getInputArguments (ManagementFactory/getRuntimeMXBean))
                                ["-Xmx2g"]
                                (filter #(string/starts-with? % "--add-opens="))))}})

;; Verify startup without windows or OpenGL and shutdown callbacks, even when
;; inherited backend settings request a graphical display.
(deftest headless-startup-without-a-display
  (when (os/is-linux?)
    (let [directory (fs/create-temp-directory! "headless-startup")]
      (process-util/with-child-process (child-process-options directory)
        HeadlessTestHelper ["startup"]
        (let [output
              (with-open [^BufferedReader reader (io/reader (process/out process))]
                (loop [lines []]
                  (if-let [line (.readLine reader)]
                    (let [lines (conj lines line)]
                      (if (= "HEADLESS_STARTUP_VERIFIED" line)
                        (coll/join-to-string \newline lines)
                        (recur lines)))
                    (coll/join-to-string \newline lines))))]
          (is (string/includes? output "Headless editor initialized.") output)
          (is (string/includes? output "HEADLESS_STARTUP_VERIFIED") output)
          (is (.isAlive process) output)
          (.destroy process)
          (is (= 143 (process/await-exit-code process)) output)))
      (is (= "done" (slurp (io/file directory "shutdown-signal")))))))

;; Invalid options and project arguments must fail without opening the project
;; selection dialog or leaving the JavaFX thread alive.
(deftest headless-startup-rejects-invalid-arguments
  (when (os/is-linux?)
    (doseq [[command error-message]
            [["project" "Headless startup does not yet support opening a project."]
             ["options" "--unknown"]]
            :let [directory
                  (fs/create-temp-directory! "headless-invalid-arguments")]]
      (process-util/with-child-process (child-process-options directory)
        HeadlessTestHelper [command]
        (let [output (slurp (process/out process))]
          (is (= 1 (process/await-exit-code process)) output)
          (is (string/includes? output error-message) output)
          (is (not (string/includes? output "Headless editor initialized.")) output))))))

;; Guard the Linux-only scope before JavaFX or native platform libraries start.
(deftest headless-startup-rejects-unsupported-platforms
  (let [directory (fs/create-temp-directory! "headless-unsupported-platform")]
    (process-util/with-child-process (child-process-options directory)
      HeadlessTestHelper ["platform"]
      (let [output (slurp (process/out process))]
        (is (= 1 (process/await-exit-code process)) output)
        (is (string/includes? output "Headless editor startup is currently supported on Linux only.") output)))))
