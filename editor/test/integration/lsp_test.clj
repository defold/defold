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

(ns integration.lsp-test
  (:require [clojure.core.async :as a :refer [<! >!]]
            [clojure.data.json :as json]
            [clojure.string :as string]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.asset-browser :as asset-browser]
            [editor.code.data :as data]
            [editor.defold-project :as project]
            [editor.fs :as fs]
            [editor.lsp :as lsp]
            [editor.lsp.base :as lsp.base]
            [editor.lsp.jsonrpc :as lsp.jsonrpc]
            [editor.lsp.project :as lsp.project]
            [editor.lsp.server :as lsp.server]
            [editor.prefs :as prefs]
            [editor.system :as system]
            [editor.ui :as ui]
            [editor.util :as util]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [support.async-support :as async-support]
            [support.test-support :as test-support]
            [util.coll :as coll]
            [util.path :as path])
  (:import [java.io PipedInputStream PipedOutputStream]))

(set! *warn-on-reflection* true)

(defn- await-server-messages [lsp]
  (let [barriers-ch (a/chan 1)]
    (lsp
      (bound-fn enqueue-barriers [{:keys [server->server-state] :as state}]
        (a/put! barriers-ch
                (coll/into-> server->server-state []
                  (keep (fn [[_ {:keys [in out status]}]]
                          (when (not= :down status)
                            (let [response-ch (a/chan 1)
                                  processed-ch (a/chan 1)]
                              ;; These servers process requests in order. Even
                              ;; a method-not-found reply acknowledges earlier
                              ;; notifications sent by the test/project server.
                              (a/put! in {:method "$/defold/test/barrier"
                                          :response-ch response-ch})
                              (a/take! response-ch
                                       (fn acknowledge-server [_]
                                         ;; Follow earlier notifications through
                                         ;; this server's manager output queue.
                                         (a/put! out
                                                 (fn acknowledge-manager [state]
                                                   (a/close! processed-ch)
                                                   state))))
                              [status processed-ch]))))))
        state))
    (let [barriers (async-support/eventually barriers-ch)]
      (doseq [[_ processed-ch] barriers]
        (async-support/eventually processed-ch))
      ;; Initialization may enqueue didOpen after the first barrier was sent.
      (coll/some (fn [[status _]] (= :initializing status)) barriers))))

(defmacro await-lsp [lsp & forms]
  `(let [lsp# ~lsp
         run-laters# (atom [])]
     (with-redefs [ui/do-run-later (fn enqueue-run-later# [run-later-fn#]
                                     (swap! run-laters# conj run-later-fn#))]
       (let [result# (do ~@forms)]
         (loop []
           (let [initializing# (await-server-messages lsp#)
                 pending-run-laters# (first (swap-vals! run-laters# (constantly [])))]
             (run! #(%) pending-run-laters#)
             (if (or initializing# (not (coll/empty? pending-run-laters#)))
               (recur)
               result#)))))))

(defmacro with-scratch-project [project-path & forms]
  `(test-util/with-scratch-project ~project-path
     (try
       ~@forms
       (finally
         (let [lsp# (lsp/get-lsp)]
           (await-lsp lsp#
             (lsp/set-servers! lsp# #{})))))))

(defn- set-servers! [lsp new-servers]
  (await-lsp lsp
    (lsp/set-servers! lsp new-servers)))

(defn- open-view! [lsp view-node resource lines]
  (await-lsp lsp
    (lsp/open-view! lsp view-node resource lines)))

(defn- close-view! [lsp view-node]
  (await-lsp lsp
    (lsp/close-view! lsp view-node)))

(defn- edit-file! [lsp code-resource-node-id lines-or-text]
  (await-lsp lsp
    (test-util/set-code-editor-source! code-resource-node-id lines-or-text)))

(defn- rename-file! [lsp resource new-file-name]
  (await-lsp lsp
    (asset-browser/rename resource new-file-name test-util/localization)))

(defn- delete-file! [lsp resource]
  (await-lsp lsp
    (asset-browser/delete [resource])))

(defn- resource-sync! [lsp workspace]
  (await-lsp lsp
    (workspace/resource-sync! workspace)))

(defn- handler-run! [command lsp]
  (await-lsp lsp
    (test-util/handler-run command [{:name :global :env {}}] {})))

(def ^:private undo! (partial handler-run! :edit.undo))

(def ^:private redo! (partial handler-run! :edit.redo))

(defn- pull-diagnostics! [lsp & args]
  (await-lsp lsp
    (let [ret (promise)]
      (apply lsp/pull-workspace-diagnostics! lsp ret args)
      @ret)))

(defn- hover! [lsp resource cursor]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/hover! lsp resource cursor ret)
      @ret)))

(defn- signature-help! [lsp resource cursor]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/signature-help! lsp resource cursor ret)
      @ret)))

(defn- prepare-rename [lsp resource cursor]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/prepare-rename lsp resource cursor ret)
      @ret)))

(defn- rename [lsp prepared-range new-name]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/rename lsp prepared-range new-name ret)
      @ret)))

(defn- format-document [lsp resource indent-type]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/format-document! lsp resource indent-type ret)
      @ret)))

(defn- format-ranges [lsp resource cursor-ranges indent-type]
  (await-lsp lsp
    (let [ret (promise)]
      (lsp/format-ranges! lsp resource cursor-ranges indent-type ret)
      @ret)))

(defn- await-until [pred]
  (async-support/eventually
    (a/go-loop []
      (if-let [value (pred)]
        value
        (do
          (<! (a/timeout 10))
          (recur))))))

(defn- await-value= [expected f]
  (await-until
    (fn []
      (let [actual (f)]
        (when (= expected actual)
          actual)))))

