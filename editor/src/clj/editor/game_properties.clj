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

(ns editor.game-properties
  (:require [dynamo.graph :as g]
            [editor.code.data :as data]
            [editor.code.lang.ini :as ini]
            [editor.code.resource :as r]
            [editor.localization :as localization]
            [editor.resource :as resource]
            [editor.settings-core :as settings-core]
            [editor.workspace :as workspace]
            [util.coll :as coll])
  (:import [java.io BufferedReader]))

(g/defnode GameProperties
  (inherits r/CodeEditorResourceNode)
  (output proj-path+meta-info g/Any :cached
          (g/fnk [^:unsafe _evaluation-context _node-id resource lines]
            ;; Safe because the evaluation context is only used to resolve
            ;; stable proj-paths for resource defaults.
            (try
              (with-open [rdr (BufferedReader. (data/lines-reader lines))]
                (coll/pair (resource/proj-path resource)
                           (update (settings-core/load-meta-properties rdr)
                                   :settings
                                   settings-core/resolve-resource-settings
                                   :default
                                   #(workspace/resolve-resource @(:basis-ref _evaluation-context) resource %))))
              (catch Exception e
                (g/->error _node-id :meta-info :fatal resource (.getMessage e) (ex-data e)))))))

(defn- connect-fn [project self _resource]
  ;; A .project file needs the implicitly referenced .properties paths to
  ;; determine load order. Reading :proj-path+meta-info would materialize each
  ;; node and omit its proj-path if parsing failed. Instead, we establish a
  ;; connection to a separate non-materializing output that supplies the
  ;; resource and lets the project filter out defective nodes.
  [(g/connect self :valid-node-id+type+resource project :game-properties-node-id+type+resources)
   (g/connect self :proj-path+meta-info project :proj-path+meta-info-pairs)])

(defn register-resource-types [workspace]
  (r/register-code-resource-type
    workspace
    :ext "properties"
    :node-type GameProperties
    :connect-fn connect-fn
    :label (localization/message "resource.type.properties")
    :icon "icons/32/Icons_05-Project-info.png"
    :language "ini"
    :view-types [:code :default]
    :view-opts {:code {:grammar ini/grammar}}))
