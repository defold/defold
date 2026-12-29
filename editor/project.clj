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

(defn- pathname
  ^String [^java.io.File file]
  (.replace (.getPath file) \\ \/))

(defn- local-maven-repository-directory
  ^java.io.File []
  (let [project-directory
        (.getParentFile (.getCanonicalFile (java.io.File. ^String *file*)))

        local-maven-repository-directory
        (.getCanonicalFile (java.io.File. project-directory ".m2/repository"))]
    (when-not (or (.isDirectory local-maven-repository-directory) (.mkdirs local-maven-repository-directory))
      (throw (ex-info (format "Unable to create local Maven repository directory '%s'." local-maven-repository-directory)
                      {:local-maven-repository-directory (str local-maven-repository-directory)})))
    local-maven-repository-directory))

(defn- local-maven-jar-file
  ^java.io.File [^String relative-jar-path]
  (java.io.File. (local-maven-repository-directory) relative-jar-path))

#_{:clj-kondo/ignore [:defold/prefer-util-coll]}
(defproject defold-editor "2.0.0-SNAPSHOT"
  :description      "Defold game editor"
  :url              "https://www.defold.com/learn/"

  :local-repo       ~(pathname (local-maven-repository-directory))

  :plugins          [[dev.weavejester/lein-cljfmt "0.16.4"]
                     [lein-protobuf-minimal-mg "0.4.5" :hooks false]
                     [codox "0.9.3"]]

  :cljfmt           {:load-config-file? true}

  :dependencies     [[org.clojure/clojure                         "1.12.0"]
                     [org.clojure/core.cache                      "0.7.1"]
                     [org.clojure/core.async                      "1.5.648"]
                     [org.clojure/tools.cli                       "0.3.5"]
                     [org.clojure/tools.macro                     "0.1.5"]
                     [org.clojure/tools.namespace                 "1.2.0"]
                     [org.clojure/data.int-map                    "1.3.0"]
                     [org.clojure/data.json                       "2.5.0"]
                     [com.cognitect/transit-clj                   "0.8.285"]
                     [prismatic/schema                            "1.1.9"]
                     [prismatic/plumbing                          "0.5.2"]
                     [ch.qos.logback/logback-classic              "1.2.1"]
                     [org.slf4j/jul-to-slf4j                      "1.7.22"]
                     [commons-io/commons-io                       "2.4"]
                     [commons-codec/commons-codec                 "1.10"]
                     [org.projectodd.shimdandy/shimdandy-api      "1.2.0"]
                     [org.projectodd.shimdandy/shimdandy-impl     "1.2.0"]
                     [javax.vecmath/vecmath                       "1.5.2"]
                     [org.codehaus.jackson/jackson-core-asl       "1.9.13"]
                     [org.codehaus.jackson/jackson-mapper-asl     "1.9.13"]
                     [org.eclipse.jgit/org.eclipse.jgit           "7.6.0.202603022253-r"]
                     [org.apache.commons/commons-compress         "1.18"]

                     ;; Bob supplies JNA core.
                     [net.java.dev.jna/jna-platform               "5.13.0"
                      :exclusions [net.java.dev.jna/jna]]

                     [com.defold.lib/bob                          "1.0"]
                     [com.defold.lib/dmengine                     "1.0"]
                     [com.defold.lib/icu4j                        "1.0"]

                     [metosin/reitit-core "0.8.0-alpha1"]

                     [org.commonmark/commonmark "0.25.1"]
                     [org.commonmark/commonmark-ext-autolink "0.25.1"]
                     [org.commonmark/commonmark-ext-gfm-tables "0.25.1"]
                     [org.commonmark/commonmark-ext-yaml-front-matter "0.25.1"]
                     [org.commonmark/commonmark-ext-heading-anchor "0.25.1"]
                     [org.jsoup/jsoup "1.11.3"]

                     [org.luaj/luaj-jse "3.0.1"]

                     [com.github.ben-manes.caffeine/caffeine "3.1.2"]

                     [cljfx "2.0.371"
                      :exclusions [org.clojure/clojure
                                   org.openjfx/javafx-base
                                   org.openjfx/javafx-graphics
                                   org.openjfx/javafx-controls
                                   org.openjfx/javafx-media
                                   org.openjfx/javafx-web]]

                     ;; The GlueGen runtime does not use ANTLR 2.
                     [org.jogamp.gluegen/gluegen-rt "2.6.0"
                      :exclusions [antlr/antlr]]
                     [org.jogamp.gluegen/gluegen-rt "2.6.0" :classifier "natives-linux-amd64"
                      :exclusions [antlr/antlr]]
                     [org.jogamp.gluegen/gluegen-rt "2.6.0" :classifier "natives-macosx-universal"
                      :exclusions [antlr/antlr]]
                     [org.jogamp.gluegen/gluegen-rt "2.6.0" :classifier "natives-windows-amd64"
                      :exclusions [antlr/antlr]]
                     [org.jogamp.jogl/jogl-all      "2.6.0"]
                     [org.jogamp.jogl/jogl-all      "2.6.0" :classifier "natives-linux-amd64"]
                     [org.jogamp.jogl/jogl-all      "2.6.0" :classifier "natives-macosx-universal"]
                     [org.jogamp.jogl/jogl-all      "2.6.0" :classifier "natives-windows-amd64"]

                     [org.snakeyaml/snakeyaml-engine "1.0"]

                     [net.objecthunter/exp4j "0.4.8"]]

  ;; ci/cache_key.py reads this :version. If keys or the map structure change,
  ;; check and update that script as needed.
  :icu4j {:version "77.1"}

  :source-paths      ["src/clj"]

  :test-paths        ["test"]

  :java-source-paths ["src/java" "src/antlr" "src/common"]

  :resource-paths    ["resources" "generated-resources"]

  :proto-paths       ["../engine/ddf/src"
                      "../engine/engine/proto"
                      "../engine/gameobject/proto"
                      "../engine/gamesys/proto"
                      "../engine/graphics/proto"
                      "../engine/input/proto"
                      "../engine/particle/proto/particle"
                      "../engine/render/proto"
                      "../engine/resource/proto"
                      "../engine/rig/proto"
                      "../engine/script/src"]

  :protobuf-includes ["../engine/gameobject/proto"
                      "../engine/rig/proto"
                      "../engine/gamesys/proto"
                      "../engine/graphics/proto"
                      "../engine/ddf/src"
                      "../engine/script/src"
                      ~(str (System/getenv "DYNAMO_HOME") "/ext/include")]

  :protobuf-exclude  ["../engine/ddf/src/test"]

  :sass              {:src "styling/stylesheets/"
                      :output-directory "resources/"
                      :source-maps false}

  :aliases           {"benchmark" ["with-profile" "+test" "trampoline" "run" "-m" "benchmark.graph-benchmark"]
                      "preflight" ["with-profile" "+preflight,+dev,+test" "preflight"]
                      "prerelease" ["do" "clean," "protobuf," "sass" "once," "javac," "with-profile" "dev,sidecar,release" "run" "-m" "aot"]
                      ;; Requires init, with no tests run afterwards.
                      "prerelease-prepared" ["with-profile" "dev,sidecar,release" "run" "-m" "aot"]}

  ;; used by `pack` task
  :packing           {:pack-path "resources/_unpack"
                      ;; ci/cache_key.py reads this :version. If keys or the map
                      ;; structure change, check and update that script as
                      ;; needed.
                      :lua-language-server {:version "3.19.1"
                                            :sha256 {"arm64-macos" "0bc077f4447f076b4c92c14e9fd303f5b569eda2ec74b4dca2b55f75fae2e90c"
                                                     "x86_64-macos" "eb373c159cbe556711d7cd316315de2dce969bfd54b31edb7eb9cab2937f2cca"
                                                     "arm64-linux" "abd2572e8fc929dc838a81ffb8473c5bce0bf39bfe8edb4b120b3b623176ce83"
                                                     "x86_64-linux" "e9235d2d72ef55bc41cf8c99cda2ed64777682024b4bb81f5dea425060c5cbb8"
                                                     "x86_64-win32" "fdb9a59108cf62517813c97fa5549b0e16d1ef0688306bac728b08434db7e4cd"}}}

  :codox             {:sources                   ["src/clj"]
                      :output-dir                "target/doc/api"
                      :exclude                   [internal]
                      :src-dir-uri               "http://github.com/relevance/defold/blob/clojure-sceneed"
                      :src-linenum-anchor-prefix "L"
                      :defaults                  {:doc/format :markdown}}

  :jvm-opts          ["-Djna.nosys=true"
                      "-Djava.net.preferIPv4Stack=true"
                      "-Ddefold.library.connectTimeoutMillis=10000"
                      "-Ddefold.library.hostProbeTimeoutMillis=10000"
                      "-Dfile.encoding=UTF-8"
                      ;; hide warnings about illegal reflective access by jogl
                      "--add-opens=java.base/java.lang=ALL-UNNAMED"
                      "--add-opens=java.desktop/sun.awt=ALL-UNNAMED"
                      "--add-opens=java.desktop/sun.java2d.opengl=ALL-UNNAMED"
                      ;; used in lsp.clj (java.lang.String
                      ;; sun.nio.fs.Globs.toUnixRegexPattern)
                      "--add-opens=java.base/sun.nio.fs=ALL-UNNAMED"
                      ;; hide warnings about illegal reflective access by
                      ;; clojure
                      "--add-opens=java.xml/com.sun.org.apache.xerces.internal.jaxp=ALL-UNNAMED"
                      ;; used in editor.scene$read_to_buffered_image
                      "--add-opens=java.desktop/sun.awt.image=ALL-UNNAMED"
                      "--enable-native-access=ALL-UNNAMED"
                      "--sun-misc-unsafe-memory-access=allow"
                      ;; "-XX:MaxJavaStackTraceDepth=1073741823"
                      "-XX:+UseCompactObjectHeaders"]

  :main ^:skip-aot   com.defold.editor.Main

  ;; Keep Java test helpers out of editor artifacts.
  :jar-exclusions [#"^com/defold/editor/test/"]

  :uberjar-exclusions [#"^natives/"]

  :javac-options ["-Xlint:unchecked" "-Xlint:deprecation"]

  ;; Skip native extensions tests:
  ;; lein test :no-native-extensions
  ;;
  ;; Skip tests that need the engine SDK to be archived on S3:
  ;; lein test :no-archived-engine
  ;;
  ;; Skip specific tests or test namespaces:
  ;; lein test :skip integration.lsp-test \
  ;;   integration.library-test/fetch-libraries
  :test-selectors {:no-native-extensions (complement :native-extensions)
                   :no-archived-engine (complement :archived-engine)
                   :skip [(fn include-test-namespace? [test-ns-symbol & symbol-args]
                            ;; Returning false from this first predicate allows
                            ;; the test runner to completely skip loading a
                            ;; particular test namespace.
                            (not-any? #(= test-ns-symbol %) symbol-args))
                          (fn include-test-var? [test-var-metadata & symbol-args]
                            ;; We've already skipped over entire namespaces by
                            ;; this point, so all that remains is to skip any
                            ;; specific tests that match the listed symbol args.
                            (let [test-ns-name
                                  (-> test-var-metadata :ns ns-name name)

                                  test-name (-> test-var-metadata :name name)

                                  test-var-symbol
                                  (symbol test-ns-name test-name)]
                              (not-any? #(= test-var-symbol %) symbol-args)))]}

  :prep-tasks [["with-profile" "antlr" "run" "-m" "org.antlr.v4.Tool"
                "LSPSnippet.g4"
                "-o" "src/antlr/com/defold/editor"
                "-package" "com.defold.editor"
                "-no-listener"
                "-no-visitor"]
               "javac"
               "compile"]

  :clean-targets ^{:protect false} [:target-path "src/antlr"]

  :profiles          {:test    {:injections [(com.defold.libs.ResourceUnpacker/unpackResources)
                                             ;; Keep JavaFX alive between tests
                                             ;; regardless of which namespace
                                             ;; starts it.
                                             (javafx.application.Platform/setImplicitExit false)]
                                :resource-paths ["test/resources"]
                                :jvm-opts ["-Ddefold.tests=true"
                                           "-Ddefold.cache.libraries=true"]}
                      :preflight {:dependencies [[jonase/kibit "0.1.6" :exclusions [org.clojure/clojure]]
                                                 [cljfmt-mg "0.6.4" :exclusions [org.clojure/clojure]]]}
                      :lint {:prep-tasks ^:replace []
                             :source-paths ^:replace ["src/lint"]
                             :java-source-paths ^:replace []
                             :resource-paths ^:replace []
                             :jvm-opts ^:replace []
                             :dependencies ^:replace [[org.clojure/clojure "1.12.0"]
                                                      [dev.weavejester/cljfmt "0.16.4"]]}
                      :sidecar {:source-paths ["sidecar"]}
                      :docs {:source-paths ["src/docs"]
                             ;; Docs are generated by the engine build scripts
                             ;; at a point BEFORE the bob is even built, so we
                             ;; need a separate "project" without bob dependency
                             ;; to generate docs
                             :java-source-paths ^:replace ["src/antlr" "src/common"]
                             :dependencies ^:replace [[org.clojure/clojure "1.12.0"]
                                                      [commons-io/commons-io "2.4"]
                                                      [prismatic/schema "1.1.9"]
                                                      [org.luaj/luaj-jse "3.0.1"]
                                                      [com.github.ben-manes.caffeine/caffeine "3.1.2"]
                                                      ;; editor.code.data
                                                      ;; reaches util.diff,
                                                      ;; which needs jgit
                                                      [org.eclipse.jgit/org.eclipse.jgit "7.6.0.202603022253-r"]
                                                      ;; normally, we get this
                                                      ;; from bob,
                                                      ;; but docs are built
                                                      ;; before bob
                                                      [org.antlr/antlr4-runtime "4.9.1"]]}
                      :antlr {:prep-tasks ^:replace []
                              :java-source-paths ^:replace []
                              :dependencies ^:replace [[org.clojure/clojure "1.12.0"]
                                                       [org.antlr/antlr4 "4.9.1"]]}
                      ;; Scan sources without compiling the editor.
                      :ns-batch-builder {:prep-tasks ^:replace []}
                      :zip-parallel {:prep-tasks ^:replace []
                                     :source-paths ^:replace ["src/zip_parallel"]
                                     :java-source-paths ^:replace []
                                     :resource-paths ^:replace []
                                     :dependencies ^:replace [[org.clojure/clojure "1.12.0"]
                                                              [commons-io/commons-io "2.4"]
                                                              [org.apache.commons/commons-compress "1.18"]]}
                      :uberjar {:prep-tasks  ^:replace []
                                :aot          :all
                                :auto-clean   false
                                :omit-source  true}
                      :local-repl {:injections [(require 'dev) (future ((requiring-resolve 'editor/-main)))]
                                   :jvm-opts ["-Ddefold.nrepl=false"]}
                      :vscode {:plugins [[nrepl "0.6.0"]]}
                      :cider {:plugins [[cider/cider-nrepl "0.24.0"]
                                        ;;[refactor-nrepl "2.4.0"] ;; -- this does not seem to work well together with cider-nrepl 0.24.0 so it might be better to just skip.
                                        [com.billpiel/sayid "0.0.18"]]}
                      :release {:jvm-opts ["-Ddefold.build=release" "-Dclojure.spec.compile-asserts=false"]}
                      :headless {:jvm-opts ["-Dtestfx.robot=glass" "-Dglass.platform=headless" "-Dprism.order=sw"]}
                      :smoke-test {:jvm-opts ["-Ddefold.smoke.log=true"]}
                      :cache-libraries {:jvm-opts ["-Ddefold.cache.libraries=true"]}
                      :portal {:source-paths ["src/portal"]
                               :dependencies [[djblue/portal "0.60.2"]]}
                      :reveal {:source-paths ["src/reveal"]
                               :jvm-opts ["-Djol.magicFieldOffset=true" "-XX:+EnableDynamicAgentLoading"]
                               :injections [(require 'editor.reveal)]
                               :dependencies [[vlaaad/reveal "1.3.312"]
                                              [org.openjfx/javafx-web "27"]]
                               :repl-options {:nrepl-middleware [vlaaad.reveal.nrepl/middleware]}}
                      :metrics {:jvm-opts ["-Ddefold.metrics=true"]}
                      :jamm {:dependencies [[com.github.jbellis/jamm "0.4.0"]]
                             :jvm-opts [~(str "-javaagent:" (pathname (local-maven-jar-file "com/github/jbellis/jamm/0.4.0/jamm-0.4.0.jar")))
                                        "-Ddefold.jamm=true"
                                        "--add-opens=java.base/java.util=ALL-UNNAMED"
                                        "--add-opens=java.base/java.util.function=ALL-UNNAMED"
                                        "--add-opens=java.base/java.util.regex=ALL-UNNAMED"
                                        "--add-opens=java.base/sun.nio.ch=ALL-UNNAMED"
                                        "--add-opens=java.net.http/jdk.internal.net.http=ALL-UNNAMED"
                                        "--add-opens=java.net.http/jdk.internal.net.http.common=ALL-UNNAMED"]}
                      :strict-ec-scopes {:jvm-opts ["-Ddefold.graph.strict-evaluation-context-scopes=log-once"]}
                      :strict-pb-map-keys {:jvm-opts ["-Ddefold.protobuf.strict.enable=true"]}
                      :no-asserts {:global-vars {*assert* false}}
                      :no-decorated-exceptions {:jvm-opts ["-Ddefold.exception.decorate.disable=true"]}
                      :no-schemas {:jvm-opts ["-Ddefold.schema.check.disable=true"]}
                      :no-spec-asserts {:jvm-opts ["-Dclojure.spec.compile-asserts=false"]}
                      :performance [:no-decorated-exceptions :no-schemas :no-spec-asserts]
                      :16gb {:jvm-opts ["-Xmx16g"]}
                      ;; JavaFX POMs select natives for the build host. Exclude
                      ;; other platforms while packaging with a target profile.
                      :x86_64-linux {:exclusions [[org.openjfx/* :classifier "win"]
                                                  [org.openjfx/* :classifier "mac"]
                                                  [org.openjfx/* :classifier "mac-aarch64"]]
                                     :dependencies [[org.openjfx/javafx-base "27" :classifier "linux"]
                                                    [org.openjfx/javafx-controls "27" :classifier "linux" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-graphics "27" :classifier "linux" :exclusions [org.openjfx/javafx-base]]
                                                    [org.openjfx/javafx-media "27" :classifier "linux" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-fxml "27" :classifier "linux" :exclusions [org.openjfx/javafx-controls]]
                                                    [org.openjfx/javafx-swing "27" :classifier "linux" :exclusions [org.openjfx/javafx-graphics]]]
                                     :uberjar-exclusions [#"^_unpack/(?!$|shared/|_defold(?:/|$)|x86_64-linux/).*"
                                                          #"^lib/(?!x86_64-linux/)(?:x86_64|arm64)-(?:linux|macos|win32)/"
                                                          #"^libexec/(?!$)(?!.*/$)(?!x86_64-linux/|bundletool-all\.jar$|arm64-android/libvkquality\.so$|armv7-android/libvkquality\.so$|x86_64-android/libvkquality\.so$)(?![^/]+/.*dmengine).*"
                                                          #"^[^/]+\.(?:dll|dylib)$"]
                                     :uberjar-name "editor-x86_64-linux-standalone.jar"}
                      :x86_64-win32 {:exclusions [[org.openjfx/* :classifier "linux"]
                                                  [org.openjfx/* :classifier "mac"]
                                                  [org.openjfx/* :classifier "mac-aarch64"]]
                                     :dependencies [[org.openjfx/javafx-base "27" :classifier "win"]
                                                    [org.openjfx/javafx-controls "27" :classifier "win" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-graphics "27" :classifier "win" :exclusions [org.openjfx/javafx-base]]
                                                    [org.openjfx/javafx-media "27" :classifier "win" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-fxml "27" :classifier "win" :exclusions [org.openjfx/javafx-controls]]
                                                    [org.openjfx/javafx-swing "27" :classifier "win" :exclusions [org.openjfx/javafx-graphics]]]
                                     :uberjar-exclusions [#"^_unpack/(?!$|shared/|_defold(?:/|$)|x86_64-win32/).*"
                                                          #"^lib/(?!x86_64-win32/)(?:x86_64|arm64)-(?:linux|macos|win32)/"
                                                          #"^libexec/(?!$)(?!.*/$)(?!x86_64-win32/|bundletool-all\.jar$|arm64-android/libvkquality\.so$|armv7-android/libvkquality\.so$|x86_64-android/libvkquality\.so$)(?![^/]+/.*dmengine).*"
                                                          #"^[^/]+\.(?:so|dylib)$"]
                                     :uberjar-name "editor-x86_64-win32-standalone.jar"}
                      :x86_64-macos {:exclusions [[org.openjfx/* :classifier "linux"]
                                                  [org.openjfx/* :classifier "win"]
                                                  [org.openjfx/* :classifier "mac-aarch64"]]
                                     :dependencies [[org.openjfx/javafx-base "27" :classifier "mac"]
                                                    [org.openjfx/javafx-controls "27" :classifier "mac" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-graphics "27" :classifier "mac" :exclusions [org.openjfx/javafx-base]]
                                                    [org.openjfx/javafx-media "27" :classifier "mac" :exclusions [org.openjfx/javafx-graphics]]
                                                    [org.openjfx/javafx-fxml "27" :classifier "mac" :exclusions [org.openjfx/javafx-controls]]
                                                    [org.openjfx/javafx-swing "27" :classifier "mac" :exclusions [org.openjfx/javafx-graphics]]]
                                     :uberjar-exclusions [#"^_unpack/(?!$|shared/|_defold(?:/|$)|x86_64-macos/).*"
                                                          #"^lib/(?!x86_64-macos/)(?:x86_64|arm64)-(?:linux|macos|win32)/"
                                                          #"^libexec/(?!$)(?!.*/$)(?!x86_64-macos/|bundletool-all\.jar$|arm64-android/libvkquality\.so$|armv7-android/libvkquality\.so$|x86_64-android/libvkquality\.so$)(?![^/]+/.*dmengine).*"
                                                          #"^[^/]+\.(?:so|dll)$"]
                                     :uberjar-name "editor-x86_64-macos-standalone.jar"}
                      :arm64-macos {:exclusions [[org.openjfx/* :classifier "linux"]
                                                 [org.openjfx/* :classifier "win"]
                                                 [org.openjfx/* :classifier "mac"]]
                                    :dependencies [[org.openjfx/javafx-base "27" :classifier "mac-aarch64"]
                                                   [org.openjfx/javafx-controls "27" :classifier "mac-aarch64" :exclusions [org.openjfx/javafx-graphics]]
                                                   [org.openjfx/javafx-graphics "27" :classifier "mac-aarch64" :exclusions [org.openjfx/javafx-base]]
                                                   [org.openjfx/javafx-media "27" :classifier "mac-aarch64" :exclusions [org.openjfx/javafx-graphics]]
                                                   [org.openjfx/javafx-fxml "27" :classifier "mac-aarch64" :exclusions [org.openjfx/javafx-controls]]
                                                   [org.openjfx/javafx-swing "27" :classifier "mac-aarch64" :exclusions [org.openjfx/javafx-graphics]]]
                                    :uberjar-exclusions [#"^_unpack/(?!$|shared/|_defold(?:/|$)|arm64-macos/).*"
                                                         #"^lib/(?!arm64-macos/)(?:x86_64|arm64)-(?:linux|macos|win32)/"
                                                         #"^libexec/(?!$)(?!.*/$)(?!arm64-macos/|bundletool-all\.jar$|arm64-android/libvkquality\.so$|armv7-android/libvkquality\.so$|x86_64-android/libvkquality\.so$)(?![^/]+/.*dmengine).*"
                                                         #"^[^/]+\.(?:so|dll)$"]
                                    :uberjar-name "editor-arm64-macos-standalone.jar"}
                      :dev     {:dependencies      [;; generic javafx dep picks up natives for the current platform
                                                    [org.openjfx/javafx-base "27"]
                                                    [org.openjfx/javafx-controls "27"]
                                                    [org.openjfx/javafx-graphics "27"]
                                                    [org.openjfx/javafx-media "27"]
                                                    [org.openjfx/javafx-fxml "27"]
                                                    [org.openjfx/javafx-swing "27"]
                                                    [nrepl/nrepl "1.7.0"]
                                                    [cider/cider-nrepl "0.62.2"]
                                                    [com.clojure-goes-fast/clj-async-profiler "2.0.0-beta1"]
                                                    [criterium "0.4.3"]
                                                    [lambdaisland/deep-diff2 "2.10.211"]
                                                    [io.github.cljfx/dev "1.10.6.42"]
                                                    [io.github.cljfx/plorer "1.32" :exclusions [org.openjfx/javafx-controls org.openjfx/javafx-graphics]]
                                                    [org.clojure/test.check "1.1.1"]
                                                    [org.clojure/tools.trace "0.7.9"]]
                                :source-paths      ["src/dev"]
                                :java-source-paths ["test/java"]
                                :repl-options      {:init-ns user}
                                :proto-paths       ["test/proto"]
                                :resource-paths    ["test/resources"]
                                :jvm-opts          ["-Ddefold.extension.lua-preprocessor.url=https://github.com/defold/extension-lua-preprocessor/archive/refs/tags/1.2.0.zip"
                                                    "-Ddefold.extension.rive.url=https://github.com/defold/extension-rive/archive/refs/tags/13.2.4.zip"
                                                    "-Ddefold.extension.simpledata.url=https://github.com/defold/extension-simpledata/archive/refs/tags/v1.3.0.zip"
                                                    "-Ddefold.extension.spine.url=https://github.com/defold/extension-spine/archive/refs/tags/4.10.3.zip"
                                                    "-Ddefold.extension.teal.url=https://github.com/defold/extension-teal/archive/refs/tags/v1.6.zip"
                                                    "-Ddefold.extension.texturepacker.url=https://github.com/defold/extension-texturepacker/archive/refs/tags/2.9.0.zip"
                                                    "-Ddefold.unpack.path=tmp/unpack"
                                                    "-Ddefold.nrepl=true"
                                                    "-Ddefold.log.dir="
                                                    "-Ddefold.dev=true"
                                                    "-Djavafx.cachedir=.openjfx/cache"
                                                    ;"-Djogl.verbose=true"
                                                    ;"-Djogl.debug=true"
                                                    "-Djogl.debug.DebugGL" ; TraceGL is also useful
                                                    "-Djogl.windows.cpu_affinity_mode=0"
                                                    "-Djogl.texture.notexrect=true"
                                                    "-Dprism.maxvram=1G"
                                                    "-XX:MaxRAMPercentage=75"
                                                    ;"-XX:+UnlockCommercialFeatures"
                                                    ;"-XX:+FlightRecorder"
                                                    "-XX:-OmitStackTraceInFastThrow"
                                                    "-Dclojure.spec.check-asserts=true"

                                                    ;; Flags for async-profiler.
                                                    ;; From https://github.com/clojure-goes-fast/clj-async-profiler/blob/master/README.md
                                                    "-Djdk.attach.allowAttachSelf"   ; Required for attach to running process.
                                                    "-XX:+UnlockDiagnosticVMOptions" ; Required for DebugNonSafepoints.
                                                    "-XX:+DebugNonSafepoints"]}})    ; Without this, there is a high chance that simple inlined methods will not appear in the profile.