(defmacro await= [expected actual-expr]
  `(let [expected# ~expected]
     (await-until
       (fn []
         (= expected# ~actual-expr)))))

(defn- make-test-server-launcher [request-handlers]
  (reify lsp.server/Launcher
    (launch [_ _]
      (let [private-out (PipedOutputStream.)
            public-in (PipedInputStream. private-out)
            private-in (PipedInputStream.)
            public-out (PipedOutputStream. private-in)
            [base-source base-sink] (lsp.base/make private-in private-out)
            notify-client! (fn notify-client! [method params]
                             (let [message (cond-> {:jsonrpc "2.0"
                                                    :method method}
                                             params
                                             (assoc :params params))]
                               (a/put! base-sink (json/write-str message))))]
        (lsp.jsonrpc/make (fn get-request-method [method]
                            (when-let [f (request-handlers method)]
                              (fn respond [params]
                                (f params notify-client!))))
                          base-source
                          base-sink)
        (reify lsp.server/Connection
          (input-stream [_] public-in)
          (output-stream [_] public-out)
          (dispose [_]
            (.close public-in)
            (.close public-out)
            (.close private-in)
            (.close private-out)))))))

(def default-handlers
  {"initialize" (fn [_ _] {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
   "textDocument/didOpen" (fn [{{:keys [uri]} :textDocument} notify!]
                            (notify! "textDocument/publishDiagnostics"
                                     {:uri uri
                                      :diagnostics [{:range {:start {:line 0 :character 0}
                                                             :end {:line 0 :character 1}}
                                                     :message "It's a bad start!"
                                                     :severity 1}]}))
   "initialized" (constantly nil)
   "shutdown" (constantly nil)
   "exit" (constantly nil)})

(def ^:private foo-json-lines ["{\"asd\": 1}"])

(deftest lua-language-server-only-trusts-bundled-plugin-test
  (let [trust-action {:title "Trust and load this plugin\n"}
        reject-action {:title "Don't load this plugin\n"}
        bundled-plugin-path (str (path/of "/defold"
                                          "shared"
                                          "lua-language-server"
                                          "plugin.lua"))
        request {:actions [trust-action reject-action]
                 :message (str "The current settings try to load the plugin at this location:"
                               bundled-plugin-path
                               "\n\nNote that malicious plugin may harm your computer\n")}
        handler #'lsp.server/lua-language-server-show-message-request-handler]
    (with-redefs [system/defold-unpack-path (constantly "/defold")]
      (is (= trust-action (handler request)))
      (is (= trust-action (handler (assoc request :actions [reject-action trust-action]))))
      (is (nil? (handler (assoc request :actions [reject-action]))))
      (is (nil? (handler (update request :message string/replace bundled-plugin-path "/tmp/plugin.lua")))))))

(deftest lsp-server-test
  (testing "Initialize + open text document -> should publish diagnostics"
    (with-scratch-project "test/resources/lsp_project"
      (let [in (a/chan 10)
            out (a/chan 10)]
        (lsp.server/make
          project
          {:languages #{"json"}
           :launcher (make-test-server-launcher default-handlers)}
          in out
          :on-publish-diagnostics #(apply vector :on-publish-diagnostics %&)
          :on-initialized #(vector :on-initialized %))
        (is (= [[:on-initialized
                 {:text-document-sync {:open-close true
                                       :change :incremental}
                  :pull-diagnostics :none
                  :goto-definition false
                  :find-references false
                  :document-symbol false
                  :hover false
                  :rename false
                  :formatting false
                  :range-formatting false}]
                [:on-publish-diagnostics
                 (test-util/resource workspace "/foo.json")
                 {:items [(assoc (data/->CursorRange (data/->Cursor 0 0) (data/->Cursor 0 1))
                            :message "It's a bad start!" :severity :error)]}]]
               (async-support/eventually
                 (a/go
                   (>! in (lsp.server/open-text-document (test-util/resource workspace "/foo.json") foo-json-lines))
                   (<! (a/timeout 10))
                   (a/close! in)
                   (<! (a/reduce conj [] out))))))))))

(deftest project-completions-test
  (with-scratch-project "test/resources/project_lsp_completion_project"
    (let [lsp (lsp/get-lsp)
          completion-result!
          (fn [proj-path line-prefix]
            (let [resource (test-util/resource workspace proj-path)
                  lines (g/node-value (project/get-resource-node project resource) :lines)
                  row (coll/first-index-where #(string/starts-with? % line-prefix) lines)]
              (assert row (str "Line prefix not found in " proj-path ": " line-prefix))
              (await-lsp lsp
                (let [ret (promise)]
                  (lsp/request-completions!
                    lsp
                    resource
                    (data/->Cursor row (count line-prefix))
                    {:trigger-kind :invoked}
                    ret)
                  @ret))))

          completion-items!
          (fn [proj-path line-prefix]
            (:items (completion-result! proj-path line-prefix)))

          completion-labels!
          (fn [proj-path line-prefix]
            (coll/into-> (completion-items! proj-path line-prefix) #{}
              (map :display-string)))

          main-urls #{"/enemy"
                      "/enemy#enemy-controller"
                      "/enemy#enemy-visual"
                      "/level/boss"
                      "/level/boss#boss-controller"
                      "/level/boss#boss-visual"
                      "/level/decoy-id"
                      "/level/decoy-id#decoy-component"
                      "/player"
                      "/player#controller"
                      "/player#player-visual"
                      "/readonly"
                      "/readonly#readonly-controller"}
          other-urls #{"/other-player"
                       "/other-player#controller"
                       "/other-player#player-visual"
                       "/spectator"
                       "/spectator#spectator-component"}
          level-urls #{"/boss"
                       "/boss#boss-controller"
                       "/boss#boss-visual"
                       "/decoy-id"
                       "/decoy-id#decoy-component"}
          player-urls (coll/into-> other-urls main-urls)
          shared-module-urls (coll/into-> level-urls player-urls)]
      (set-servers! lsp #{(lsp.project/language-server project)})

      (testing "Component ids in scripts"
        (is (false? (:complete (completion-result! "/scripts/player.script" "local hash_double = \"#"))))
        (is (= #{"controller" "player-visual"}
               (completion-labels! "/scripts/player.script" "local hash_double = \"#")))
        (is (= #{"controller" "player-visual"}
               (completion-labels! "/scripts/player.script" "local hash_single = '#")))
        (is (= ["controller" "player-visual"]
               (mapv :display-string
                     (completion-items! "/scripts/player.script" "local hash_double = \"#"))))
        (let [completion (coll/first-where
                           #(= "player-visual" (:display-string %))
                           (completion-items! "/scripts/player.script" "local hash_partial = \"#player-v"))]
          (is (= {:value "player-visual"
                  :cursor-range (data/->CursorRange (data/->Cursor 19 23) (data/->Cursor 19 31))
                  :type :plaintext}
                 (:insert completion))))
        (is (= #{"controller" "player-visual"}
               (completion-labels! "/scripts/player.script" "local hash_punctuation = \"#player."))))

      (testing "Absolute urls in scripts"
        (is (= player-urls
               (completion-labels! "/scripts/player.script" "local path_double = \"/pla")))
        (is (= player-urls
               (completion-labels! "/scripts/player.script" "local path_single = '/pla")))
        (is (= (coll/into-> (coll/sort util/natural-order player-urls) [])
               (mapv :display-string
                     (completion-items! "/scripts/player.script" "local path_double = \"/pla"))))
        (let [completion (coll/first-where
                           #(= "/player" (:display-string %))
                           (completion-items! "/scripts/player.script" "local path_double = \"/pla"))]
          (is (= {:value "/player"
                  :cursor-range (data/->CursorRange (data/->Cursor 4 21) (data/->Cursor 4 25))
                  :type :plaintext}
                 (:insert completion)))))

      (testing "Socket urls in scripts"
        (let [socket-urls (coll/into-> player-urls #{}
                            (map #(str "world:" %)))]
          (is (= socket-urls
                 (completion-labels! "/scripts/player.script" "local socket_double = \"world:/pla")))
          (is (= socket-urls
                 (completion-labels! "/scripts/player.script" "local socket_single = 'world:/pla")))
          (is (= socket-urls
                 (completion-labels! "/scripts/player.script" "local socket_empty_double = \"world:")))
          (is (= socket-urls
                 (completion-labels! "/scripts/player.script" "local socket_empty_single = 'world:")))
          (is (= (coll/into-> (coll/sort util/natural-order socket-urls) [])
                 (mapv :display-string
                       (completion-items! "/scripts/player.script" "local socket_double = \"world:/pla"))))
          (is (= (coll/into-> player-urls #{}
                   (map #(str "1-world.:" %)))
                 (completion-labels! "/scripts/player.script" "local socket_punctuation = \"1-world.:"))))
        (let [completion (coll/first-where
                           #(= "world:/player" (:display-string %))
                           (completion-items! "/scripts/player.script" "local socket_double = \"world:/pla"))]
          (is (= {:value "world:/player"
                  :cursor-range (data/->CursorRange (data/->Cursor 6 23) (data/->Cursor 6 33))
                  :type :plaintext}
                 (:insert completion))))
        (let [completion (coll/first-where
                           #(= "world:/player" (:display-string %))
                           (completion-items! "/scripts/player.script" "local socket_empty_double = \"world:"))]
          (is (= {:value "world:/player"
                  :cursor-range (data/->CursorRange (data/->Cursor 8 29) (data/->Cursor 8 35))
                  :type :plaintext}
                 (:insert completion)))))

      (testing "Direct and transitive Lua module contexts"
        (is (= player-urls
               (completion-labels! "/modules/direct.lua" "local path_double = \"/pla")))
        (is (= shared-module-urls
               (completion-labels! "/modules/shared.lua" "local path_double = \"/")))
        (is (= #{"boss-controller" "boss-visual" "controller" "enemy-controller" "enemy-visual" "player-visual"}
               (completion-labels! "/modules/shared.lua" "local hash_single = '#")))
        (is (= #{}
               (completion-labels! "/modules/unrequired.lua" "local path = \"/"))))

      (testing "Require calls"
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local require_double = require(\"/pla")))
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local require_single = require '/pla")))
        (is (= #{}
               (completion-labels! "/modules/direct.lua" "local require_double = require(\"/pla")))
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local require_global = _G.require(\"/pla")))
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local require_global_no_parens = _G.require '/pla")))
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local divide_after_string = \"5\"/")))
        (is (= #{}
               (completion-labels! "/scripts/player.script" "local escaped_quote = \"\\\"/pla"))))

      (testing "Other Lua-backed resource types"
        (is (= #{}
               (completion-labels! "/scripts/ignored.gui_script" "local path = \"/pla")))
        (is (= #{}
               (completion-labels! "/scripts/ignored.render_script" "local path = \"/pla"))))

      (testing "Stale request position"
        (doseq [cursor [(data/->Cursor 0 1000)
                        (data/->Cursor 1000 0)]]
          (let [ret (promise)]
            (lsp/request-completions!
              lsp
              (test-util/resource workspace "/scripts/player.script")
              cursor
              {:trigger-kind :trigger-character
               :trigger-character "/"}
              ret)
            (is (= {:complete false
                    :items []}
                   @ret)))))

      (testing "Live require edits"
        (let [direct-script-node-id (project/get-resource-node project "/modules/direct.lua")]
          (edit-file! lsp direct-script-node-id
                      ["local shared = require(\"modules.unrequired\")"
                       "local path_double = \"/pla\""])
          (is (= (coll/into-> level-urls main-urls)
                 (completion-labels! "/modules/shared.lua" "local path_double = \"/")))
          (is (= player-urls
                 (completion-labels! "/modules/unrequired.lua" "local path = \"/")))

          (edit-file! lsp direct-script-node-id
                      ["local shared = require(\"modules.shared\")"
                       "local path_double = \"/pla\""])
          (is (= shared-module-urls
                 (completion-labels! "/modules/shared.lua" "local path_double = \"/")))))

      (testing "Broken unrelated collection does not prevent URL completion"
        (test-util/write-file-resource! workspace "/broken.collection"
          {:name "broken"
           :collection-instances [{:id "missing"
                                   :collection "/does-not-exist.collection"}]})
        (resource-sync! lsp workspace)
        (is (= player-urls
               (completion-labels! "/scripts/player.script" "local path_double = \"/pla"))))

      (testing "Broken nested collection preserves valid sibling URL completions"
        (test-util/write-file-resource! workspace "/main/main.collection"
          {:name "main"
           :instances [{:id "exclusive"
                        :prototype "/objects/player.go"}]
           :collection-instances [{:id "missing"
                                   :collection "/does-not-exist.collection"}]})
        (resource-sync! lsp workspace)
        (let [completion-labels (completion-labels! "/scripts/player.script" "local path_double = \"/pla")]
          (is (contains? completion-labels "/exclusive"))
          (is (contains? completion-labels "/exclusive#controller")))
        (let [build-targets (g/node-value (project/get-resource-node project "/main/main.collection") :build-targets)]
          (is (g/error? build-targets))
          (is (coll/any? #(= :file-not-found (get-in % [:user-data :type]))
                         (coll/into-> [build-targets] []
                           (coll/tree-xf :causes :causes)))))))))

(g/defnode LSPViewNode
  (property diagnostics g/Any (default []))
  (property document-symbols g/Any (default []))
  (property completion-trigger-characters g/Any (default #{}))
  (property signature-help-trigger-characters g/Any (default #{})))

(defn- make-lsp-view-node! [app-view]
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (g/make-node LSPViewNode)))))

;; Verifies initialization, diagnostics, and nested UI work complete without
;; settling delays or polling assertions.
(deftest await-lsp-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          view-node (make-lsp-view-node! app-view)
          events (atom [])
          handlers (assoc default-handlers
                     "textDocument/didOpen"
                     (fn [{{:keys [uri]} :textDocument} notify!]
                       (doseq [message ["First diagnostic" "Last diagnostic"]]
                         (notify! "textDocument/publishDiagnostics"
                                  {:uri uri
                                   :diagnostics [{:range {:start {:line 0 :character 0}
                                                          :end {:line 0 :character 1}}
                                                  :message message
                                                  :severity 1}]}))))]
      (is (= :result
             (await-lsp lsp
               (lsp/open-view! lsp view-node (test-util/resource workspace "/foo.json") foo-json-lines)
               (lsp/set-servers! lsp #{{:languages #{"json"}
                                        :launcher (make-test-server-launcher handlers)}})
               :result)))
      (is (= [(assoc (data/->CursorRange (data/->Cursor 0 0) (data/->Cursor 0 1))
                :type :diagnostic :hoverable true :messages ["Last diagnostic"] :severity :error)]
             (g/node-value view-node :diagnostics)))
      (await-lsp lsp
        (ui/run-later
          (swap! events conj :outer)
          (ui/run-later
            (lsp (fn enqueue-inner-callback [state]
                   (ui/run-later (swap! events conj :inner))
                   state)))))
      (is (= [:outer :inner] @events))
      (close-view! lsp view-node))))

(deftest project-completion-trigger-characters-test
  (with-scratch-project "test/resources/project_lsp_completion_project"
    (let [lsp (lsp/get-lsp)
          view-node (make-lsp-view-node! app-view)
          resource (test-util/resource workspace "/scripts/player.script")]
      (set-servers! lsp #{(lsp.project/language-server project)})
      (open-view! lsp view-node resource (g/node-value (project/get-resource-node project resource) :lines))
      (is (await= #{"#" "/" ":"} (g/node-value view-node :completion-trigger-characters)))
      (close-view! lsp view-node))))

;; Verifies that the Lua server preference stops and restarts both servers for open files while preserving project completions.
(deftest lua-language-server-preference-test
  (with-scratch-project "test/resources/project_lsp_completion_project"
    (let [lsp (lsp/get-lsp)
          preferences (prefs/make :scopes {:global (fs/create-temp-file! "lsp-preferences" ".editor_settings")
                                           :project (fs/create-temp-file! "lsp-project-preferences" ".editor_settings")}
                                  :schemas [:default])
          events (a/chan 10)
          make-lua-server (fn [extension]
                            {:languages #{"lua"}
                             :extensions #{extension}
                             :launcher (make-test-server-launcher
                                         {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental
                                                                                   :hoverProvider true}})
                                          "initialized" (constantly nil)
                                          "textDocument/didOpen" (fn [_ _] (a/put! events [:opened extension]))
                                          "textDocument/hover" (fn [_ _] {:contents {:kind :markdown :value extension}})
                                          "shutdown" (fn [_ _] (a/put! events [:shutdown extension]) nil)
                                          "exit" (constantly nil)})})
          game-resource (test-util/resource workspace "/scripts/player.script")
          game-lines (g/node-value (project/get-resource-node project game-resource) :lines)
          editor-node (test-util/make-code-resource-node! project "/test.editor_script" "return {}")
          editor-resource (g/node-value editor-node :resource)
          game-view (make-lsp-view-node! app-view)
          editor-view (make-lsp-view-node! app-view)]
      (open-view! lsp game-view game-resource game-lines)
      (open-view! lsp editor-view editor-resource (g/node-value editor-node :lines))
      (ui/run-now
        (await-lsp lsp
          (project/update-language-servers!
            project preferences
            {:project-language-server (lsp.project/language-server project)
             :lua-language-servers #{(make-lua-server "script") (make-lua-server "editor_script")}})))

      (doseq [enabled [true false true]]
        (testing (str "Lua language servers enabled: " enabled)
          (prefs/set! preferences [:code :enable-lua-language-server] enabled)
          (ui/run-now
            (await-lsp lsp
              (project/update-language-servers! project preferences {})))
          (is (= (if enabled
                   #{[:opened "script"] [:opened "editor_script"]}
                   #{[:shutdown "script"] [:shutdown "editor_script"]})
                 (async-support/eventually
                   (a/go (set [(<! events) (<! events)])))))
          (is (= (if enabled ["script"] [])
                 (mapv (comp :value :content) (hover! lsp game-resource (data/->Cursor 0 0)))))
          (is (= (if enabled ["editor_script"] [])
                 (mapv (comp :value :content) (hover! lsp editor-resource (data/->Cursor 0 0)))))
          (is (= #{"controller" "player-visual"}
                 (await-lsp lsp
                   (let [result (promise)]
                     (lsp/request-completions!
                       lsp game-resource
                       (data/->Cursor 2 (count "local hash_double = \"#"))
                       {:trigger-kind :invoked} result)
                     (into #{} (map :display-string) (:items @result))))))))
      (close-view! lsp game-view)
      (close-view! lsp editor-view))))

(deftest start-open-order-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)]
      (testing "Start server + open resource -> should receive diagnostics"
        (let [;; set servers
              _ (set-servers! lsp #{{:languages #{"json"}
                                     :launcher (make-test-server-launcher default-handlers)}})
              ;; open view
              view-node (make-lsp-view-node! app-view)
              _ (open-view! lsp view-node (test-util/resource workspace "/foo.json") foo-json-lines)]
          (is (await= [(assoc (data/->CursorRange (data/->Cursor 0 0) (data/->Cursor 0 1))
                         :type :diagnostic :hoverable true :messages ["It's a bad start!"] :severity :error)]
                      (g/node-value view-node :diagnostics)))
          (close-view! lsp view-node)))
      (testing "Open resource + start server -> should receive diagnostics"
        (let [;; open view
              view-node (make-lsp-view-node! app-view)
              _ (open-view! lsp view-node (test-util/resource workspace "/foo.json") foo-json-lines)
              ;; set servers
              _ (set-servers! lsp #{{:languages #{"json"}
                                     :launcher (make-test-server-launcher default-handlers)}})]
          (is (await= [(assoc (data/->CursorRange (data/->Cursor 0 0) (data/->Cursor 0 1))
                         :type :diagnostic :hoverable true :messages ["It's a bad start!"] :severity :error)]
                      (g/node-value view-node :diagnostics)))
          (close-view! lsp view-node))))))

(deftest text-sync-kind-test
  (testing "Respect language server text sync kind capabilities"
    (let [change-notifications (atom #{})
          make-handlers (fn [sync-kind]
                          {"initialize" (fn [_ _] {:capabilities {:textDocumentSync sync-kind}})
                           "initialized" (constantly nil)
                           "textDocument/didOpen" (constantly nil)
                           "textDocument/didChange" (fn [v _]
                                                      (swap! change-notifications conj [sync-kind v]))
                           "shutdown" (constantly nil)
                           "exit" (constantly nil)})]
      (with-scratch-project "test/resources/lsp_project"
        (let [lsp (lsp/get-lsp)
              _ (set-servers!
                  lsp
                  #{{:languages #{"json"}
                     :launcher (make-test-server-launcher (make-handlers lsp.server/lsp-text-document-sync-kind-incremental))}
                    {:languages #{"json"}
                     :launcher (make-test-server-launcher (make-handlers lsp.server/lsp-text-document-sync-kind-full))}
                    {:languages #{"json"}
                     :launcher (make-test-server-launcher (make-handlers lsp.server/lsp-text-document-sync-kind-none))}})
              view-node (make-lsp-view-node! app-view)
              foo-resource (test-util/resource workspace "/foo.json")
              foo-node (test-util/resource-node project "/foo.json")
              lines (g/node-value foo-node :lines)
              _ (open-view! lsp view-node (test-util/resource workspace "/foo.json") lines)
              _ (edit-file!
                  lsp
                  foo-node
                  (data/splice-lines lines {data/document-start-cursor-range ["NEWTEXT"]}))]
          (is (await= #{[lsp.server/lsp-text-document-sync-kind-incremental
                         {:textDocument {:uri (lsp.server/resource-uri foo-resource)
                                         :version 1}
                          :contentChanges [{:range {:start {:line 0
                                                            :character 0}
                                                    :end {:line 0
                                                          :character 0}}
                                            :text "NEWTEXT"}]}]
                        [lsp.server/lsp-text-document-sync-kind-full
                         {:textDocument {:uri (lsp.server/resource-uri foo-resource)
                                         :version 1}
                          :contentChanges [{:text "NEWTEXT{\"asd\": 1}"}]}]}
                      @change-notifications))
          (edit-file! lsp foo-node lines)
          (close-view! lsp view-node))))))

(deftest polled-resources-test
  (testing "Modifying resources without any views should make the language servers open the document anyway"
    (with-scratch-project "test/resources/lsp_project"
      (let [server-opened-docs (atom #{})
            lsp (lsp/get-lsp)
            foo-resource (test-util/resource workspace "/foo.json")
            initial-source (slurp foo-resource)
            foo-node (test-util/resource-node project "/foo.json")
            _ (g/set-graph-value! ::the-graph ::test)
            _ (set-servers!
                lsp
                #{{:languages #{"json"}
                   :launcher (make-test-server-launcher
                               {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
                                "initialized" (constantly nil)
                                "textDocument/didOpen" (fn [{:keys [textDocument]} _]
                                                         (swap! server-opened-docs conj (:uri textDocument)))
                                "textDocument/didClose" (fn [{:keys [textDocument]} _]
                                                          (swap! server-opened-docs disj (:uri textDocument)))
                                "shutdown" (constantly nil)
                                "exit" (constantly nil)})}})

            ;; modify => dirty
            _ (edit-file! lsp foo-node "{}")
            _ (is (await= #{(lsp.server/resource-uri foo-resource)}
                          @server-opened-docs))

            ;; modify to initial => clean
            _ (edit-file! lsp foo-node initial-source)
            _ (is (await= #{} @server-opened-docs))

            ;; undo => dirty again
            _ (undo! lsp)
            _ (is (await= #{(lsp.server/resource-uri foo-resource)}
                          @server-opened-docs))

            ;; redo => clean again
            _ (redo! lsp)
            _ (is (await= #{} @server-opened-docs))]))))

(deftest open-close-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          server-opened-docs (atom #{})
          handlers {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
                    "initialized" (constantly nil)
                    "textDocument/didOpen" (fn [{:keys [textDocument]} _]
                                             (swap! server-opened-docs conj (:uri textDocument)))
                    "textDocument/didClose" (fn [{:keys [textDocument]} _]
                                              (swap! server-opened-docs disj (:uri textDocument)))
                    "shutdown" (constantly nil)
                    "exit" (constantly nil)}]
      (testing "Open view -> notify open, close view -> notify close"
        (let [_ (set-servers!
                  lsp #{{:languages #{"json"}
                         :launcher (make-test-server-launcher handlers)}})
              view-node (make-lsp-view-node! app-view)
              foo-resource (test-util/resource workspace "/foo.json")
              foo-resource-uri (lsp.server/resource-uri foo-resource)
              ;; open view
              _ (open-view! lsp view-node foo-resource foo-json-lines)
              _ (is (await= #{foo-resource-uri} @server-opened-docs))
              ;; close view
              _ (close-view! lsp view-node)
              _ (is (await= #{} @server-opened-docs))]))
      (testing "Open view -> notify open, modify lines + close view -> still open"
        (let [_ (set-servers!
                  lsp
                  #{{:languages #{"json"}
                     :launcher (make-test-server-launcher handlers)}})
              view-node (make-lsp-view-node! app-view)
              foo-resource (test-util/resource workspace "/foo.json")
              foo-resource-node (test-util/resource-node project "/foo.json")
              foo-resource-uri (lsp.server/resource-uri foo-resource)
              ;; open view
              _ (open-view! lsp view-node foo-resource foo-json-lines)
              _ (is (await= #{foo-resource-uri} @server-opened-docs))
              ;; modify lines, close view
              _ (edit-file! lsp foo-resource-node "{}")
              _ (close-view! lsp view-node)
              _ (is (await= #{foo-resource-uri} @server-opened-docs))])))))

(deftest resource-changes-test
  (testing "Modify lines -> notify open, rename file -> close + open modified"
    (with-scratch-project "test/resources/lsp_project"
      (let [lsp (lsp/get-lsp)
            server-opened-docs (atom {})
            handlers {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
                      "initialized" (constantly nil)
                      "textDocument/didOpen" (fn [{:keys [textDocument]} _]
                                               (swap! server-opened-docs assoc (:uri textDocument) (:text textDocument)))
                      "textDocument/didClose" (fn [{:keys [textDocument]} _]
                                                (swap! server-opened-docs dissoc (:uri textDocument)))
                      "shutdown" (constantly nil)
                      "exit" (constantly nil)}
            _ (set-servers!
                lsp
                #{{:languages #{"json"}
                   :launcher (make-test-server-launcher handlers)}})

            foo-resource (test-util/resource workspace "/foo.json")
            old-foo-content (slurp foo-resource)
            foo-resource-node (test-util/resource-node project "/foo.json")
            foo-resource-uri (lsp.server/resource-uri foo-resource)

            ;; modify
            _ (edit-file! lsp foo-resource-node "{}")
            _ (is (await= {foo-resource-uri "{}"} @server-opened-docs))

            ;; rename foo.json to bar.json
            _ (rename-file! lsp [foo-resource] "bar")
            bar-resource (test-util/resource workspace "/bar.json")
            bar-resource-uri (lsp.server/resource-uri bar-resource)
            _ (is (await= {bar-resource-uri "{}"} @server-opened-docs))]
        (edit-file! lsp (test-util/resource-node project "/bar.json") old-foo-content)
        (rename-file! lsp [bar-resource] "foo"))))
  (testing "Open view -> notify open, change on disk + resource sync -> notify changed"
    (with-scratch-project "test/resources/lsp_project"
      (let [lsp (lsp/get-lsp)
            change-notifications (atom [])
            server-opened-docs (atom #{})
            handlers {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
                      "initialized" (constantly nil)
                      "textDocument/didOpen" (fn [{:keys [textDocument]} _]
                                               (swap! server-opened-docs conj (:uri textDocument)))
                      "textDocument/didChange" (fn [v _]
                                                 (swap! change-notifications conj v))
                      "textDocument/didClose" (fn [{:keys [textDocument]} _]
                                                (swap! server-opened-docs disj (:uri textDocument)))
                      "shutdown" (constantly nil)
                      "exit" (constantly nil)}
            _ (set-servers!
                lsp
                #{{:languages #{"json"}
                   :launcher (make-test-server-launcher handlers)}})
            view-node (make-lsp-view-node! app-view)
            foo-resource (test-util/resource workspace "/foo.json")
            old-foo-content (slurp foo-resource)
            foo-resource-node (test-util/resource-node project "/foo.json")
            foo-resource-uri (lsp.server/resource-uri foo-resource)
            lines (g/node-value foo-resource-node :lines)
            ;; open view
            _ (open-view! lsp view-node foo-resource lines)
            _ (is (await= #{foo-resource-uri} @server-opened-docs))
            ;; modify on disk + sync
            _ (test-support/spit-until-new-mtime foo-resource "NEW_CONTENT")
            _ (resource-sync! lsp workspace)
            _ (is (await= [{:textDocument {:uri foo-resource-uri :version 1}
                            :contentChanges [{:text "NEW_CONTENT"}]}]
                          @change-notifications))]
        (test-support/spit-until-new-mtime foo-resource old-foo-content)
        (resource-sync! lsp workspace)
        (close-view! lsp view-node))))
  (testing "Modify lines -> notify open; delete file + sync -> notify closed"
    (with-scratch-project "test/resources/lsp_project"
      (let [lsp (lsp/get-lsp)
            server-opened-docs (atom #{})
            handlers {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental}})
                      "initialized" (constantly nil)
                      "textDocument/didOpen" (fn [{:keys [textDocument]} _]
                                               (swap! server-opened-docs conj (:uri textDocument)))
                      "textDocument/didClose" (fn [{:keys [textDocument]} _]
                                                (swap! server-opened-docs disj (:uri textDocument)))
                      "shutdown" (constantly nil)
                      "exit" (constantly nil)}
            _ (set-servers!
                lsp
                #{{:languages #{"json"}
                   :launcher (make-test-server-launcher handlers)}})
            foo-resource (test-util/resource workspace "/foo.json")
            old-foo-content (slurp foo-resource)
            foo-resource-node (test-util/resource-node project "/foo.json")
            foo-resource-uri (lsp.server/resource-uri foo-resource)
            ;; modify lines
            _ (edit-file! lsp foo-resource-node "{}")
            _ (is (await= #{foo-resource-uri} @server-opened-docs))
            ;; delete file
            _ (delete-file! lsp foo-resource)
            _ (is (await= #{} @server-opened-docs))]
        (test-support/spit-until-new-mtime foo-resource old-foo-content)
        (resource-sync! lsp workspace)))))

(deftest workspace-diagnostics-test
  (testing "Workspace diagnostics with different pull diagnostics kinds"
    (with-scratch-project "test/resources/lsp_project"
      (let [workspace-lint-exit-promise (promise)
            document-lint-exit-promise (promise)
            no-lint-exit-promise (promise)
            lsp (lsp/get-lsp)
            _ (set-servers!
                lsp
                #{;; full workspace lint
                  {:languages #{"json"}
                   :launcher
                   (make-test-server-launcher
                     {"initialize" (constantly {:capabilities {:diagnosticProvider {:workspaceDiagnostics true}}})
                      "workspace/diagnostic" (fn [_ _]
                                               {:items [{:uri (lsp.server/resource-uri (workspace/find-resource workspace "/foo.json"))
                                                         :kind "full"
                                                         :items [{:range {:start {:line 0 :character 0}
                                                                          :end {:line 0 :character 1}}
                                                                  :message "Workspace diagnostics error"
                                                                  :severity 1}]}]})
                      "initialized" (constantly nil)
                      "shutdown" (constantly nil)
                      "exit" (fn [_ _]
                               (deliver workspace-lint-exit-promise true))})}
                  ;; document lint
                  {:languages #{"json"}
                   :launcher
                   (make-test-server-launcher
                     {"initialize" (constantly {:capabilities {:diagnosticProvider {:workspaceDiagnostics false}}})
                      "textDocument/diagnostic" (fn [_ _]
                                                  {:kind "full"
                                                   :items [{:range {:start {:line 0 :character 1}
                                                                    :end {:line 0 :character 2}}
                                                            :message "Text document diagnostics error"
                                                            :severity 1}]})
                      "initialized" (constantly nil)
                      "shutdown" (constantly nil)
                      "exit" (fn [_ _]
                               (deliver document-lint-exit-promise true))})}
                  ;; no lint at all
                  {:languages #{"json"}
                   :launcher
                   (make-test-server-launcher
                     {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-none}})
                      "initialized" (constantly nil)
                      "shutdown" (constantly nil)
                      "exit" (fn [_ _]
                               (deliver no-lint-exit-promise true))})}})]
        (is (await= {(workspace/find-resource workspace "/foo.json")
                     (sorted-set
                       (data/map->CursorRange
                         {:from (data/->Cursor 0 0)
                          :to (data/->Cursor 0 1)
                          :message "Workspace diagnostics error"
                          :severity :error})
                       (data/map->CursorRange
                         {:from (data/->Cursor 0 1)
                          :to (data/->Cursor 0 2)
                          :message "Text document diagnostics error"
                          :severity :error}))}
                    (pull-diagnostics! lsp)))
        (set-servers! lsp #{})
        (is (true? (deref workspace-lint-exit-promise 5000 false)))
        (is (true? (deref document-lint-exit-promise 5000 false)))
        (is (true? (deref no-lint-exit-promise 5000 false))))))
  (testing "Failing server does not block workspace diagnostics"
    (with-scratch-project "test/resources/lsp_project"
      (let [working-exit-promise (promise)
            broken-exit-promise (promise)
            lsp (lsp/get-lsp)
            _ (set-servers!
                lsp
                #{;; working lint
                  {:languages #{"json"}
                   :launcher
                   (make-test-server-launcher
                     {"initialize" (constantly {:capabilities {:diagnosticProvider {:workspaceDiagnostics true}}})
                      "workspace/diagnostic" (fn [_ _]
                                               {:items [{:uri (lsp.server/resource-uri (workspace/find-resource workspace "/foo.json"))
                                                         :kind "full"
                                                         :items [{:range {:start {:line 0 :character 0}
                                                                          :end {:line 0 :character 1}}
                                                                  :message "It's a bad start!"
                                                                  :severity 1}]}]})
                      "initialized" (constantly nil)
                      "shutdown" (constantly nil)
                      "exit" (fn [_ _]
                               (deliver working-exit-promise true))})}
                  ;; broken: fails on diagnostic request
                  {:languages #{"json"}
                   :launcher
                   (make-test-server-launcher
                     {"initialize" (constantly {:capabilities {:diagnosticProvider {:workspaceDiagnostics true}}})
                      "initialized" (constantly nil)
                      "workspace/diagnostic" (fn [_ _] (throw (ex-info "This exception should be correctly handled by lsp test" {})))
                      "shutdown" (constantly nil)
                      "exit" (fn [_ _]
                               (deliver broken-exit-promise true))})}})]
        (is (await= {(workspace/find-resource workspace "/foo.json")
                     (sorted-set (data/map->CursorRange
                                   {:from (data/->Cursor 0 0)
                                    :to (data/->Cursor 0 1)
                                    :message "It's a bad start!"
                                    :severity :error}))}
                    (pull-diagnostics! lsp)))
        (set-servers! lsp #{})
        (is (true? (deref working-exit-promise 5000 false)))
        (is (true? (deref broken-exit-promise 5000 false))))))
  (testing "the LSP client only waits up to a timeout"
    (with-scratch-project "test/resources/lsp_project"
      (let [exit-promise (promise)
            diagnostic-requested (promise)
            release-diagnostic-response (promise)
            diagnostics-result (promise)
            lsp (lsp/get-lsp)
            _ (set-servers!
                lsp
                #{{:languages #{"json"}
                   :launcher (make-test-server-launcher
                               {"initialize" (constantly {:capabilities {:diagnosticProvider {:workspaceDiagnostics true}}})
                                "initialized" (constantly nil)
                                "workspace/diagnostic" (fn respond-to-diagnostics [_ _]
                                                         (deliver diagnostic-requested true)
                                                         @release-diagnostic-response
                                                         {:items [{:uri (lsp.server/resource-uri (workspace/find-resource workspace "/foo.json"))
                                                                   :kind "full"
                                                                   :items [{:range {:start {:line 0 :character 0}
                                                                                    :end {:line 0 :character 1}}
                                                                            :message "It's a bad start!"
                                                                            :severity 1}]}]})
                                "shutdown" (constantly nil)
                                "exit" (fn [_ _]
                                         (deliver exit-promise true))})}})]
        (try
          (lsp/pull-workspace-diagnostics! lsp diagnostics-result :timeout-ms 500)
          (is (true? (deref diagnostic-requested 5000 false)))
          (is (nil? (deref diagnostics-result 5000 ::no-callback)))
          (finally
            (deliver release-diagnostic-response true)))
        (set-servers! lsp #{})
        (is (true? (deref exit-promise 5000 false)))))))

(deftest hover-test
  (with-scratch-project "test/resources/lsp_project"
    (let [unmatched-promise (promise)
          matched-promise (promise)
          lsp (lsp/get-lsp)
          _ (set-servers! lsp #{;; this server should NOT be asked for hovers
                                {:languages #{"json"}
                                 :launcher (make-test-server-launcher
                                             {"initialize" (constantly {:capabilities {:hoverProvider false}})
                                              "initialized" (constantly nil)
                                              "shutdown" (constantly nil)
                                              "textDocument/hover" (fn [request _]
                                                                     (deliver unmatched-promise request))
                                              "exit" (constantly nil)})}
                                ;; this server SHOULD be asked for hovers
                                {:languages #{"json"}
                                 :launcher (make-test-server-launcher
                                             {"initialize" (constantly {:capabilities {:hoverProvider true}})
                                              "initialized" (constantly nil)
                                              "shutdown" (constantly nil)
                                              "textDocument/hover" (fn [request _]
                                                                     (deliver matched-promise request)
                                                                     {:contents {:kind :markdown :value "hover"}})
                                              "exit" (constantly nil)})}})]
      (is (await= [(data/map->CursorRange {:from (data/->Cursor 0 1)
                                           :to (data/->Cursor 0 2)
                                           :type :hover
                                           :hoverable true
                                           :content (lsp.server/->MarkupContent :markdown "hover")})]
                  (hover! lsp (test-util/resource workspace "/foo.json") (data/->Cursor 0 1))))
      (is (true? (await-until #(when (realized? matched-promise) true))))
      (is (not (realized? unmatched-promise)))
      (set-servers! lsp #{}))))

;; Verifies that signature help resolves text and offset parameter labels to
;; highlight ranges, and falls back to the first signature when the active
;; signature is out of range. Guards against text labels matching inside an
;; earlier parameter's type, like the "b" in "number", text labels before the
;; first parenthesis being skipped, short labels matching inside the function
;; name, and full labels matching a nested parameter instead of the outer one.
(deftest signature-help-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)

          text-signature
          {:label "f(a: number, b: string)"
           :documentation "Text labels."
           :parameters [{:label "a"} {:label "b"}]
           :activeParameter 1}

          offset-signature
          {:label "f(c)"
           :parameters [{:label [2 3]}]}

          haskell-signature
          {:label "putStrLn :: String -> IO ()"
           :parameters [{:label "String"}]}

          untyped-signature
          {:label "foo(o)"
           :parameters [{:label "o"}]}

          emmylua-signature
          {:label "pcall(f: sync fun(path: string) -> (), path: string): (true|false)"
           :parameters [{:label "f: sync fun(path: string) -> ()"}
                        {:label "path: string"}]
           :activeParameter 1}

          response
          {:activeSignature 5
           :activeParameter 0
           :signatures [text-signature offset-signature haskell-signature untyped-signature emmylua-signature]}

          handlers
          {"initialize" (constantly {:capabilities {:signatureHelpProvider {}}})
           "initialized" (constantly nil)
           "textDocument/signatureHelp" (constantly response)
           "shutdown" (constantly nil)
           "exit" (constantly nil)}]
      (set-servers! lsp #{{:languages #{"json"}
                           :launcher (make-test-server-launcher handlers)}})
      (is (= {:active 0
              :signatures [{:label "f(a: number, b: string)"
                            :start 13
                            :end 14
                            :doc (lsp.server/->MarkupContent :plaintext "Text labels.")
                            :parameter-doc nil}
                           {:label "f(c)"
                            :start 2
                            :end 3
                            :doc nil
                            :parameter-doc nil}
                           {:label "putStrLn :: String -> IO ()"
                            :start 12
                            :end 18
                            :doc nil
                            :parameter-doc nil}
                           {:label "foo(o)"
                            :start 4
                            :end 5
                            :doc nil
                            :parameter-doc nil}
                           {:label "pcall(f: sync fun(path: string) -> (), path: string): (true|false)"
                            :start 39
                            :end 51
                            :doc nil
                            :parameter-doc nil}]}
             (signature-help! lsp (test-util/resource workspace "/foo.json") (data/->Cursor 0 1))))
      (set-servers! lsp #{}))))

(deftest content-modified-errors-are-retried-test
  (with-scratch-project "test/resources/lsp_project"
    (let [hover-requests (atom 0)
          lsp (lsp/get-lsp)
          _ (set-servers! lsp #{{:languages #{"json"}
                                 :launcher (make-test-server-launcher
                                             {"initialize" (constantly {:capabilities {:hoverProvider true}})
                                              "initialized" (constantly nil)
                                              "shutdown" (constantly nil)
                                              "textDocument/hover" (fn [_ _]
                                                                     (if (= 1 (swap! hover-requests inc))
                                                                       (throw (ex-info "Content modified." {:jsonrpc/code -32801}))
                                                                       {:contents {:kind :markdown :value "hover"}}))
                                              "exit" (constantly nil)})}})]
      (is (await= [(data/map->CursorRange {:from (data/->Cursor 0 1)
                                           :to (data/->Cursor 0 2)
                                           :type :hover
                                           :hoverable true
                                           :content (lsp.server/->MarkupContent :markdown "hover")})]
                  (hover! lsp (test-util/resource workspace "/foo.json") (data/->Cursor 0 1))))
      (is (await= 2 @hover-requests))
      (set-servers! lsp #{}))))

;; Verifies that delayed symbol requests publish the latest results after an
;; edit and discard results for closed views.
(deftest held-document-symbols-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          foo-resource (test-util/resource workspace "/foo.json")
          foo-resource-node (test-util/resource-node project "/foo.json")
          lsp-range {:start {:line 0 :character 0} :end {:line 0 :character 1}}
          make-server (fn [symbol-requests release]
                        {:languages #{"json"}
                         :launcher (make-test-server-launcher
                                     {"initialize" (constantly {:capabilities {:textDocumentSync lsp.server/lsp-text-document-sync-kind-incremental
                                                                               :documentSymbolProvider true}})
                                      "initialized" (constantly nil)
                                      "textDocument/documentSymbol" (fn document-symbol [_ _]
                                                                      (let [n (swap! symbol-requests inc)]
                                                                        (deref release 10000 nil)
                                                                        [{:name (str "symbol-" n)
                                                                          :kind 13
                                                                          :range lsp-range
                                                                          :selectionRange lsp-range}]))
                                      "shutdown" (constantly nil)
                                      "exit" (constantly nil)})})
          symbol-names #(mapv :name (g/node-value % :document-symbols))]
      (testing "Edit while held -> latest symbols are written once the server answers"
        (let [symbol-requests (atom 0)
              release (promise)
              view-node (make-lsp-view-node! app-view)]
          (set-servers! lsp #{(make-server symbol-requests release)})
          (lsp/open-view! lsp view-node foo-resource foo-json-lines)
          (is (await= 1 @symbol-requests))
          (ui/run-now
            (test-util/set-code-editor-source! foo-resource-node "{}"))
          (lsp/await lsp)
          (is (= [] (symbol-names view-node)))
          (deliver release true)
          (is (await= ["symbol-2"] (symbol-names view-node)))
          (close-view! lsp view-node)))
      (testing "Close view while held -> late answer is dropped"
        (let [symbol-requests (atom 0)
              release (promise)
              view-node (make-lsp-view-node! app-view)]
          (set-servers! lsp #{(make-server symbol-requests release)})
          (lsp/open-view! lsp view-node foo-resource foo-json-lines)
          (is (await= 1 @symbol-requests))
          (lsp/close-view! lsp view-node)
          (lsp/await lsp)
          (await-lsp lsp (deliver release true))
          (is (= [] (symbol-names view-node))))))))

(deftest rename-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          _ (set-servers! lsp #{{:languages #{"json"}
                                 :launcher (make-test-server-launcher
                                             {"initialize" (constantly {:capabilities {:renameProvider {:prepareProvider true}}})
                                              "initialized" (constantly nil)
                                              "textDocument/prepareRename" (fn [{:keys [position]} _]
                                                                             {:range {:start position
                                                                                      :end (update position :character inc)}})
                                              "textDocument/rename" (fn [{:keys [position newName textDocument]} _]
                                                                      {:changes {(:uri textDocument) [{:range {:start position
                                                                                                               :end (update position :character inc)}
                                                                                                       :newText newName}]}})
                                              "shutdown" (constantly nil)
                                              "exit" (constantly nil)})}})
          resource (test-util/resource workspace "/foo.json")
          rename-region (await-value=
                          #code/range[[0 0] [0 1]]
                          #(prepare-rename lsp resource (data/->Cursor 0 0)))]
      (is (= #code/range[[0 0] [0 1]] rename-region))
      (is (await= {resource [[#code/range [[0 0] [0 1]] ["foo"]]]}
                  (rename lsp rename-region "foo")))
      (set-servers! lsp #{}))))

(deftest format-document-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          resource (test-util/resource workspace "/foo.json")
          requested-options (atom nil)
          make-formatting-server (fn [formatting-handler]
                                   #{{:languages #{"json"}
                                      :launcher (make-test-server-launcher
                                                  {"initialize" (constantly {:capabilities {:documentFormattingProvider true}})
                                                   "initialized" (constantly nil)
                                                   "textDocument/formatting" formatting-handler
                                                   "shutdown" (constantly nil)
                                                   "exit" (constantly nil)})}})]
      (testing "the whole-document reply is converted to an editor edit"
        (set-servers! lsp (make-formatting-server
                            (fn [{:keys [options]} _]
                              (reset! requested-options options)
                              [{:range {:start {:line 0 :character 0}
                                        :end {:line 1 :character 0}}
                                :newText "{\n  \"asd\": 1\n}\n"}])))
        (is (= {:edits [[#code/range [[0 0] [1 0]] ["{" "  \"asd\": 1" "}" ""]]]}
               (format-document lsp resource :two-spaces)))
        (testing "using the editor's indentation settings"
          (is (= {:tabSize 2 :insertSpaces true} @requested-options))
          (format-document lsp resource :tabs)
          (is (= {:tabSize 4 :insertSpaces false} @requested-options))
          (format-document lsp resource :four-spaces)
          (is (= {:tabSize 4 :insertSpaces true} @requested-options))))

      (testing "a null reply means the document is already formatted"
        (set-servers! lsp (make-formatting-server (constantly nil)))
        (is (= {:edits []} (format-document lsp resource :two-spaces))))

      (testing "a server without formatting support is not asked"
        (set-servers! lsp #{{:languages #{"json"}
                             :launcher (make-test-server-launcher
                                         {"initialize" (constantly {:capabilities {}})
                                          "initialized" (constantly nil)
                                          "shutdown" (constantly nil)
                                          "exit" (constantly nil)})}})
        (is (nil? (format-document lsp resource :two-spaces))))

      (set-servers! lsp #{}))))

(deftest format-ranges-test
  (with-scratch-project "test/resources/lsp_project"
    (let [lsp (lsp/get-lsp)
          resource (test-util/resource workspace "/foo.json")
          cursor-ranges [#code/range [[0 0] [0 10]]]
          make-formatting-server (fn [range-formatting-handler]
                                   {:languages #{"json"}
                                    :launcher (make-test-server-launcher
                                                {"initialize" (constantly {:capabilities {:documentRangeFormattingProvider true}})
                                                 "initialized" (constantly nil)
                                                 "textDocument/rangeFormatting" range-formatting-handler
                                                 "shutdown" (constantly nil)
                                                 "exit" (constantly nil)})})
          echo-server (fn [new-text]
                        (make-formatting-server
                          (fn [{:keys [range]} _]
                            [{:range range :newText new-text}])))]
      (testing "the reply is tagged with the range it answers"
        (set-servers! lsp #{(echo-server "a")})
        (is (= [{:requested-cursor-range #code/range [[0 0] [0 10]]
                 :edits [[#code/range [[0 0] [0 10]] ["a"]]]}]
               (format-ranges lsp resource cursor-ranges :two-spaces))))

      (testing "only one server's reply is used per range"
        (set-servers! lsp #{(echo-server "a") (echo-server "b")})
        (let [responses (format-ranges lsp resource cursor-ranges :two-spaces)
              {:keys [requested-cursor-range edits]} (first responses)]
          (is (= 1 (count responses)))
          (is (= #code/range [[0 0] [0 10]] requested-cursor-range))
          ;; whichever server won, its reply is used whole
          (is (contains? #{["a"] ["b"]} (second (first edits))))))

      (testing "every range is answered by the same server"
        ;; a wins the first range but fails the second one, so keeping the first
        ;; reply per range would pair a's first range with b's second one. Only
        ;; b answered both, and its replies are the coherent ones.
        (let [multiple-cursor-ranges [#code/range [[0 0] [0 10]]
                                      #code/range [[1 0] [1 10]]]
              a-answered-first-range (promise)
              first-range? (fn [range] (zero? (long (get-in range [:start :line]))))]
          (set-servers! lsp #{(make-formatting-server
                                (fn [{:keys [range]} _]
                                  (if (first-range? range)
                                    [{:range range :newText "a"}]
                                    ;; Requests are answered in order, so the
                                    ;; first range is on its way by now
                                    (do (deliver a-answered-first-range true)
                                        (throw (ex-info "cannot format range" {}))))))
                              (make-formatting-server
                                (fn [{:keys [range]} _]
                                  (when (first-range? range)
                                    ;; Let a answer the first range first, or
                                    ;; there is no mixed reply to rule out.
                                    ;; Time out rather than hang the suite.
                                    (deref a-answered-first-range 5000 nil))
                                  [{:range range :newText "b"}]))})
          (let [responses (format-ranges lsp resource multiple-cursor-ranges :two-spaces)]
            ;; Responses can arrive out of request order.
            (is (= (frequencies multiple-cursor-ranges)
                   (frequencies (mapv :requested-cursor-range responses))))
            (is (= [["b"] ["b"]] (mapv #(-> % :edits first second) responses))))))

      (set-servers! lsp #{}))))
