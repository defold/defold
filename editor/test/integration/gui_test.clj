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

(ns integration.gui-test
  (:require [clojure.java.io :as io]
            [clojure.string :as str]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.attachment :as attachment]
            [editor.buffers :as buffers]
            [editor.build :as build]
            [editor.colors :as colors]
            [editor.defold-project :as project]
            [editor.editor-extensions.graph :as ext-graph]
            [editor.editor-extensions.runtime :as rt]
            [editor.gl :as gl]
            [editor.gl.pass :as pass]
            [editor.gl.shader :as shader]
            [editor.gl.texture :as texture]
            [editor.gl.vertex2 :as vtx2]
            [editor.graph-util :as gu]
            [editor.gui :as gui]
            [editor.handler :as handler]
            [editor.localization :as localization]
            [editor.math :as math]
            [editor.outline :as outline]
            [editor.properties :as properties]
            [editor.protobuf :as protobuf]
            [editor.resource :as resource]
            [editor.types]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [internal.graph :as ig]
            [internal.graph.types :as gt]
            [internal.node :as in]
            [support.gl-support :as gl-support]
            [support.test-support :as test-support]
            [util.coll :as coll :refer [pair]]
            [util.fn :as fn]
            [util.murmur :as murmur])
  (:import [com.dynamo.gamesys.proto Gui$NodeDesc]
           [com.jogamp.opengl GL3]
           [java.io StringReader]
           [javax.vecmath Matrix4d Vector3d]))

(when (gl/supported?)

  ;; Verifies non-text GUI rendering samples the actual texture even when the
  ;; sampler is named font_effects. A nonzero texture unit exposes binding
  ;; errors that the default sampler value of zero would otherwise hide.
  (deftest render-tris-preserves-custom-texture-sampler-test
    (gl-support/with-offscreen-gl
      (let [test-shader (shader/classpath-shader
                          {:coordinate-space :coordinate-space-world
                           :uniforms {"font_effects" nil}}
                          "shaders/font-effects/position.vp"
                          "shaders/font-effects/font-effects.fp")
            pixel (buffers/wrap-byte-array (byte-array [(unchecked-byte 255) 64 0 (unchecked-byte 255)]) :byte-order/native)
            gpu-texture (texture/make-gpu-texture
                          ::custom-texture
                          [(texture/make-texture-request-data pixel 0 :rgba 1 1 false)]
                          (vector-of :int 3)
                          {:min-filter gl/nearest :mag-filter gl/nearest})
            rendered-pixel (buffers/new-byte-buffer 4 :byte-order/native)]
        (.glViewport gl 0 0 16 16)
        (.glDisable gl GL3/GL_DITHER)
        (gl/gl-clear gl 0.0 0.0 0.0 1.0)
        (gui/render-tris gl {:pass pass/transparent}
                         [{:world-transform math/identity-mat4
                           :user-data {:geom-data [[-1.0 -1.0 0.0] [3.0 -1.0 0.0] [-1.0 3.0 0.0]]
                                       :uv-data [[0.0 0.0] [1.0 0.0] [0.0 1.0]]
                                       :color [1.0 1.0 1.0 1.0]
                                       :page-index 0
                                       :blend-mode :blend-mode-alpha
                                       :material-shader test-shader
                                       :gpu-texture gpu-texture}}]
                         1)
        (.glReadPixels gl 8 8 1 1 GL3/GL_RGBA GL3/GL_UNSIGNED_BYTE rendered-pixel)
        (is (= [255 64 0 255]
               (mapv #(Byte/toUnsignedInt (.get rendered-pixel ^int %)) (range 4))))
        (is (= GL3/GL_NO_ERROR (.glGetError gl)))))))

(defn- gui-scene-dependency-classifications [workspace read-opts scene-desc]
  (let [resource (workspace/make-memory-resource workspace :editable "gui" scene-desc)]
    (gui/gui-scene-dependencies read-opts resource scene-desc)))

;; The editor always needs the default font. A text node can also make it
;; a dependency of the built scene, while templates are also prerequisites.
(deftest gui-scene-editor-dependencies-test
  (test-util/with-loaded-project "test/resources/empty_project"
    (let [read-opts (workspace/make-read-opts (g/now) workspace)

          dependency-classifications
          #(gui-scene-dependency-classifications workspace read-opts %)]
      (is (= {"/builtins/fonts/default.font" #{:editor-dependency}
              "/builtins/materials/gui.material" #{:dependency :editor-dependency}}
             (dependency-classifications {})))
      (is (= {"/builtins/fonts/default.font" #{:dependency :editor-dependency}
              "/builtins/materials/gui.material" #{:dependency :editor-dependency}
              "/template.gui" #{:dependency :editor-prerequisite}}
             (dependency-classifications
               {:nodes [{:type :type-text}
                        {:type :type-template :template "/template.gui"}]}))))))

(deftest gui-scene-dependencies-test
  (test-util/with-loaded-project "test/resources/empty_project"
    (let [basis (g/now)
          read-opts (workspace/make-read-opts basis workspace)

          gui-scene-dependencies
          (fn gui-scene-dependencies [scene-desc]
            (->> (gui-scene-dependency-classifications workspace read-opts scene-desc)
                 (keep (fn [[proj-path classifications]]
                         (when (contains? classifications :dependency)
                           proj-path)))
                 (sort)
                 (vec)))]
      (testing "Empty scene."
        (is (= ["/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {}))))

      (testing "Script specified."
        (is (= ["/builtins/materials/gui.material"
                "/specified.gui_script"]
               (gui-scene-dependencies
                 {:script "/specified.gui_script"}))))

      (testing "Default material specified."
        (is (= ["/specified.material"]
               (gui-scene-dependencies
                 {:material "/specified.material"}))))

      (testing "Declared font."
        (is (= ["/builtins/materials/gui.material"
                "/declared.font"]
               (gui-scene-dependencies
                 {:fonts [{:name "declared"
                           :font "/declared.font"}]}))))

      (testing "Declared material."
        (is (= ["/builtins/materials/gui.material"
                "/declared.material"]
               (gui-scene-dependencies
                 {:materials [{:name "declared"
                               :material "/declared.material"}]}))))

      (testing "Declared particlefx."
        (is (= ["/builtins/materials/gui.material"
                "/declared.particlefx"]
               (gui-scene-dependencies
                 {:particlefxs [{:name "declared"
                                 :particlefx "/declared.particlefx"}]}))))

      (testing "Declared resource."
        (is (= ["/builtins/materials/gui.material"
                "/declared.resource"]
               (gui-scene-dependencies
                 {:resources [{:name "declared"
                               :path "/declared.resource"}]}))))

      (testing "Declared spine scene (legacy)."
        (is (= ["/builtins/materials/gui.material"
                "/declared.spinescene"]
               (gui-scene-dependencies
                 {:spine-scenes [{:name "declared"
                                  :spine-scene "/declared.spinescene"}]}))))

      (testing "Declared texture."
        (is (= ["/builtins/materials/gui.material"
                "/declared.atlas"]
               (gui-scene-dependencies
                 {:textures [{:name "declared"
                              :texture "/declared.atlas"}]}))))

      (testing "Shape node without dependencies."
        (is (= ["/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-pie}]}))))

      (testing "Template node."
        (is (= ["/builtins/materials/gui.material"
                "/template.gui"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-template
                           :template "/template.gui"}]}))))

      (testing "Text node brings in the default font when font is unspecified."
        (is (= ["/builtins/fonts/default.font"
                "/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-text}]}))))

      (testing "Text node does not bring in the default font when font is specified."
        (is (= ["/builtins/materials/gui.material"
                "/declared.font"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-text
                           :font "declared"}]
                  :fonts [{:name "declared"
                           :font "/declared.font"}]}))))

      (testing "Template-overridden text node does not bring in the default font when font is not overridden."
        (is (= ["/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-text
                           :template-node-child true
                           :overridden-fields [(gui/prop-key->pb-field-index :text)]}]}))))

      (testing "Template-overridden text node brings in the default font when font is overridden."
        (is (= ["/builtins/fonts/default.font"
                "/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:nodes [{:type :type-text
                           :template-node-child true
                           :overridden-fields [(gui/prop-key->pb-field-index :font)]}]}))))

      (testing "Layout-overridden text node does not bring in the default font when font is not overridden."
        (is (= ["/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:layouts [{:nodes [{:type :type-text
                                      :overridden-fields [(gui/prop-key->pb-field-index :text)]}]}]}))))

      (testing "Layout-overridden text node brings in the default font when font is overridden."
        (is (= ["/builtins/fonts/default.font"
                "/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:layouts [{:nodes [{:type :type-text
                                      :overridden-fields [(gui/prop-key->pb-field-index :font)]}]}]}))))

      (testing "Default font is not reported multiple times."
        (is (= ["/builtins/fonts/default.font"
                "/builtins/materials/gui.material"]
               (gui-scene-dependencies
                 {:fonts [{:name "default"
                           :font "/builtins/fonts/default.font"}]
                  :nodes [{:type :type-text}
                          {:type :type-text
                           :template-node-child true
                           :overridden-fields [(gui/prop-key->pb-field-index :font)]}]
                  :layouts [{:nodes [{:type :type-text
                                      :overridden-fields [(gui/prop-key->pb-field-index :font)]}]}]})))))))

(defn- prop [node-id label]
  (test-util/prop node-id label))

(defn- prop! [node-id label val]
  (test-util/prop! node-id label val))

(defn- gui-node [scene id]
  (let [id->node (->> (get-in (g/valid-node-value scene :node-outline) [:children 0])
                      (tree-seq fn/constantly-true :children)
                      (map :node-id)
                      (map (fn [node-id] [(g/valid-node-value node-id :id) node-id]))
                      (into {}))]
    (id->node id)))

(deftest invalid-markup-is-gui-text-property-warning-test
  (test-util/with-loaded-project
    (let [scene (project/get-resource-node project "/editor1/test.gui")
          text-node (gui-node scene "text")]
      (test-util/with-prop [text-node :text "valid\n<color>bad</size>"]
        (let [property-error (test-util/prop-error text-node :text)]
          (is (g/error-warning? property-error))
          (is (g/error-warning? (g/node-value text-node :markup-error)))
          (is (not (g/error? (g/node-value text-node :text-layout))))
          (is (not (g/error? (g/node-value text-node :own-build-errors)))))))))

(defn- gui-resources-node [resources-node-outline-key scene]
  (->> (g/node-value scene :node-outline)
       (:children)
       (some (fn [resources-node-outline]
               (when (= resources-node-outline-key (:node-outline-key resources-node-outline))
                 (:node-id resources-node-outline))))))

(def ^:private gui-textures (partial gui-resources-node "Textures"))
(def ^:private gui-fonts (partial gui-resources-node "Fonts"))
(def ^:private gui-layers (partial gui-resources-node "Layers"))
(def ^:private gui-particlefx-resources (partial gui-resources-node "Particle FX"))
(def ^:private gui-materials (partial gui-resources-node "Materials"))
(def ^:private gui-spine-scenes (partial gui-resources-node "Spine Scenes"))

(defn- gui-resource-node [gui-resources-node-fn scene resource-name]
  (some (fn [resource-node-outline]
          (when (= resource-name (:node-outline-key resource-node-outline))
            (:node-id resource-node-outline)))
        (some-> (gui-resources-node-fn scene)
                (g/node-value :node-outline)
                (:children))))

(def ^:private gui-texture (partial gui-resource-node gui-textures))
(def ^:private gui-font (partial gui-resource-node gui-fonts))
(def ^:private gui-layer (partial gui-resource-node gui-layers))
(def ^:private gui-particlefx-resource (partial gui-resource-node gui-particlefx-resources))
(def ^:private gui-material (partial gui-resource-node gui-materials))
(def ^:private gui-spine-scene (partial gui-resource-node gui-spine-scenes))
(def ^:private gui-test-gui-resource (partial gui-resource-node (partial gui-resources-node "Test GUI Resources")))

(g/defnode TestCustomGuiNode
  (inherits gui/BoxNode)

  (property test-hash g/Str (default "")
            (static custom-property {:id "test_hash"
                                     :protobuf-type :type-hash})
            (dynamic edit-type (gui/layout-property-edit-type test-hash {:type g/Str}))
            (value (gui/layout-property-getter test-hash))
            (set (gui/layout-property-setter test-hash)))
  (property test-number g/Num (default 1.0)
            (static custom-property {:id "test_number"
                                     :protobuf-type :type-number})
            (dynamic edit-type (gui/layout-property-edit-type test-number {:type g/Num}))
            (value (gui/layout-property-getter test-number))
            (set (gui/layout-property-setter test-number)))
  (property test-quat editor.types/Vec4 (default [0.0 0.0 0.0 1.0])
            (static custom-property {:id "test_quat"
                                     :protobuf-type :type-quat})
            (dynamic edit-type (gui/layout-property-edit-type test-quat {:type editor.types/Vec4}))
            (value (gui/layout-property-getter test-quat))
            (set (gui/layout-property-setter test-quat)))
  (property test-resource g/Str (default "")
            (static custom-property {:id "test_resource"
                                     :protobuf-type :type-string})
            (dynamic edit-type (gui/layout-property-edit-type test-resource {:type g/Str}))
            (value (gui/layout-property-getter test-resource))
            (set (gui/layout-property-setter test-resource)))
  (property test-vector3 editor.types/Vec3 (default [0.0 0.0 0.0])
            (static custom-property {:id "test_vector3"
                                     :protobuf-type :type-vector3})
            (dynamic edit-type (gui/layout-property-edit-type test-vector3 {:type editor.types/Vec3}))
            (value (gui/layout-property-getter test-vector3))
            (set (gui/layout-property-setter test-vector3)))
  (property test-vector4 editor.types/Vec4 (default [0.0 0.0 0.0 0.0])
            (static custom-property {:id "test_vector4"
                                     :protobuf-type :type-vector4})
            (dynamic edit-type (gui/layout-property-edit-type test-vector4 {:type editor.types/Vec4}))
            (value (gui/layout-property-getter test-vector4))
            (set (gui/layout-property-setter test-vector4)))
  (property test-dash g/Num (default 0.0)
            (static custom-property {:id "test-dash"
                                     :protobuf-type :type-number})
            (dynamic edit-type (gui/layout-property-edit-type test-dash {:type g/Num}))
            (value (gui/layout-property-getter test-dash))
            (set (gui/layout-property-setter test-dash)))
  (property test-underscore g/Num (default 0.0)
            (static custom-property {:id "test_underscore"
                                     :protobuf-type :type-number})
            (dynamic edit-type (gui/layout-property-edit-type test-underscore {:type g/Num}))
            (value (gui/layout-property-getter test-underscore))
            (set (gui/layout-property-setter test-underscore)))
  (property test-slash g/Num (default 0.0)
            (static custom-property {:id "test/slash"
                                     :protobuf-type :type-number})
            (dynamic edit-type (gui/layout-property-edit-type test-slash {:type g/Num}))
            (value (gui/layout-property-getter test-slash))
            (set (gui/layout-property-setter test-slash)))
  (property test-colon g/Num (default 0.0)
            (static custom-property {:id "test:colon"
                                     :protobuf-type :type-number})
            (dynamic edit-type (gui/layout-property-edit-type test-colon {:type g/Num}))
            (value (gui/layout-property-getter test-colon))
            (set (gui/layout-property-setter test-colon)))

  (output node-msg g/Any :cached
          (g/fnk [shape-base-node-msg
                  ^:raw slice9
                  ^:raw test-hash
                  ^:raw test-number
                  ^:raw test-quat
                  ^:raw test-resource
                  ^:raw test-vector3
                  ^:raw test-vector4
                  ^:raw test-dash
                  ^:raw test-underscore
                  ^:raw test-slash
                  ^:raw test-colon]
            (assoc shape-base-node-msg
              :slice9 slice9
              :test-hash test-hash
              :test-number test-number
              :test-quat test-quat
              :test-resource test-resource
              :test-vector3 test-vector3
              :test-vector4 test-vector4
              :test-dash test-dash
              :test-underscore test-underscore
              :test-slash test-slash
              :test-colon test-colon))))

(g/defnode TestGuiResourceNode
  (inherits outline/OutlineNode)
  (property name g/Str
            (set (partial gui/update-gui-resource-references :test-gui-resource))
            (dynamic error (g/fnk [_node-id name name-counts]
                             (gui/prop-unique-id-error _node-id :name name name-counts "Name"))))
  (property test-gui-resource resource/Resource
            (set (fn [evaluation-context self old-value new-value]
                   (project/resource-setter
                     evaluation-context self old-value new-value
                     [:resource :test-gui-resource-resource])))
            (value (gu/passthrough test-gui-resource-resource))
            (dynamic error (g/fnk [_node-id test-gui-resource]
                             (gui/prop-resource-error _node-id :test-gui-resource test-gui-resource "Test GUI Resource"))))
  (input name-counts gui/NameCounts)
  (input test-gui-resource-resource resource/Resource)
  (output node-outline outline/OutlineData :cached
          (g/fnk [_node-id name test-gui-resource-resource build-errors]
            (cond-> {:node-id _node-id
                     :node-outline-key name
                     :label name
                     :icon "icons/32/Icons_01-Folder-closed.png"
                     :outline-error? (g/error-fatal? build-errors)}
              (resource/resource? test-gui-resource-resource)
              (assoc :link test-gui-resource-resource :outline-show-link? true))))
  (output pb-msg g/Any (g/fnk [name test-gui-resource]
                         {:name name
                          :path (resource/resource->proj-path test-gui-resource)}))
  (output build-errors g/Any
          (g/fnk [_node-id name name-counts test-gui-resource]
            (g/package-errors
              _node-id
              (gui/prop-unique-id-error _node-id :name name name-counts "Name")
              (gui/prop-resource-error _node-id :test-gui-resource test-gui-resource "Test GUI Resource")))))

(defmethod gui/update-gui-resource-reference [::TestCustomGuiNode :test-gui-resource]
  [_ evaluation-context node-id old-name new-name]
  (gui/update-basic-gui-resource-reference evaluation-context node-id :test-resource old-name new-name))

(defn- attach-test-gui-resource [scene resources-node entry-node]
  (concat
    (g/connect entry-node :_node-id resources-node :nodes)
    (g/connect entry-node :name resources-node :names)
    (g/connect entry-node :build-errors resources-node :build-errors)
    (g/connect entry-node :node-outline resources-node :child-outlines)
    (g/connect entry-node :pb-msg scene :resource-msgs)
    (g/connect resources-node :name-counts entry-node :name-counts)))

(defn- register-test-gui-extensions [workspace]
  ;; We're deliberately not supplying {:undoable false} to g/transact because we
  ;; want to test that the transaction steps are all wrapped in g/non-undoable.
  (g/transact
    (concat
      (gui/register-custom-node-type-info
        workspace
        {:node-type TestCustomGuiNode
         :display-name "Test Custom"
         :custom-type-name "TestCustom"
         :icon "icons/32/Icons_40-GUI-Box-node.png"
         :defaults gui/shape-base-node-defaults})
      (gui/register-node-tree-attachment-node-type workspace TestCustomGuiNode)
      (gui/register-gui-resource-kind
        workspace
        :test-gui-resource
        {:label "Test GUI Resources"
         :icon "icons/32/Icons_01-Folder-closed.png"
         :exts "testguiresource"
         :node-type TestGuiResourceNode
         :resource-property :test-gui-resource
         :attachment-property :test-gui-resources
         :attach-fn attach-test-gui-resource}))))

;; Unrelated resource registrations preserve GUI caches, while GUI registration
;; changes reach existing scenes and supply updated editor-script defaults.
(deftest gui-resource-type-registration-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (register-test-gui-extensions workspace)
    (let [scene-data {:nodes [{:type :type-box :id "box"}]}
          gui-resource (test-util/make-resource! workspace "/registration.gui" scene-data)]
      (workspace/resource-sync! workspace)
      (let [scene (test-util/resource-node project gui-resource)
            scene-info (g/valid-node-value scene :trivial-gui-scene-info)
            type-info (get-in scene-info [:gui-node-type-registry :node-type->type-info TestCustomGuiNode])
            counters (g/invalidate-counters)
            updated-type-info (assoc-in type-info [:defaults :test-number] 42.0)]
        (g/transact (workspace/register-resource-type workspace :ext "unrelated-plugin-resource"))
        (is (identical? scene-info (g/valid-node-value scene :trivial-gui-scene-info)))
        (is (coll/every? (complement (g/endpoint-invalidated-pred counters))
                         (mapv #(g/endpoint scene %)
                               [:save-value :build-targets :trivial-gui-scene-info])))

        (testing "GUI registrations update existing scenes."
          (g/transact (gui/register-custom-node-type-info workspace updated-type-info))
          (is (not (identical? scene-info (g/valid-node-value scene :trivial-gui-scene-info))))
          (is (= 42.0 (get-in (g/valid-node-value scene :trivial-gui-scene-info)
                              [:gui-node-type-registry :node-type->type-info TestCustomGuiNode :defaults :test-number])))
          (is (coll/every? (g/endpoint-invalidated-pred counters)
                           (mapv #(g/endpoint scene %)
                                 [:save-value :build-targets :trivial-gui-scene-info]))))

        (testing "Editor scripts use updated defaults for scene and child attachments."
          (let [rt (rt/make)]
            (doseq [parent-node-id [scene (gui-node scene "box")]]
              (let [[child-node-id]
                    (g/tx-nodes-added
                      (g/transact
                        (attachment/add
                          workspace parent-node-id :nodes TestCustomGuiNode
                          (fn init-child [parent-node-id child-node-id]
                            (g/expand-ec ext-graph/init-attachment rt project parent-node-id TestCustomGuiNode child-node-id {}))
                          fn/constantly-nil)))]
                (is (= 42.0 (prop child-node-id :test-number)))))))))))

(defn- property-value-choices [node-id label]
  (->> (g/node-value node-id :_properties)
       :properties
       label
       :edit-type
       :options
       (mapv first)))

(def ^:private test-custom-property-keys
  [:test-hash
   :test-number
   :test-quat
   :test-resource
   :test-vector3
   :test-vector4
   :test-dash
   :test-underscore
   :test-slash
   :test-colon])

(defn- test-custom-property-values [node-id]
  (select-keys (get (g/node-value node-id :layout->prop->value) "") test-custom-property-keys))

(deftest load-gui
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          _ (g/node-value node-id :node-outline)
          _gui-node (some-> (first (g/inputs (g/now) node-id :child-outlines)) gt/source-id)]
      (is (some? _gui-node)))))

(deftest custom-gui-extension-registration
  (test-util/with-scratch-project "test/resources/empty_project"
    (let [custom-type (murmur/hash32 "TestCustom")
          test-quat (vector-of :float 0.0 0.0 0.707 0.707)
          test-vector3 (vector-of :float 1.0 2.0 3.0)
          test-vector4 (vector-of :float 4.0 5.0 6.0 7.0)
          test-hash "hash_value"
          source-resources [{:name "beta" :path "/beta.testguiresource"}
                            {:name "alpha" :path "/alpha.testguiresource"}]
          undo-stack-count-before (g/undo-stack-count :undo/global)]
      (register-test-gui-extensions workspace)
      (is (= undo-stack-count-before (g/undo-stack-count :undo/global)))
      (doseq [editability [:editable :non-editable]
              :let [gui-resource-type (get (workspace/get-resource-type-map workspace editability) "gui")
                    node-type-info (get-in gui-resource-type [:gui-node-type-registry :custom-type-name->type-info "TestCustom"])
                    resource-kind-info (get-in gui-resource-type [:gui-resource-kind-registry :test-gui-resource])]]
        (is (= custom-type (:custom-type node-type-info)))
        (is (= "TestCustom" (get-in gui-resource-type [:gui-node-type-registry :node-type->type-info TestCustomGuiNode :custom-type-name])))
        (is (= ["testguiresource"] (:exts resource-kind-info))))
      (doseq [proj-path ["/alpha.testguiresource" "/beta.testguiresource"]]
        (let [file (test-util/file workspace proj-path)]
          (io/make-parents file)
          (spit file "")))
      (let [gui-resource (test-util/make-resource!
                           workspace
                           "/custom_resources.gui"
                           {:resources source-resources
                            :nodes [{:type :type-custom
                                     :custom-type-name "TestCustom"
                                     :custom-properties [{:id "unknown"
                                                          :type :type-string
                                                          :string "kept"}
                                                         {:id "test_hash"
                                                          :type :type-hash
                                                          :string test-hash}
                                                         {:id "test_resource"
                                                          :type :type-string
                                                          :string "alpha"}
                                                         {:id "test_number"
                                                          :type :type-number
                                                          :number 42.0}
                                                         {:id "test_quat"
                                                          :type :type-quat
                                                          :quat test-quat}
                                                         {:id "test_vector3"
                                                          :type :type-vector3
                                                          :vector3 test-vector3}
                                                         {:id "test_vector4"
                                                          :type :type-vector4
                                                          :vector4 test-vector4}]
                                     :id "custom"}]})]
        (workspace/resource-sync! workspace)
        (let [gui-scene (test-util/resource-node project gui-resource)
              custom-node (gui-node gui-scene "custom")
              resources-node (gui-resources-node "Test GUI Resources" gui-scene)
              resource-outline (g/node-value resources-node :node-outline)
              save-value (g/node-value gui-scene :save-value)]
          (is (g/node-instance? TestCustomGuiNode custom-node))
          (is (= {:test-hash test-hash
                  :test-dash 0.0
                  :test-colon 0.0
                  :test-number 42.0
                  :test-quat test-quat
                  :test-resource "alpha"
                  :test-underscore 0.0
                  :test-vector3 test-vector3
                  :test-vector4 test-vector4
                  :test-slash 0.0}
                 (test-custom-property-values custom-node)))
          (is (= ["beta" "alpha"]
                 (mapv :node-outline-key (:children resource-outline))))
          (is (= source-resources (:resources save-value)))
          (let [saved-node (first (:nodes save-value))]
            (is (= {:type :type-custom
                    :custom-type-name "TestCustom"
                    :id "custom"}
                   (select-keys saved-node [:type :custom-type-name :id])))
            (is (= [{:id "test_hash"
                     :type :type-hash
                     :string test-hash}
                    {:id "test_number"
                     :type :type-number
                     :number 42.0}
                    {:id "test_quat"
                     :type :type-quat
                     :quat test-quat}
                    {:id "test_resource"
                     :type :type-string
                     :string "alpha"}
                    {:id "test_vector3"
                     :type :type-vector3
                     :vector3 test-vector3}
                    {:id "test_vector4"
                     :type :type-vector4
                     :vector4 test-vector4}]
                   (:custom-properties saved-node))))

          (testing "Custom resource property references are renamed by node-specific handlers."
            (test-util/prop! (gui-test-gui-resource gui-scene "alpha") :name "renamed_alpha")
            (is (= "renamed_alpha" (prop custom-node :test-resource)))
            (is (= "renamed_alpha" (:test-resource (test-custom-property-values custom-node))))))))))

(deftest custom-gui-extension-build-output-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (let [custom-type (murmur/hash32 "TestCustom")
          test-hash "hash_value"]
      (register-test-gui-extensions workspace)
      (let [gui-resource (test-util/make-resource!
                           workspace
                           "/custom_build.gui"
                           {:nodes [{:type :type-custom
                                     :custom-type-name "TestCustom"
                                     :custom-properties [{:id "test_hash"
                                                          :type :type-hash
                                                          :string test-hash}
                                                         {:id "test_number"
                                                          :type :type-number
                                                          :number 42.0}]
                                     :id "custom"}]})]
        (workspace/resource-sync! workspace)
        (let [gui-scene (test-util/resource-node project gui-resource)
              built-node (-> (g/valid-node-value gui-scene :build-targets)
                             first
                             (get-in [:user-data :pb :nodes])
                             first)
              built-custom-properties (:custom-properties built-node)]
          (is (= {:type :type-custom
                  :custom-type custom-type
                  :id "custom"}
                 (select-keys built-node [:type :custom-type :custom-type-name :id])))
          (is (= [{:id-hash (murmur/hash64 "test-dash")
                   :type :type-number
                   :number 0.0}
                  {:id-hash (murmur/hash64 "test/slash")
                   :type :type-number
                   :number 0.0}
                  {:id-hash (murmur/hash64 "test:colon")
                   :type :type-number
                   :number 0.0}
                  {:id-hash (murmur/hash64 "test_hash")
                   :type :type-hash
                   :hash (murmur/hash64 test-hash)}
                  {:id-hash (murmur/hash64 "test_number")
                   :type :type-number
                   :number 42.0}
                  {:id-hash (murmur/hash64 "test_quat")
                   :type :type-quat
                   :quat [0.0 0.0 0.0 1.0]}
                  {:id-hash (murmur/hash64 "test_resource")
                   :type :type-string
                   :string ""}
                  {:id-hash (murmur/hash64 "test_underscore")
                   :type :type-number
                   :number 0.0}
                  {:id-hash (murmur/hash64 "test_vector3")
                   :type :type-vector3
                   :vector3 [0.0 0.0 0.0]}
                  {:id-hash (murmur/hash64 "test_vector4")
                   :type :type-vector4
                   :vector4 [0.0 0.0 0.0 0.0]}]
                 built-custom-properties)))))))

(deftest custom-gui-readable-custom-type-name-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (register-test-gui-extensions workspace)
    (let [custom-type (murmur/hash32 "TestCustom")
          gui-resource (test-util/make-resource!
                         workspace
                         "/old_numeric_custom_type.gui"
                         {:nodes [{:type :type-custom
                                   :custom-type custom-type
                                   :id "custom"}]})]
      (workspace/resource-sync! workspace)
      (test-util/clear-cached-save-data! project)
      (let [gui-scene (test-util/resource-node project gui-resource)
            save-value (g/node-value gui-scene :save-value)
            saved-node (first (:nodes save-value))
            source ((:write-fn (resource/resource-type gui-resource)) save-value)]
        (is (= #{} (test-util/dirty-proj-paths project)))
        (is (= {:type :type-custom
                :custom-type-name "TestCustom"
                :id "custom"}
               (select-keys saved-node [:type :custom-type-name :id])))
        (is (not (contains? saved-node :custom-type)))
        (is (str/includes? source "custom_type_name: \"TestCustom\""))
        (is (not (str/includes? source "custom_type:")))))
    (let [basis (g/now)
          read-opts (workspace/make-read-opts basis workspace)
          gui-resource-type (get (workspace/get-resource-type-map workspace :editable) "gui")
          mismatched-node {:type :type-custom
                           :custom-type-name "TestCustom"
                           :custom-type (inc (murmur/hash32 "TestCustom"))
                           :id "custom"}
          boxed-node-with-stale-custom-type-name {:type :type-box
                                                  :custom-type-name "TestCustom"
                                                  :custom-type (murmur/hash32 "TestCustom")
                                                  :id "box"}]
      (is (= {:type :type-custom
              :custom-type-name "TestCustom"
              :id "custom"}
             (-> (with-open [reader (StringReader.
                                      (format "nodes { type: TYPE_CUSTOM custom_type: %d id: \"custom\" }"
                                              (murmur/hash32 "TestCustom")))]
                   ((:read-fn gui-resource-type) read-opts nil reader))
                 (get-in [:nodes 0])
                 (select-keys [:type :custom-type-name :custom-type :id]))))
      (is (thrown-with-msg?
            IllegalStateException
            #"custom_type_name 'TestCustom' resolves to custom_type"
            (#'gui/sanitize-gui-scene read-opts nil {:nodes [mismatched-node]})))
      (let [sanitized-node (-> (#'gui/sanitize-gui-scene
                                 read-opts
                                 nil
                                 {:nodes [{:type :type-custom
                                           :custom-type-name "TestCustom"
                                           :id "custom"
                                           :custom-properties [{:id "test_number"
                                                                :type :type-string
                                                                :string "wrong"}]}]})
                               :nodes
                               first)]
        (is (not (contains? sanitized-node :custom-properties))))
      (let [sanitized-node (-> (#'gui/sanitize-gui-scene read-opts nil {:nodes [boxed-node-with-stale-custom-type-name]})
                               :nodes
                               first)]
        (is (= {:type :type-box
                :id "box"}
               (select-keys sanitized-node [:type :custom-type-name :custom-type :id])))))))

(deftest gui-scene-generation
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          scene (g/node-value node-id :scene)]
      (is (= 0.25 (get-in scene [:children 2 :children 1 :renderable :user-data :color 3]))))))

(deftest gui-scene-material
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/simple.gui")
          scene (g/node-value node-id :scene)]
      (test-util/test-uses-assigned-material workspace project node-id
                                             :material
                                             [:children 0 :renderable :user-data :material-shader]
                                             [:children 0 :renderable :user-data :gpu-texture]))))

(deftest gui-scene-validation
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")]
      (is (nil? (test-util/prop-error node-id :script)))
      ;; Script is not required, so nil would be ok
      (test-util/with-prop [node-id :script nil]
        (is (nil? (test-util/prop-error node-id :script))))
      (test-util/with-prop [node-id :script (workspace/resolve-workspace-resource workspace "/not_found.script")]
        (is (g/error-fatal? (test-util/prop-error node-id :script))))
      (is (nil? (test-util/prop-error node-id :material)))
      (doseq [v [nil (workspace/resolve-workspace-resource workspace "/not_found.material")]]
        (test-util/with-prop [node-id :material v]
          (is (g/error-fatal? (test-util/prop-error node-id :material)))))
      (is (nil? (test-util/prop-error node-id :max-nodes)))
      (doseq [v [0 8193]]
        (test-util/with-prop [node-id :max-nodes v]
          (is (g/error-fatal? (test-util/prop-error node-id :max-nodes)))))
      ;; Valid number, but now the amount of nodes exceeds the max
      (test-util/with-prop [node-id :max-nodes 1]
        (is (g/error-fatal? (test-util/prop-error node-id :max-nodes)))))))

(deftest gui-box-auto-size
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          box (gui-node node-id "left")
          size [150.0 50.0 0.0]
          sizes {:ball [64.0 32.0 0.0]
                 :left-hud [200.0 640.0 0.0]}]
      (is (= :size-mode-manual (g/node-value box :size-mode)))
      (is (= size (g/node-value box :size)))
      (g/set-property! box :texture "atlas_texture/left_hud")
      (is (= size (g/node-value box :size)))
      (g/set-property! box :texture "atlas_texture/ball")
      (is (= size (g/node-value box :size)))
      (g/set-property! box :size-mode :size-mode-auto)
      (is (= (:ball sizes) (g/node-value box :size)))
      (g/set-property! box :texture "atlas_texture/left_hud")
      (is (= (:left-hud sizes) (g/node-value box :size))))))

(deftest gui-scene-pie
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          pie (gui-node node-id "hexagon")
          scene (g/node-value node-id :scene)]
      (is (> (count (get-in scene [:children 3 :renderable :user-data :line-data])) 0))
      (test-util/with-prop [pie :perimeter-vertices 3]
        (is (g/error-fatal? (test-util/prop-error pie :perimeter-vertices))))
      (test-util/with-prop [pie :perimeter-vertices 4]
        (is (not (g/error-fatal? (test-util/prop-error pie :perimeter-vertices)))))
      (test-util/with-prop [pie :perimeter-vertices 1000]
        (is (not (g/error-fatal? (test-util/prop-error pie :perimeter-vertices)))))
      (test-util/with-prop [pie :perimeter-vertices 1001]
        (is (g/error-fatal? (test-util/prop-error pie :perimeter-vertices)))))))

;; Verifies legacy PNG frames flow through the GUI graph with engine UV
;; orientation, matching pie rendering even when the displayed size changes.
(deftest standalone-image-box-and-pie-uv-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          box (gui-node scene "png_node")
          pie (gui-node scene "hexagon")]
      (doseq [node [box pie]]
        (g/transact [(g/set-property node :texture "png_texture")
                     (g/set-property node :pivot :pivot-sw)
                     (g/set-property node :size-mode :size-mode-manual)
                     (g/set-property node :manual-size [128.0 96.0 0.0])])
        (let [{:keys [geom-data uv-data]} (g/node-value node :scene-renderable-user-data)
              [width height] (g/node-value node :size)]
          (is (pos? (count uv-data)))
          (doseq [[[x y] [u v]] (mapv vector geom-data uv-data)]
            (is (< (Math/abs (- (double u) (/ (double x) (double width)))) 1.0e-6))
            (is (< (Math/abs (- (double v) (/ (double y) (double height)))) 1.0e-6))))))))

(deftest gui-textures-test
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value node-id :node-outline)
          png-node (get-in outline [:children 0 :children 1 :node-id])
          png-tex (get-in outline [:children 1 :children 0 :node-id])]
      (is (some? png-tex))
      (is (= "png_texture" (prop png-node :texture)))
      (prop! png-tex :name "new-name")
      (is (= "new-name" (prop png-node :texture))))))

(deftest gui-texture-validation
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          atlas-tex (:node-id (test-util/outline node-id [1 1]))]
      (test-util/with-prop [atlas-tex :name ""]
        (is (g/error-fatal? (test-util/prop-error atlas-tex :name))))
      (doseq [v [nil (workspace/resolve-workspace-resource workspace "/not_found.atlas")]]
        (test-util/with-prop [atlas-tex :texture v]
          (is (g/error-fatal? (test-util/prop-error atlas-tex :texture))))))))

(deftest gui-atlas
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value node-id :node-outline)
          box (get-in outline [:children 0 :children 2 :node-id])
          atlas-tex (get-in outline [:children 1 :children 1 :node-id])]
      (is (some? atlas-tex))
      (is (= "atlas_texture/anim" (prop box :texture)))
      (prop! atlas-tex :name "new-name")
      (is (= "new-name/anim" (prop box :texture))))))

(deftest gui-shaders
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")]
      (is (some? (g/node-value node-id :material-shader))))))

(defn- font-resource-node [project gui-font-node]
  (project/get-resource-node project (g/node-value gui-font-node :font)))

(defn- build-targets-deps [gui-scene-node]
  (map :node-id (:deps (first (g/node-value gui-scene-node :build-targets)))))

(deftest gui-fonts-test
  (test-util/with-loaded-project
    (let [gui-scene-node (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value gui-scene-node :node-outline)
          gui-font-node (get-in outline [:children 3 :children 0 :node-id])
          old-font (font-resource-node project gui-font-node)
          new-font (project/get-resource-node project "/fonts/big_score.font")]
      (is (some? (g/node-value gui-font-node :font-data)))
      (is (some #{old-font} (build-targets-deps gui-scene-node)))
      (g/transact (g/set-property gui-font-node :font (g/node-value new-font :resource)))
      (is (not (some #{old-font} (build-targets-deps gui-scene-node))))
      (is (some #{new-font} (build-targets-deps gui-scene-node))))))

(deftest gui-font-validation
  (test-util/with-loaded-project
    (let [gui-scene-node (test-util/resource-node project "/logic/main.gui")
          gui-font-node (:node-id (test-util/outline gui-scene-node [3 0]))]
      (is (nil? (test-util/prop-error gui-font-node :font)))
      (doseq [v [nil (workspace/resolve-workspace-resource workspace "/not_found.font")]]
        (test-util/with-prop [gui-font-node :font v]
          (is (g/error-fatal? (test-util/prop-error gui-font-node :font))))))))

(deftest gui-text-node
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value node-id :node-outline)
          nodes (into {} (map (fn [item] [(:label item) (:node-id item)]) (get-in outline [:children 0 :children])))
          text-node (get nodes "hexagon_text")]
      (is (= false (g/node-value text-node :line-break))))))

(deftest gui-text-node-validation
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value node-id :node-outline)
          nodes (into {} (map (fn [item] [(:label item) (:node-id item)]) (get-in outline [:children 0 :children])))
          text-node (get nodes "hexagon_text")]
      (are [prop v test] (test-util/with-prop [text-node prop v]
                           (is (test (test-util/prop-error text-node prop))))
        :font ""                   g/error-fatal?
        :font "not_a_defined_font" g/error-fatal?
        :font "highscore"          nil?))))

(deftest gui-text-node-text-layout
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/logic/main.gui")
          outline (g/node-value node-id :node-outline)
          nodes (into {} (map (fn [item] [(:label item) (:node-id item)]) (get-in outline [:children 0 :children])))
          text-node (get nodes "multi_line_text")]
      (is (some? (g/node-value text-node :text-layout)))
      (is (some? (g/node-value text-node :aabb)))
      (is (some? (g/node-value text-node :text-data))))))

;; Playback is available only for animated text and follows edits.
(deftest gui-text-scene-exposes-animation-preview
  (test-util/with-loaded-project
    (let [scene (project/get-resource-node project "/fonts/vector_preview.gui")
          node (gui-node scene "text")

          font-node
          (project/get-resource-node project "/fonts/vector_implicit_dynamic.font")

          style-node (:node-id (test-util/outline font-node [0 1]))]
      (doseq [text ["" "V" "<color=#ff0000>V</color>"
                    "<wave hz=0>V</wave>" "<shake amplitude=0>V</shake>"
                    "<gradient hz=0 left=#ff0000 right=#0000ff>V</gradient>"]]
        (test-util/prop! node :text text)
        (is (nil? (:updatable (g/valid-node-value node :scene))) text))
      (test-util/prop! node :text "<wave hz=1>V</wave>")
      (let [updatable (:updatable (g/valid-node-value node :scene))
            step (:update-fn updatable)
            initial-state (:initial-state updatable)
            advanced-state (step initial-state {:dt 0.125})]
        (is (= node (:node-id updatable)))
        (is (= 0.0 (:t initial-state)))
        (is (= 0.125 (:t advanced-state)))
        (is (= advanced-state (step advanced-state {:dt 0.0})))
        (is (= 0.25 (:t (step advanced-state {:dt 0.125})))))
      (test-util/prop! node :text "V")
      (is (nil? (:updatable (g/valid-node-value node :scene))))
      (test-util/prop! style-node :markup "<wave hz=1>")
      (is (nil? (:updatable (g/valid-node-value node :scene))))
      (test-util/prop! node :style "link")
      (is (= node (get-in (g/valid-node-value node :scene) [:updatable :node-id])))
      (test-util/prop! style-node :markup "<color=#ff0000>")
      (is (nil? (:updatable (g/valid-node-value node :scene)))))))

(defn- render-order [view]
  (let [renderables (g/node-value view :all-renderables)]
    (->> (get renderables pass/transparent)
         (map :node-id)
         (filter #(and (some? %) (g/node-instance? gui/GuiNode %)))
         (map #(g/node-value % :id))
         vec)))

(deftest gui-layers-test
  (test-util/with-loaded-project
    (let [[node-id view] (test-util/open-scene-view! project app-view "/gui/layers.gui" 16 16)]
      (is (= ["box" "pie" "box1" "text"] (render-order view)))
      (g/set-property! (gui-node node-id "box") :layer "layer1")
      (is (= ["box1" "box" "pie" "text"] (render-order view)))
      (g/set-property! (gui-node node-id "box") :layer "")
      (is (= ["box" "pie" "box1" "text"] (render-order view))))))

;; Templates

(deftest gui-templates
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          original-template (test-util/resource-node project "/gui/sub_scene.gui")
          tmpl-node (gui-node node-id "sub_scene")
          path [:children 0 :node-id]]
      (is (not= (get-in (g/node-value tmpl-node :scene) path)
                (get-in (g/node-value original-template :scene) path))))))

(deftest gui-template-ids
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          original-template (test-util/resource-node project "/gui/sub_scene.gui")
          tmpl-node (gui-node node-id "sub_scene")
          old-name "sub_scene/sub_box"
          new-name "sub_scene2/sub_box"]
      (is (not (nil? (gui-node node-id old-name))))
      (is (nil? (gui-node node-id new-name)))
      (g/transact (g/set-property tmpl-node :id "sub_scene2"))
      (is (not (nil? (gui-node node-id new-name))))
      (is (nil? (gui-node node-id old-name)))
      (is (true? (get-in (g/node-value tmpl-node :_declared-properties) [:properties :id :visible])))
      (is (false? (get-in (g/node-value tmpl-node :_declared-properties) [:properties :generated-id :visible])))
      (let [sub-node (gui-node node-id new-name)
            props (get (g/node-value sub-node :_declared-properties) :properties)]
        (is (= new-name (prop sub-node :generated-id)))
        (is (= (g/node-value sub-node :generated-id)
               (get-in props [:generated-id :value])))
        (is (false? (get-in props [:id :visible])))))))

(deftest gui-templates-complex-property
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          sub-node (gui-node node-id "sub_scene/sub_box")]
      (let [^double alpha (prop sub-node :alpha)]
        (g/transact (g/set-property sub-node :alpha (* 0.5 alpha)))
        (is (not= alpha (prop sub-node :alpha)))
        (g/transact (g/clear-property sub-node :alpha))
        (is (= alpha (prop sub-node :alpha)))))))

(deftest gui-template-hierarchy
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/super_scene.gui")
          sub-node (gui-node node-id "scene/sub_scene/sub_box")]
      (is (not= nil sub-node))
      (let [template (gui-node node-id "scene/sub_scene")
            resource (workspace/find-resource workspace "/gui/sub_scene.gui")]
        (is (= resource (get-in (g/node-value template :_properties) [:properties :template :value :resource])))
        (is (true? (get-in (g/node-value template :_properties) [:properties :template :read-only?]))))
      (let [template (gui-node node-id "scene")
            overrides (get-in (g/node-value template :_properties) [:properties :template :value :overrides])]
        (is (contains? overrides "sub_scene/sub_box"))
        (is (false? (get-in (g/node-value template :_properties) [:properties :template :read-only?])))))))

(deftest gui-template-selection
  (test-util/with-loaded-project
    (let [node-id (test-util/open-tab! project app-view "/gui/super_scene.gui")
          tmpl-node (gui-node node-id "scene/sub_scene")]
      (app-view/select! app-view [tmpl-node])
      (let [props (g/node-value app-view :selected-node-properties)]
        (is (not (empty? (keys props))))))))

(deftest gui-template-set-leak
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          sub-node (test-util/resource-node project "/gui/sub_scene.gui")
          tmpl-node (gui-node node-id "sub_scene")]
      (is (= 1 (count (g/overrides sub-node))))
      (g/transact (g/set-property tmpl-node :template {:resource (workspace/find-resource workspace "/gui/layers.gui") :overrides {}}))
      (is (= 0 (count (g/overrides sub-node)))))))

(defn- options [node-id prop]
  (mapv second (get-in (g/node-value node-id :_properties) [:properties prop :edit-type :options])))

(deftest gui-template-dynamics
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/super_scene.gui")
          box (gui-node node-id "scene/box")
          text (gui-node node-id "scene/text")]
      (is (= ["" "main/particle_blob" "main_super/particle_blob"] (options box :texture)))
      (is (= ["" "layer"] (options text :layer)))
      (is (= ["default_font" "default_font_super"] (options text :font)))
      (g/transact (g/set-property text :layer "layer"))
      (let [l (gui-layer node-id "layer")]
        (g/transact (g/set-property l :name "new-name"))
        (is (= "new-name" (prop text :layer)))))))

(deftest gui-template-box-overrides
  (test-util/with-loaded-project
    (let [scene-node-id (test-util/resource-node project "/gui/scene.gui")
          sub-scene-node-id (test-util/resource-node project "/gui/sub_scene.gui")
          box (gui-node sub-scene-node-id "sub_box")
          or-box (gui-node scene-node-id "sub_scene/sub_box")]
      (doseq [[p v] {:texture "main/particle_blob" :size [200.0 150.0 0.0]}]
        (is (not= (g/node-value box p) (g/node-value or-box p)))
        (is (= (g/node-value or-box p) v))))))

(deftest gui-template-overrides-remain-after-external-template-change
  (test-util/with-scratch-project "test/resources/gui_project"
    (letfn [(select-labels [node-id labels]
              (g/with-auto-evaluation-context evaluation-context
                (into {}
                      (map (fn [label]
                             (pair label
                                   (g/node-value node-id label evaluation-context))))
                      labels)))

            (select-gui-node-labels [gui-resource gui-node-name labels]
              (-> (project/get-resource-node project gui-resource)
                  (gui-node gui-node-name)
                  (select-labels labels)))]

      (let [button-gui-resource (workspace/find-resource workspace "/gui/template/button.gui")
            panel-gui-resource (workspace/find-resource workspace "/gui/template/panel.gui")
            window-gui-resource (workspace/find-resource workspace "/gui/template/window.gui")
            panel-box-props-before (select-gui-node-labels panel-gui-resource "button/box" [:color :layer :texture])
            window-box-props-before (select-gui-node-labels window-gui-resource "panel/button/box" [:color :layer :texture])]

        (testing "Overrides should exist before external change."
          (is (= {:color [0.0 1.0 0.0 1.0]
                  :layer "panel_layer"
                  :texture "panel_texture/button_checkered"}
                 panel-box-props-before))
          (is (= {:color [0.0 0.0 1.0 1.0]
                  :layer "window_layer"
                  :texture "window_texture/button_cloudy"}
                 window-box-props-before)))

        ;; Simulate external changes to 'button.gui'.
        (let [modified-button-gui-content
              (-> button-gui-resource
                  (slurp)
                  (str/replace "max_nodes: 123" "max_nodes: 100"))]
          (test-support/spit-until-new-mtime button-gui-resource modified-button-gui-content)
          (workspace/resource-sync! workspace))

        (testing "Overrides should remain after external change."
          (let [panel-box-props-after (select-gui-node-labels panel-gui-resource "button/box" [:color :layer :texture])
                window-box-props-after (select-gui-node-labels window-gui-resource "panel/button/box" [:color :layer :texture])]
            (is (= panel-box-props-before panel-box-props-after))
            (is (= window-box-props-before window-box-props-after))))))))

(defn- strip-scene [scene]
  (-> scene
      (select-keys [:node-id :children :renderable])
      (update :children (fn [c] (mapv #(strip-scene %) c)))
      (update-in [:renderable :user-data] select-keys [:color])
      (update :renderable select-keys [:user-data :tags])))

(defn- scene-by-nid [root-id node-id]
  (let [scene (g/node-value root-id :scene)
        scenes (into {}
                     (comp
                       ;; we're not interested in the outline subscenes for gui nodes
                       (remove (fn [scene] (contains? (get-in scene [:renderable :tags]) :outline)))
                       (map (fn [s] [(:node-id s) s])))
                     (tree-seq fn/constantly-true :children (strip-scene scene)))]
    (scenes node-id)))

(deftest gui-template-alpha
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/super_scene.gui")
          scene-fn (comp (partial scene-by-nid node-id) (partial gui-node node-id))]
      (is (= 1.0 (get-in (scene-fn "scene/box") [:renderable :user-data :color 3])))
      (g/transact
        (concat
          (g/set-property (gui-node node-id "scene") :alpha 0.5)))
      (is (= 0.5 (get-in (scene-fn "scene/box") [:renderable :user-data :color 3]))))))

(deftest gui-template-reload
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/super_scene.gui")
          template (gui-node node-id "scene")
          box (gui-node node-id "scene/box")]
      (g/transact (g/set-property box :position [-100.0 0.0 0.0]))
      (is (= -100.0 (get-in (g/node-value template :_properties) [:properties :template :value :overrides "box" :position 0])))
      (use 'editor.gui :reload)
      (is (= -100.0 (get-in (g/node-value template :_properties) [:properties :template :value :overrides "box" :position 0]))))))

(deftest gui-template-add
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          super (test-util/resource-node project "/gui/super_scene.gui")
          parent (:node-id (test-util/outline node-id [0]))
          new-tmpl (gui/add-gui-node! project
                                      node-id
                                      parent
                                      (test-util/gui-node-type-info workspace gui/TemplateNode)
                                      (fn [node-ids] (app-view/select app-view node-ids)))
          super-template (gui-node super "scene")]
      (is (= new-tmpl (gui-node node-id "template")))
      (is (not (contains? (:overrides (prop super-template :template)) "template/sub_box")))
      (prop! new-tmpl :template {:resource (workspace/resolve-workspace-resource workspace "/gui/sub_scene.gui") :overrides {}})
      (is (contains? (:overrides (prop super-template :template)) "template/sub_box")))))

(deftest gui-template-overrides-anchors
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")
          box (gui-node node-id "sub_scene/sub_box")]
      (is (= :xanchor-left (g/node-value box :x-anchor))))))

;; Layouts

(deftest gui-layout
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/scene.gui")]
      (is (= ["Landscape"] (map :name (:layouts (g/node-value node-id :save-value))))))))

(defn add-layout! [project app-view scene name]
  (let [parent (g/node-value scene :layouts-node)
        user-data {:scene scene :parent parent :display-profile name :handler-fn gui/add-layout-handler}]
    (test-util/handler-run :edit.add-embedded-component [{:name :workbench :env {:selection [parent] :project project :user-data user-data :app-view app-view}}] user-data)))

(defn- run-add-gui-node! [project scene app-view parent node-type]
  (let [user-data (assoc (test-util/gui-node-type-info (project/workspace project) node-type)
                    :scene scene
                    :parent parent
                    :handler-fn gui/add-gui-node-handler)]
    (test-util/handler-run :edit.add-embedded-component [{:name :workbench :env {:selection [parent] :project project :user-data user-data :app-view app-view}}] user-data)))

(defn set-visible-layout! [scene layout]
  (g/transact (g/set-property scene :visible-layout layout)))

(defmacro with-visible-layout! [scene layout & body]
  `(let [scene# ~scene
         layout# ~layout
         prev-layout# (g/node-value scene# :visible-layout)]
     (try
       (set-visible-layout! scene# layout#)
       ~@body
       (finally
         (set-visible-layout! scene# prev-layout#)))))

(deftest gui-layout-active
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/layouts.gui")
          box (gui-node node-id "box")
          box-default-pos (g/valid-node-value box :position)
          dims (g/valid-node-value node-id :scene-dims)]
      (set-visible-layout! node-id "Landscape")
      (is (identical? box (gui-node node-id "box")))
      (is (= "Landscape" (:current-layout (g/valid-node-value box :trivial-gui-scene-info))))
      (let [box-landscape-pos (g/valid-node-value box :position)]
        (is (and box-landscape-pos (not= box-default-pos box-landscape-pos))))
      (let [new-dims (g/valid-node-value node-id :scene-dims)]
        (is (and new-dims (not= dims new-dims)))))))

(deftest gui-layout-add
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/layouts.gui")
          box (gui-node node-id "box")]
      (add-layout! project app-view node-id "Portrait")
      (set-visible-layout! node-id "Portrait")
      (is (identical? box (gui-node node-id "box")))
      (is (= "Portrait" (:current-layout (g/valid-node-value box :trivial-gui-scene-info)))))))

(deftest gui-layout-add-node
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/gui/layouts.gui")]
      (add-layout! project app-view scene "Portrait")
      (set-visible-layout! scene "Portrait")
      (let [node-tree (g/node-value scene :node-tree)]
        (is (= #{"box"} (set (map :label (:children (test-util/outline scene [0]))))))
        (run-add-gui-node! project scene app-view node-tree gui/BoxNode)
        (is (= #{"box" "box1"} (set (map :label (:children (test-util/outline scene [0]))))))))))

(defn- gui-text [scene id]
  (-> (gui-node scene id)
      (g/node-value :text)))

(deftest gui-layout-template
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/super_scene.gui")]
      (testing "regular layout override, through templates"
        (is (= "Test" (gui-text node-id "scene/text")))
        (set-visible-layout! node-id "Landscape")
        (is (= "Testing Text" (gui-text node-id "scene/text"))))
      (testing "scene generation"
        (is (= {:width 1280 :height 720}
               (g/node-value node-id :scene-dims)))
        (set-visible-layout! node-id "Portrait")
        (is (= {:width 720 :height 1280}
               (g/node-value node-id :scene-dims)))))))

(deftest gui-legacy-alpha
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/legacy_alpha.gui")
          box (gui-node node-id "box")
          text (gui-node node-id "text")]
      (is (= 0.5 (g/node-value box :alpha)))
      (is (every? #(= 0.5 (g/node-value text %)) [:alpha :outline-alpha :shadow-alpha])))))

(deftest set-gui-layout
  (test-util/with-loaded-project
    (let [node-id (test-util/resource-node project "/gui/layouts.gui")
          gui-resource (g/node-value node-id :resource)
          context (handler/->context :workbench {:active-resource gui-resource :project project})
          options (test-util/handler-options :scene.set-gui-layout [context] nil)
          options-by-label (zipmap (map :label options) options)
          default-label (localization/message "gui.layout.default")]
      (is (= [default-label "Landscape"] (map :label options)))
      (is (= (get options-by-label default-label) (test-util/handler-state :scene.set-gui-layout [context] nil)))
      (g/set-property! node-id :visible-layout "Landscape")
      (is (= (get options-by-label "Landscape") (test-util/handler-state :scene.set-gui-layout [context] nil))))))

(deftest paste-gui-resource-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)
          scene (test-util/resource-node project "/gui/resources/button.gui")

          check!
          (fn check! [resource-name gui-resources-node-fn shape-name shape-resource-prop-kw expected-resource-choices]
            (testing (format "Pasting %s resource" resource-name)
              (let [resources-node (gui-resources-node-fn scene)
                    resource-node (gui-resource-node gui-resources-node-fn scene resource-name)
                    shape-node (gui-node scene shape-name)]
                (is (some? resources-node))
                (is (some? resource-node))
                (is (some? shape-node))
                (let [shape-resource-before (test-util/prop shape-node shape-resource-prop-kw)]
                  (with-open [_ (make-restore-point!)]
                    (test-util/outline-duplicate! project resources-node [0])
                    (is (= shape-resource-before (test-util/prop shape-node shape-resource-prop-kw))
                        "Shape should still refer to the original resource name.")
                    (is (= expected-resource-choices
                           (property-value-choices shape-node shape-resource-prop-kw))
                        "The pasted resource should get a unique name among the selectable resources."))))))]
      (check!
        "button_font" gui-fonts "text" :font
        ["button_font"
         "button_font1"])
      (check!
        "button_layer" gui-layers "box" :layer
        [""
         "button_layer"
         "button_layer1"])
      (check!
        "button_material" gui-materials "box" :material
        [""
         "button_material"
         "button_material1"])
      (check!
        "button_particlefx" gui-particlefx-resources "particlefx" :particlefx
        ["button_particlefx"
         "button_particlefx1"])
      (check!
        "button_spinescene" gui-spine-scenes "spine" :spine-scene
        ["button_spinescene"
         "button_spinescene1"])
      (check!
        "button_texture" gui-textures "box" :texture
        [""
         "button_texture/button_striped"
         "button_texture1/button_striped"]))))

(deftest rename-referenced-gui-resource
  (test-util/with-loaded-project
    (let [make-restore-point! #(test-util/make-system-reverter)
          scene (test-util/resource-node project "/gui_resources/gui_resources.gui")]
      (are [resource-id res-fn shape-id res-label new-name expected-name expected-choices]
        (testing (format "Renaming %s resource updates references" resource-id)
          (let [res-node (res-fn scene resource-id)
                shape-node (gui-node scene shape-id)]
            (is (some? res-node))
            (is (some? shape-node))
            (with-open [_ (make-restore-point!)]
              (g/set-property! res-node :name new-name)
              (is (= expected-name (g/node-value shape-node res-label)))
              (is (= expected-choices (property-value-choices shape-node res-label)))

              (testing "Reference remains updated after resource deletion"
                (g/delete-node! res-node)
                (is (= expected-name (g/node-value shape-node res-label)))))))
        "font" gui-font "text" :font "renamed_font" "renamed_font" ["renamed_font"]
        "layer" gui-layer "pie" :layer "renamed_layer" "renamed_layer" ["" "renamed_layer"]
        "texture" gui-texture "box" :texture "renamed_texture" "renamed_texture/particle_blob" ["" "renamed_texture/particle_blob"]
        "particlefx" gui-particlefx-resource "particlefx" :particlefx "renamed_particlefx" "renamed_particlefx" ["renamed_particlefx"]))))

(deftest rename-referenced-gui-resource-ignores-visible-layout
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)
          scene (project/get-resource-node project "/gui/resources/button.gui")
          font-node (gui-font scene "button_font")
          text-node (gui-node scene "text")]
      (with-open [_ (make-restore-point!)]
        (with-visible-layout! scene "Landscape"
          (g/set-property! font-node :name "button_font_renamed"))
        (is (= "button_font_renamed" (g/raw-property-value (g/now) text-node :font)))
        (is (not (contains? (g/node-value text-node :layout->prop->override) "")))))))

(deftest rename-referenced-gui-resource-in-template
  ;; Note: This test does not verify that override values in the outer scene
  ;; that refer to resources in the template scene are updated after the rename.
  ;; This is covered by template-layout-resource-rename-test below.
  (test-util/with-loaded-project
    (let [make-restore-point! #(test-util/make-system-reverter)
          template-scene (test-util/resource-node project "/gui_resources/gui_resources.gui")
          scene (test-util/resource-node project "/gui_resources/uses_gui_resources.gui")]
      (are [resource-id res-fn shape-id res-label new-name expected-name expected-choices expected-tmpl-choices]
        (let [tmpl-res-node (res-fn template-scene resource-id)
              tmpl-shape-node (gui-node template-scene shape-id)
              shape-node (gui-node scene (str "gui_resources/" shape-id))]
          (is (some? tmpl-res-node))
          (is (some? tmpl-shape-node))
          (is (some? shape-node))
          (testing (format "Renaming %s in template scene" resource-id)
            (with-open [_ (make-restore-point!)]
              (g/set-property! tmpl-res-node :name new-name)
              (is (= expected-name (g/node-value tmpl-shape-node res-label)))
              (is (= expected-name (g/node-value shape-node res-label)))
              (is (= expected-tmpl-choices (property-value-choices tmpl-shape-node res-label)))
              (is (= expected-choices (property-value-choices shape-node res-label)))
              (is (false? (g/property-overridden? shape-node res-label))))))
        "font" gui-font "text" :font "renamed_font" "renamed_font" ["renamed_font"] ["renamed_font"]
        "layer" gui-layer "pie" :layer "renamed_layer" "renamed_layer" [""] ["" "renamed_layer"]
        "texture" gui-texture "box" :texture "renamed_texture" "renamed_texture/particle_blob" ["" "renamed_texture/particle_blob"] ["" "renamed_texture/particle_blob"]
        "particlefx" gui-particlefx-resource "particlefx" :particlefx "renamed_particlefx" "renamed_particlefx" ["renamed_particlefx"] ["renamed_particlefx"]))))

(deftest rename-referenced-gui-resource-in-outer-scene
  (test-util/with-loaded-project
    (let [make-restore-point! #(test-util/make-system-reverter)
          template-scene (test-util/resource-node project "/gui_resources/gui_resources.gui")
          scene (test-util/resource-node project "/gui_resources/replaces_gui_resources.gui")]
      (are [resource-id res-fn shape-id res-label new-name expected-name expected-tmpl-name expected-choices]
        (let [res-node (res-fn scene (str "replaced_" resource-id))
              tmpl-res-node (res-fn template-scene resource-id)
              shape-node (gui-node scene (str "gui_resources/" shape-id))
              tmpl-shape-node (gui-node template-scene shape-id)
              tmpl-node (gui-node scene "gui_resources")]
          (is (some? res-node))
          (is (some? tmpl-res-node))
          (is (some? shape-node))
          (is (some? tmpl-shape-node))
          (testing (format "Renaming %s in outer scene" resource-id)
            (with-open [_ (make-restore-point!)]
              (g/set-property! res-node :name new-name)
              (is (= expected-tmpl-name (g/node-value tmpl-shape-node res-label)))
              (is (= expected-name (g/node-value shape-node res-label)))
              (is (= expected-choices (property-value-choices shape-node res-label)))

              (testing "Reference remains updated after resource deletion"
                (g/delete-node! res-node)
                (is (= expected-name (g/node-value shape-node res-label)))))))
        "font" gui-font "text" :font "renamed_font" "renamed_font" "font" ["font" "renamed_font"]
        "layer" gui-layer "pie" :layer "renamed_layer" "renamed_layer" "layer" ["" "renamed_layer"]
        "texture" gui-texture "box" :texture "renamed_texture" "renamed_texture/particle_blob" "texture/particle_blob" ["" "renamed_texture/particle_blob" "texture/particle_blob"]
        "particlefx" gui-particlefx-resource "particlefx" :particlefx "renamed_particlefx" "renamed_particlefx" "particlefx" ["particlefx" "renamed_particlefx"]))))

(defn- add-font! [scene name resource]
  (first
    (g/tx-nodes-added
      (g/transact
        (gui/add-font scene (g/node-value scene :fonts-node) resource name)))))

(defn- add-layer! [scene name index]
  (first
    (g/tx-nodes-added
      (g/transact
        (gui/add-layer scene (g/node-value scene :layers-node) name index nil)))))

(defn- add-texture! [scene name resource]
  (first
    (g/tx-nodes-added
      (g/transact
        (gui/add-texture scene (g/node-value scene :textures-node) resource name)))))

(defn- add-particlefx-resource! [scene name resource]
  (first
    (g/tx-nodes-added
      (g/transact
        (gui/add-particlefx-resource scene (g/node-value scene :particlefx-resources-node) resource name)))))

;; Verifies cold layer and texture metadata requests, including template
;; inheritance, do not compile fonts or allocate preview textures.
(deftest gui-basic-metadata-does-not-evaluate-fonts-or-preview-textures
  (test-util/with-loaded-project
    (doseq [[scene-path box-id] [["/gui/scene.gui" "box"]
                                 ["/gui/super_scene.gui" "scene/box"]
                                 ["/fonts/vector_preview.gui" "clip"]]]
      (let [scene (test-util/resource-node project scene-path)
            box (gui-node scene box-id)]
        (add-layer! scene "validation-layer" 0)
        (prop! box :layer "validation-layer")
        (add-texture! scene "validation-atlas" (workspace/find-resource workspace "/gui/gui.atlas"))
        (doseq [output [:layer-index :basic-gui-scene-info]]
          (testing [scene-path output]
            (let [evaluated-labels (atom #{})
                  tracer (fn trace-evaluation [state _node-id _output-type label]
                           (when (= :begin state)
                             (swap! evaluated-labels conj label)))]
              (g/clear-system-cache!)
              (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:tracer tracer})]
                (let [value (g/node-value box output evaluation-context)]
                  (case output
                    :layer-index (is (integer? value))
                    :basic-gui-scene-info (is (= 0 (get-in value [:texture-page-counts "validation-atlas/particle_blob"]))))))
              (is (contains? @evaluated-labels :basic-gui-scene-info))
              (doseq [costly-output [:font-map :font-data :costly-gui-scene-info :gpu-texture :vector-textures]]
                (is (not (contains? @evaluated-labels costly-output)) (str costly-output))))))))))

;; Verifies GUI build validation, including templates and vector fonts, does not
;; compile preview fonts or allocate textures through text node dependencies.
(deftest gui-build-validation-does-not-evaluate-preview-textures
  (test-util/with-loaded-project
    (test-util/set-setting! (test-util/resource-node project "/game.project") ["shader" "exclude_gles_sm100"] true)
    (doseq [scene-path ["/gui/scene.gui" "/gui/super_scene.gui" "/fonts/vector_preview.gui"]]
      (testing scene-path
        (let [scene (test-util/resource-node project scene-path)
              evaluated-labels (atom #{})
              tracer (fn trace-evaluation [state _node-id _output-type label]
                       (when (= :begin state)
                         (swap! evaluated-labels conj label)))]
          (add-texture! scene "validation-atlas" (workspace/find-resource workspace "/gui/gui.atlas"))
          (g/clear-system-cache!)
          (g/with-evaluation-context [evaluation-context (g/make-evaluation-context {:tracer tracer})]
            (is (vector? (build/resolve-node-dependencies scene project evaluation-context))))
          (is (contains? @evaluated-labels :markup-error))
          (is (not (contains? @evaluated-labels :font-map)))
          (is (not (contains? @evaluated-labels :costly-gui-scene-info)))
          (is (not (contains? @evaluated-labels :font-data)))
          (is (not (contains? @evaluated-labels :gpu-texture))))))))

;; Keeps text property controls usable when scene metadata fails, without hiding
;; the diagnostics that must still block the build.
(deftest gui-text-properties-handle-font-style-info-errors
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/fonts/vector_preview.gui")
          text-node (gui-node scene "text")]
      (g/mark-defective! scene (g/error-fatal "Unavailable GUI scene metadata"))
      (let [node-properties (g/node-value text-node :_properties)
            coalesced-properties (:properties (properties/coalesce [node-properties]))]
        (is (g/error-value? (g/node-value text-node :font-style-info)))
        (is (= :choicebox (get-in coalesced-properties [:style :edit-type :type])))
        (is (= [["" ""] ["default" "(default)"]]
               (get-in coalesced-properties [:style :edit-type :options])))
        (is (not (contains? coalesced-properties :font-size)))
        (is (g/error-fatal? (get-in node-properties [:properties :style :error])))
        (is (g/error-fatal? (g/node-value text-node :own-build-errors)))))))

;; Invalid vector sizes must block GUI builds in every layout, using each
;; layout's effective font.
(deftest vector-font-size-validation-blocks-build
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/fonts/vector_preview.gui")
          text-node (gui-node scene "text")]
      (test-util/set-setting! (test-util/resource-node project "/game.project") ["shader" "exclude_gles_sm100"] true)
      (add-font! scene "sdf" (workspace/find-resource workspace "/builtins/fonts/default.font"))
      (doseq [size [0.0 -1.0]]
        (prop! text-node :font-size size)
        (is (g/error-fatal? (test-util/prop-error text-node :font-size)))
        (is (true? (g/error-fatal? (build/resolve-node-dependencies scene project)))))
      (prop! text-node :font-size 32.0)
      (is (nil? (test-util/prop-error text-node :font-size)))
      (is (not (g/error? (build/resolve-node-dependencies scene project))))

      (testing "Invalid sizes in inactive layouts still block builds."
        (add-layout! project app-view scene "Landscape")
        (with-visible-layout! scene "Landscape"
          (prop! text-node :font-size 0.0)
          (is (g/error-fatal? (test-util/prop-error text-node :font-size))))
        (is (= 32.0 (prop text-node :font-size)))
        (is (nil? (test-util/prop-error text-node :font-size)))
        (is (true? (g/error-fatal? (build/resolve-node-dependencies scene project)))))

      (testing "A layout using an SDF font ignores its hidden size."
        (with-visible-layout! scene "Landscape"
          (prop! text-node :font "sdf")
          (is (nil? (test-util/prop-error text-node :font-size))))
        (is (not (g/error? (build/resolve-node-dependencies scene project)))))

      (testing "A vector font override validates size even when the base uses an SDF font."
        (prop! text-node :font "sdf")
        (prop! text-node :font-size 0.0)
        (with-visible-layout! scene "Landscape"
          (prop! text-node :font "vector"))
        (is (nil? (test-util/prop-error text-node :font-size)))
        (is (true? (g/error-fatal? (build/resolve-node-dependencies scene project))))
        (with-visible-layout! scene "Landscape"
          (prop! text-node :font-size 32.0))
        (is (not (g/error? (build/resolve-node-dependencies scene project))))))))

(deftest introduce-missing-referenced-gui-resource
  (test-util/with-loaded-project
    (let [[workspace project _app-view] (test-util/setup!)
          make-restore-point! #(test-util/make-system-reverter)
          scene (test-util/resource-node project "/gui_resources/broken_gui_resources.gui")
          shapes {:box (gui-node scene "box")
                  :pie (gui-node scene "pie")
                  :text (gui-node scene "text")
                  :particlefx (gui-node scene "particlefx")}]
      (is (every? (comp some? val) shapes))

      (testing "Introduce missing referenced font"
        (with-open [_ (make-restore-point!)]
          (let [font-path "/fonts/highscore.font"
                font-resource (test-util/resource workspace font-path)
                font-resource-node (test-util/resource-node project font-path)
                after-font-data (g/node-value font-resource-node :font-data)]
            (is (not= after-font-data (g/node-value (:text shapes) :font-data)))
            (add-font! scene (g/node-value (:text shapes) :font) font-resource)
            (is (= after-font-data (g/node-value (:text shapes) :font-data))))))

      (testing "Introduce missing referenced layer"
        (with-open [_ (make-restore-point!)]
          (is (nil? (g/node-value (:pie shapes) :layer-index)))
          (add-layer! scene (g/node-value (:pie shapes) :layer) 0)
          (is (= 0 (g/node-value (:pie shapes) :layer-index)))))

      (testing "Introduce missing referenced texture"
        (with-open [_ (make-restore-point!)]
          (let [texture-path "/gui/gui.atlas"
                texture-resource (test-util/resource workspace texture-path)
                texture-resource-node (test-util/resource-node project texture-path)
                [missing-texture-name anim-name] (str/split (g/node-value (:box shapes) :texture) #"/")
                after-anim-data (get (g/node-value texture-resource-node :anim-data) anim-name)]
            (is (string? (not-empty missing-texture-name)))
            (is (string? (not-empty anim-name)))
            (is (some? after-anim-data))
            (is (not= after-anim-data (g/node-value (:box shapes) :anim-data)))
            (add-texture! scene missing-texture-name texture-resource)
            (is (= after-anim-data (g/node-value (:box shapes) :anim-data))))))

      (testing "Introduce missing referenced particlefx"
        (with-open [_ (make-restore-point!)]
          (let [particlefx-path "/particlefx/default.particlefx"
                particlefx-resource (test-util/resource workspace particlefx-path)
                particlefx-resource-node (test-util/resource-node project particlefx-path)]
            (is (nil? (g/node-value (:particlefx shapes) :source-scene)))
            (add-particlefx-resource! scene (g/node-value (:particlefx shapes) :particlefx) particlefx-resource)
            (is (some? (g/node-value (:particlefx shapes) :source-scene)))))))))

(deftest introduce-missing-referenced-gui-resource-in-template
  (test-util/with-loaded-project
    (let [[workspace project _app-view] (test-util/setup!)
          make-restore-point! #(test-util/make-system-reverter)
          template-scene (test-util/resource-node project "/gui_resources/broken_gui_resources.gui")
          template-shapes {:box (gui-node template-scene "box")
                           :pie (gui-node template-scene "pie")
                           :text (gui-node template-scene "text")
                           :particlefx (gui-node template-scene "particlefx")}
          scene (test-util/resource-node project "/gui_resources/uses_broken_gui_resources.gui")
          shapes {:box (gui-node scene "gui_resources/box")
                  :pie (gui-node scene "gui_resources/pie")
                  :text (gui-node scene "gui_resources/text")
                  :particlefx (gui-node scene "gui_resources/particlefx")}]
      (is (every? (comp some? val) template-shapes))
      (is (every? (comp some? val) shapes))

      (testing "Introduce missing referenced font in template scene"
        (with-open [_ (make-restore-point!)]
          (let [font-path "/fonts/highscore.font"
                font-resource (test-util/resource workspace font-path)
                font-resource-node (test-util/resource-node project font-path)
                after-font-data (g/node-value font-resource-node :font-data)]
            (is (not= after-font-data (g/node-value (:text template-shapes) :font-data)))
            (is (not= after-font-data (g/node-value (:text shapes) :font-data)))
            (add-font! template-scene (g/node-value (:text template-shapes) :font) font-resource)
            (is (= after-font-data (g/node-value (:text template-shapes) :font-data)))
            (is (= after-font-data (g/node-value (:text shapes) :font-data))))))

      (testing "Introduce missing referenced layer in template scene"
        (with-open [_ (make-restore-point!)]
          (let [template-pie (:pie template-shapes)
                imported-pie (:pie shapes)
                template-layer (g/node-value template-pie :layer)]
            (is (= template-layer (g/node-value imported-pie :layer))) ; Layer property is inherited from template.
            (is (nil? (g/node-value template-pie :layer-index)))
            (is (nil? (g/node-value imported-pie :layer-index)))
            (add-layer! template-scene template-layer 0)
            (is (= 0 (g/node-value template-pie :layer-index)))
            (is (nil? (g/node-value imported-pie :layer-index))) ; Layers are isolated between scenes. The imported pie inherits the layer property, but there is still no matching layer in its scene.
            (add-layer! scene template-layer 0)
            (is (= 0 (g/node-value imported-pie :layer-index))))))

      (testing "Introduce missing referenced texture in template scene"
        (with-open [_ (make-restore-point!)]
          (let [texture-path "/gui/gui.atlas"
                texture-resource (test-util/resource workspace texture-path)
                texture-resource-node (test-util/resource-node project texture-path)
                [missing-texture-name anim-name] (str/split (g/node-value (:box template-shapes) :texture) #"/")
                after-anim-data (get (g/node-value texture-resource-node :anim-data) anim-name)]
            (is (string? (not-empty missing-texture-name)))
            (is (string? (not-empty anim-name)))
            (is (some? after-anim-data))
            (is (not= after-anim-data (g/node-value (:box template-shapes) :anim-data)))
            (is (not= after-anim-data (g/node-value (:box shapes) :anim-data)))
            (add-texture! template-scene missing-texture-name texture-resource)
            (is (= after-anim-data (g/node-value (:box template-shapes) :anim-data)))
            (is (= after-anim-data (g/node-value (:box shapes) :anim-data))))))

      (testing "Introduce missing referenced particlefx in template scene"
        (with-open [_ (make-restore-point!)]
          (let [particlefx-path "/particlefx/default.particlefx"
                particlefx-resource (test-util/resource workspace particlefx-path)
                particlefx-resource-node (test-util/resource-node project particlefx-path)]
            (is (nil? (g/node-value (:particlefx template-shapes) :source-scene)))
            (is (nil? (g/node-value (:particlefx shapes) :source-scene)))
            (add-particlefx-resource! template-scene (g/node-value (:particlefx template-shapes) :particlefx) particlefx-resource)
            (is (some? (g/node-value (:particlefx template-shapes) :source-scene)))
            (is (some? (g/node-value (:particlefx shapes) :source-scene)))))))))

(defn- outline-order [parent]
  ;; tree-seq does a pre-order traversal of the nodes. Sibling nodes will get mapped to
  ;; increasing indices/ordinals.
  (zipmap (map :label (tree-seq :children :children (g/node-value parent :node-outline)))
          (range)))

(defn- save-order [scene]
  (let [save-value (g/node-value scene :save-value)]
    (zipmap (map :id (:nodes save-value)) (range))))

(defn- build-order [scene]
  (let [pb (-> (g/node-value scene :build-targets) (get 0) :user-data :pb)]
    (zipmap (map :id (:nodes pb)) (range))))

(defmacro check-order [scene rel lhs-label rhs-label]
  `(let [~'outline-order (outline-order (g/node-value ~scene :node-tree))
         ~'save-order (save-order ~scene)
         ~'build-order (build-order ~scene)]
     (is (~rel (~'outline-order ~lhs-label) (~'outline-order ~rhs-label)))
     (is (~rel (~'save-order ~lhs-label) (~'save-order ~rhs-label)))
     (is (~rel (~'build-order ~lhs-label) (~'build-order ~rhs-label)))))

(defn move-child-node! [node-id offset]
  (#'gui/move-child-node! node-id offset))

(defn- scene-gui-node-map [scene]
  (g/node-value scene :node-ids))

(deftest reorder-child-nodes
  ;; /gui/reorder.gui
  ;; .
  ;; ├── box1
  ;; │   ├── text1
  ;; │   └── text2
  ;; └── box2
  (test-util/with-loaded-project
    (let [[workspace project _] (test-util/setup!)
          scene (project/get-resource-node project "/gui/reorder.gui")
          id-map (scene-gui-node-map scene)]

      (check-order scene < "box1" "box2")
      (check-order scene < "text1" "text2")

      ;; move up box2
      (move-child-node! (id-map "box2") -1)
      (check-order scene < "box2" "box1")

      ;; move up box1 (restore order)
      (move-child-node! (id-map "box1") -1)
      (check-order scene < "box1" "box2")

      ;; move up text2
      (move-child-node! (id-map "text2") -1)
      (check-order scene < "text2" "text1")

      ;; move up text1 (restore order)
      (move-child-node! (id-map "text1") -1)
      (check-order scene < "text1" "text2")

      ;; move down box1
      (move-child-node! (id-map "box1") 1)
      (check-order scene < "box2" "box1")

      ;; move down box2 (restore order)
      (move-child-node! (id-map "box2") 1)
      (check-order scene < "box1" "box2")

      ;; move down text1
      (move-child-node! (id-map "text1") 1)
      (check-order scene < "text2" "text1")

      ;; move-down text2 (restore order)
      (move-child-node! (id-map "text2") 1)
      (check-order scene < "text1" "text2"))))

(deftest reordering-does-not-wipe-layout-overrides
  (test-util/with-loaded-project
    (let [make-restore-point! #(test-util/make-system-reverter)
          scene (project/get-resource-node project "/gui/reorder.gui")
          id-map (scene-gui-node-map scene)
          layouts (g/node-feeding-into scene :layout-names)
          [landscape portrait] (map gt/source-id (g/inputs (g/now) layouts :names))]

      ;; sanity
      (is (= "Landscape" (g/node-value landscape :name)))
      (is (= "Portrait" (g/node-value portrait :name)))

      (with-visible-layout! scene ""
        (is (= [0.0 0.0 0.0] (g/node-value (id-map "box1") :position)))
        (is (= [0.0 0.0 0.0] (g/node-value (id-map "box2") :position)))
        (is (= [-45.0 0.0 0.0] (g/node-value (id-map "text1") :position)))
        (is (= [45.0 0.0 0.0] (g/node-value (id-map "text2") :position))))

      ;; before move
      (with-visible-layout! scene "Landscape"
        (is (= [300.0 400.0 0.0] (g/node-value (id-map "box1") :position)))
        (is (= [1000.0 400.0 0.0] (g/node-value (id-map "box2") :position)))
        (is (= [45.0 0.0 0.0] (g/node-value (id-map "text1") :position))) ;; text1 & text2 swapped places in landscape vs default layout
        (is (= [-45.0 0.0 0.0] (g/node-value (id-map "text2") :position))))

      (with-visible-layout! scene "Portrait"
        (is (= [360.0 900.0 0.0] (g/node-value (id-map "box1") :position)))
        (is (= [360.0 350.0 0.0] (g/node-value (id-map "box2") :position)))
        (is (= [0.0 -45.0 0.0] (g/node-value (id-map "text1") :position))) ;; text1 & text2 vertically stacked in portrait
        (is (= [0.0 45.0 0.0] (g/node-value (id-map "text2") :position))))

      ;; reordering nodes should not change overrides for the layouts at all
      (doseq [layout-during-reorder ["" "Landscape" "Portrait"]]
        (with-open [_ (make-restore-point!)]
          (with-visible-layout! scene layout-during-reorder
            (move-child-node! (id-map "box2") -1)
            (move-child-node! (id-map "text1") 1))

          (with-visible-layout! scene ""
            (is (= [0.0 0.0 0.0] (g/node-value (id-map "box1") :position)))
            (is (= [0.0 0.0 0.0] (g/node-value (id-map "box2") :position)))
            (is (= [-45.0 0.0 0.0] (g/node-value (id-map "text1") :position)))
            (is (= [45.0 0.0 0.0] (g/node-value (id-map "text2") :position))))

          (with-visible-layout! scene "Landscape"
            (is (= [300.0 400.0 0.0] (g/node-value (id-map "box1") :position)))
            (is (= [1000.0 400.0 0.0] (g/node-value (id-map "box2") :position)))
            (is (= [45.0 0.0 0.0] (g/node-value (id-map "text1") :position)))
            (is (= [-45.0 0.0 0.0] (g/node-value (id-map "text2") :position))))

          (with-visible-layout! scene "Portrait"
            (is (= [360.0 900.0 0.0] (g/node-value (id-map "box1") :position)))
            (is (= [360.0 350.0 0.0] (g/node-value (id-map "box2") :position)))
            (is (= [0.0 -45.0 0.0] (g/node-value (id-map "text1") :position)))
            (is (= [0.0 45.0 0.0] (g/node-value (id-map "text2") :position)))))))))

(def ^:private template-layout-gui-scene-proj-paths
  ["/gui/template_layout/button.gui"
   "/gui/template_layout/button_l.gui"
   "/gui/template_layout/button_lp.gui"
   "/gui/template_layout/panel_button.gui"
   "/gui/template_layout/panel_button_l.gui"
   "/gui/template_layout/panel_button_lp.gui"
   "/gui/template_layout/panel_l_button.gui"
   "/gui/template_layout/panel_l_button_l.gui"
   "/gui/template_layout/panel_l_button_lp.gui"
   "/gui/template_layout/panel_lp_button.gui"
   "/gui/template_layout/panel_lp_button_l.gui"
   "/gui/template_layout/panel_lp_button_lp.gui"])

(deftest data-unaffected-by-visible-layout
  (test-util/with-loaded-project "test/resources/gui_project"
    (doseq [proj-path template-layout-gui-scene-proj-paths]
      (testing proj-path
        (let [scene (project/get-resource-node project proj-path)

              scene-output-permutations
              (coll/into-> ["" "Landscape" "Portrait"] []
                (map (fn [layout]
                       (with-visible-layout! scene layout
                         (g/with-auto-evaluation-context evaluation-context
                           (coll/into-> [:build-targets :save-value] {}
                             (map (fn [output-label]
                                    (let [output-value (g/valid-node-value scene output-label evaluation-context)]
                                      (assert (some? output-value))
                                      (pair output-label output-value)))))))))
                (distinct))]

          (is (= [(first scene-output-permutations)] scene-output-permutations)
              "Changing the visible layout should not affect the data."))))))

(defn- override-node-desc? [node-desc]
  (or (:template-node-child node-desc)
      (str/includes? (:id node-desc) "/")))

(defn- make-displayed-layout->node->data [gui-scene-node-id data-fn]
  {:pre [(g/node-id? gui-scene-node-id)
         (ifn? data-fn)]}
  (let [layout-names (cons "" (g/node-value gui-scene-node-id :layout-names))
        gui-node-name->node-id (g/node-value gui-scene-node-id :node-ids)]
    (coll/into-> layout-names (sorted-map)
      (map (fn [layout-name]
             (with-visible-layout! gui-scene-node-id layout-name
               (g/with-auto-evaluation-context evaluation-context
                 (pair (if (str/blank? layout-name) "Default" layout-name)
                       (coll/into-> gui-node-name->node-id (sorted-map)
                         (keep (fn [[gui-node-name gui-node-id]]
                                 (let [data (data-fn gui-node-id evaluation-context)]
                                   (when (coll/not-empty data)
                                     (pair gui-node-name data))))))))))))))

(defn- make-visibly-overridden-layout->node->props [gui-scene-node-id]
  (make-displayed-layout->node->data
    gui-scene-node-id
    (fn data-fn [gui-node-id evaluation-context]
      (->> (g/valid-node-value gui-node-id :_properties evaluation-context)
           (vector)
           (properties/coalesce)
           (:properties)
           (into
             (if (:outline-overridden? (g/valid-node-value gui-node-id :node-outline evaluation-context))
               #{:node-outline}
               #{})
             (keep (fn [[prop-kw coalesced-property]]
                     (when (properties/overridden? coalesced-property)
                       prop-kw))))))))

(defn- make-displayed-layout->node->prop->value [gui-scene-node-id]
  (make-displayed-layout->node->data
    gui-scene-node-id
    (fn data-fn [gui-node-id {:keys [basis-ref] :as evaluation-context}]
      (let [node-type (g/node-type* @basis-ref gui-node-id)
            prop-labels (g/declared-property-labels node-type)
            prop->default (in/defaults node-type)]
        (coll/into-> prop-labels (sorted-map)
          (remove #{:child-index :custom-type :generated-id :id :layout->prop->override :template :type})
          (keep (fn [prop-label]
                  (let [default-value (prop->default prop-label)
                        prop-value (g/node-value gui-node-id prop-label evaluation-context)]
                    (when (not= default-value prop-value)
                      (pair prop-label prop-value))))))))))

(defn- make-node->field->value [node-descs override-node-desc? node-desc-fn]
  (coll/into-> node-descs (sorted-map)
    (keep (fn [node-desc]
            (when-some [field->value (node-desc-fn node-desc (override-node-desc? node-desc))]
              (pair (:id node-desc) field->value))))))

(defn- make-layout->node->field->value [scene-desc node-desc-fn]
  (coll/into->
    (:layouts scene-desc)
    (sorted-map "Default" (make-node->field->value (:nodes scene-desc) override-node-desc? node-desc-fn))
    (map (fn [layout-desc]
           (let [layout-name (:name layout-desc)]
             (pair (if (str/blank? layout-name) "Default" layout-name)
                   (make-node->field->value (:nodes layout-desc) fn/constantly-true node-desc-fn)))))))

(defn- make-built-layout->node->field->value [gui-scene-node-id]
  (let [build-targets (g/valid-node-value gui-scene-node-id :build-targets)
        scene-desc (get-in build-targets [0 :user-data :pb])]
    (make-layout->node->field->value
      scene-desc
      (fn node-desc-fn [node-desc _is-override-node-desc]
        (dissoc node-desc :custom-type :id :type)))))

(defn- make-saved-layout->node->field->value [gui-scene-node-id]
  (let [scene-desc (g/valid-node-value gui-scene-node-id :save-value)]
    (make-layout->node->field->value
      scene-desc
      (fn node-desc-fn [node-desc is-override-node-desc]
        (if-not is-override-node-desc
          (dissoc node-desc :custom-type :id :overridden-fields :template-node-child :type)
          (reduce (fn [clean-node-desc overridden-pb-field-index]
                    (let [overridden-pb-field (gui/pb-field-index->pb-field overridden-pb-field-index)]
                      (assoc clean-node-desc
                        overridden-pb-field (get node-desc overridden-pb-field (protobuf/default Gui$NodeDesc overridden-pb-field)))))
                  (select-keys node-desc [:parent])
                  (:overridden-fields node-desc)))))))

(defn- saved-node-desc-custom-property-value [node-desc custom-property-id value-field]
  (coll/some
    (fn [custom-property]
      (when (= custom-property-id (:id custom-property))
        (value-field custom-property)))
    (:custom-properties node-desc)))

(defn- saved-node-desc-resource-field-values [node-desc]
  (let [spine-scene (saved-node-desc-custom-property-value node-desc "spine_scene" :string)]
    (cond-> (select-keys node-desc [:font :layer :material :particlefx :texture])
      spine-scene
      (assoc :spine-scene spine-scene))))

(deftest custom-gui-custom-properties-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (register-test-gui-extensions workspace)
    (let [gui-resource (test-util/make-resource!
                         workspace
                         "/custom_virtual_properties.gui"
                         {:nodes [{:type :type-custom
                                   :custom-type-name "TestCustom"
                                   :id "custom"
                                   :custom-properties [{:id "test_number"
                                                        :type :type-number
                                                        :number 2.0}]}]
                          :layouts [{:name "Landscape"
                                     :nodes [{:type :type-custom
                                              :custom-type-name "TestCustom"
                                              :id "custom"
                                              :custom-properties [{:id "test_number"
                                                                   :type :type-number
                                                                   :number 1.0}]}]}]})]
      (workspace/resource-sync! workspace)
      (let [gui-scene (test-util/resource-node project gui-resource)
            custom-node (gui-node gui-scene "custom")]
        (testing "Properties panel exposes custom properties as real graph properties."
          (let [properties (:properties (g/node-value custom-node :_properties))]
            (is (= 2.0 (prop custom-node :test-number)))
            (is (= 2.0 (:test-number (test-custom-property-values custom-node))))
            (is (contains? properties :test-number))
            (is (contains? properties :test-dash))
            (is (contains? properties :test-underscore))
            (is (contains? properties :test-slash))
            (is (contains? properties :test-colon))
            (is (not (contains? properties :custom-properties)))))

        (testing "Editor scripts use graph property names with regular snake_case conversion."
          (g/with-auto-evaluation-context evaluation-context
            (is (= 0.0 ((ext-graph/ext-value-getter custom-node "test_slash" project evaluation-context))))
            (is (= 0.0 ((ext-graph/ext-value-getter custom-node "test_colon" project evaluation-context))))
            (is (= 0.0 ((ext-graph/ext-value-getter custom-node "Landscape:test_slash" project evaluation-context))))
            (is (= 0.0 ((ext-graph/ext-value-getter custom-node "Landscape:test_colon" project evaluation-context))))))

        (testing "Default-valued layout overrides are retained on load."
          (with-visible-layout! gui-scene "Landscape"
            (is (= 1.0 (prop custom-node :test-number)))
            (is (test-util/prop-overridden? custom-node :test-number))))

        (testing "Changing visible layout does not affect custom-property save/build output."
          (let [default-output (with-visible-layout! gui-scene ""
                                 {:save-value (g/node-value gui-scene :save-value)
                                  :build-pb (get-in (g/valid-node-value gui-scene :build-targets)
                                                    [0 :user-data :pb])})

                landscape-output (with-visible-layout! gui-scene "Landscape"
                                   {:save-value (g/node-value gui-scene :save-value)
                                    :build-pb (get-in (g/valid-node-value gui-scene :build-targets)
                                                      [0 :user-data :pb])})]
            (is (= default-output landscape-output))))

        (testing "Default layout edits update nested graph storage."
          (prop! custom-node :test-number 3.0)
          (is (= {:test-hash ""
                  :test-dash 0.0
                  :test-colon 0.0
                  :test-number 3.0
                  :test-quat [0.0 0.0 0.0 1.0]
                  :test-resource ""
                  :test-underscore 0.0
                  :test-vector3 [0.0 0.0 0.0]
                  :test-vector4 [0.0 0.0 0.0 0.0]
                  :test-slash 0.0}
                 (test-custom-property-values custom-node))))

        (testing "Default-valued layout overrides are saved per id."
          (with-visible-layout! gui-scene "Landscape"
            (prop! custom-node :test-number 1.0)
            (is (= 1.0 (prop custom-node :test-number)))
            (is (test-util/prop-overridden? custom-node :test-number)))
          (let [saved-layout-node (-> (g/node-value gui-scene :save-value) :layouts first :nodes first)]
            (is (not (contains? saved-layout-node :overridden-fields)))
            (is (= 1.0 (saved-node-desc-custom-property-value saved-layout-node "test_number" :number)))))

        (testing "Editor scripts can list, set, and reset custom properties by id."
          (g/with-auto-evaluation-context evaluation-context
            (let [rt (rt/make)
                  default-setter (ext-graph/ext-lua-value-setter custom-node "test_number" rt project evaluation-context)
                  layout-setter (ext-graph/ext-lua-value-setter custom-node "Landscape:test_number" rt project evaluation-context)]
              (is (coll/any? #(= "test_number" %) (ext-graph/ext-readable-properties custom-node project evaluation-context)))
              (is (coll/any? #(= "Landscape:test_number" %) (ext-graph/ext-readable-properties custom-node project evaluation-context)))
              (g/transact (default-setter (rt/->varargs 4.0)))
              (g/transact (layout-setter (rt/->varargs 5.0)))
              (let [layout-resetter (((deref #'ext-graph/ext-property-resetter) :editor.gui/GuiNode)
                                     custom-node
                                     "Landscape:test_number"
                                     evaluation-context)]
                (g/transact (layout-resetter)))))
          (g/with-auto-evaluation-context evaluation-context
            (is (= 4 ((ext-graph/ext-value-getter custom-node "test_number" project evaluation-context))))
            (is (= 4 ((ext-graph/ext-value-getter custom-node "Landscape:test_number" project evaluation-context))))))))))

(deftest custom-gui-template-override-transfer-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (register-test-gui-extensions workspace)
    (let [source-gui-resource (test-util/make-resource!
                                workspace
                                "/custom_template_source.gui"
                                {:nodes [{:type :type-custom
                                          :custom-type-name "TestCustom"
                                          :id "custom"
                                          :custom-properties [{:id "test_number"
                                                               :type :type-number
                                                               :number 2.0}]}]})
          referencing-gui-resource (test-util/make-resource!
                                     workspace
                                     "/custom_template_referencing.gui"
                                     {:nodes [{:type :type-template
                                               :id "template"
                                               :template "/custom_template_source.gui"}]})]
      (workspace/resource-sync! workspace)
      (let [source-gui-scene (test-util/resource-node project source-gui-resource)
            referencing-gui-scene (test-util/resource-node project referencing-gui-resource)
            source-node (gui-node source-gui-scene "custom")
            override-node (gui-node referencing-gui-scene "template/custom")]
        (prop! override-node :test-number 7.0)
        (is (= 7.0 (prop override-node :test-number)))
        (is (test-util/prop-overridden? override-node :test-number))
        (g/with-auto-evaluation-context evaluation-context
          (let [source-prop-infos-by-prop-kw (properties/transferred-properties override-node #{:test-number} evaluation-context)
                transfer-overrides-plan (-> (properties/pull-up-overrides-plan-alternatives override-node source-prop-infos-by-prop-kw evaluation-context)
                                            first)]
            (is (properties/can-transfer-overrides? transfer-overrides-plan))
            (properties/transfer-overrides! transfer-overrides-plan)))
        (is (= 7.0 (prop source-node :test-number)))
        (is (= 7.0 (prop override-node :test-number)))
        (is (not (test-util/prop-overridden? override-node :test-number)))
        (let [saved-source-node (-> (g/node-value source-gui-scene :save-value) :nodes first)
              saved-override-node (-> (g/node-value referencing-gui-scene :save-value) :nodes first)]
          (is (= 7.0 (saved-node-desc-custom-property-value saved-source-node "test_number" :number)))
          (is (not (contains? saved-override-node :custom-properties)))
          (is (not (contains? saved-override-node :overridden-fields))))))))

;; Mirrors GuiBuilderTest.testTemplateCustomPropertyOverridePreservesBaseProperties.
;; A sparse template override of one custom property must preserve other non-default base custom properties.
(deftest custom-gui-template-custom-property-override-preserves-base-properties-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (register-test-gui-extensions workspace)
    (test-util/make-resource!
      workspace
      "/custom_template_source.gui"
      {:nodes [{:type :type-custom
                :custom-type-name "TestCustom"
                :id "custom"
                :custom-properties [{:id "test_hash"
                                     :type :type-hash
                                     :string "base_hash"}
                                    {:id "test_number"
                                     :type :type-number
                                     :number 2.0}]}]})
    (test-util/make-resource!
      workspace
      "/custom_template_referencing.gui"
      {:nodes [{:type :type-template
                :id "template"
                :template "/custom_template_source.gui"}]})
    (workspace/resource-sync! workspace)
    (let [referencing-gui-scene (project/get-resource-node project "/custom_template_referencing.gui")]
      (prop! (gui-node referencing-gui-scene "template/custom") :test-number 7.0)
      (let [built-custom-properties (-> (g/valid-node-value referencing-gui-scene :build-targets)
                                        (get-in [0 :user-data :pb :nodes])
                                        (->> (coll/first-where #(= "template/custom" (:id %))))
                                        :custom-properties)]
        (is (= (murmur/hash64 "base_hash")
               (:hash (coll/first-where #(= (murmur/hash64 "test_hash") (:id-hash %))
                                        built-custom-properties))))
        (is (= 7.0
               (:number (coll/first-where #(= (murmur/hash64 "test_number") (:id-hash %))
                                          built-custom-properties))))))))

;; Reloading a template after registering a custom type must leave its unchanged
;; parent able to save, reload and build overridden custom properties.
(deftest gui-template-reload-after-registration-test
  (test-util/with-scratch-project "test/resources/empty_project"
    (test-util/make-resource! workspace "/source.gui" {:nodes [{:type :type-box :id "box"}]})
    (test-util/make-resource! workspace "/parent.gui"
                              {:nodes [{:type :type-template :id "template" :template "/source.gui"}]})
    (workspace/resource-sync! workspace)
    (let [parent (test-util/resource-node project "/parent.gui")
          source (test-util/resource-node project "/source.gui")]
      (g/transact
        (gui/register-custom-node-type-info
          workspace
          {:node-type TestCustomGuiNode
           :display-name "Test Custom"
           :custom-type-name "TestCustom"
           :icon "icons/32/Icons_40-GUI-Box-node.png"
           :defaults gui/shape-base-node-defaults}))
      (test-util/write-file-resource! workspace "/source.gui"
        {:nodes [{:type :type-custom
                  :custom-type-name "TestCustom"
                  :id "custom"
                  :custom-properties [{:id "test_number"
                                       :type :type-number
                                       :number 17.0}]}]})
      (workspace/resource-sync! workspace)
      (is (= parent (test-util/resource-node project "/parent.gui")))
      (is (not= source (test-util/resource-node project "/source.gui")))
      (prop! (gui-node parent "template/custom") :test-number 23.0)
      (let [saved (g/valid-node-value parent :save-value)
            saved-node (coll/first-where #(= "template/custom" (:id %)) (:nodes saved))
            built-node (coll/first-where #(= "template/custom" (:id %))
                                         (get-in (g/valid-node-value parent :build-targets) [0 :user-data :pb :nodes]))]
        (is (= 23.0 (saved-node-desc-custom-property-value saved-node "test_number" :number)))
        (is (= (murmur/hash32 "TestCustom") (:custom-type built-node)))
        (is (= 23.0 (:number (coll/first-where #(= (murmur/hash64 "test_number") (:id-hash %))
                                               (:custom-properties built-node)))))
        (test-util/write-file-resource! workspace "/parent.gui" saved)
        (workspace/resource-sync! workspace)
        (let [reloaded-parent (test-util/resource-node project "/parent.gui")]
          (is (not= parent reloaded-parent))
          (is (= 23.0 (prop (gui-node reloaded-parent "template/custom") :test-number))))))))

;; Template Add menus must use current registrations whether the parent or the
;; source reloads, and the added node must remain saveable and buildable.
(deftest gui-template-add-after-registration-test
  (doseq [reload-path ["/parent.gui" "/source.gui"]]
    (testing (str "Reloading " reload-path)
      (test-util/with-scratch-project "test/resources/empty_project"
        (let [source-data {:nodes [{:type :type-box :id "box"}]}
              parent-data {:nodes [{:type :type-template :id "template" :template "/source.gui"}]}]
          (test-util/make-resource! workspace "/source.gui" source-data)
          (test-util/make-resource! workspace "/parent.gui" parent-data)
          (workspace/resource-sync! workspace)
          (g/transact
            (gui/register-custom-node-type-info
              workspace
              {:node-type TestCustomGuiNode
               :display-name "Test Custom"
               :custom-type-name "TestCustom"
               :icon "icons/32/Icons_40-GUI-Box-node.png"
               :defaults (assoc gui/shape-base-node-defaults :test-number 42.0)}))
          (test-util/write-file-resource! workspace reload-path
            (assoc (if (= "/parent.gui" reload-path) parent-data source-data)
              :max-nodes 256))
          (workspace/resource-sync! workspace)
          (let [parent (test-util/resource-node project "/parent.gui")
                source (test-util/resource-node project "/source.gui")
                template (gui-node parent "template")
                contexts [(handler/->context :workbench {:selection [template] :project project :app-view app-view})]
                option (coll/first-where #(= "TestCustom" (get-in % [:user-data :custom-type-name]))
                                         (test-util/handler-options :edit.add-embedded-component contexts nil))]
            (is (map? option))
            (when option
              (let [child (test-util/handler-run :edit.add-embedded-component contexts (:user-data option))
                    id (g/valid-node-value child :id)
                    saved (g/valid-node-value source :save-value)
                    saved-node (coll/first-where #(= id (:id %)) (:nodes saved))
                    built-node (coll/first-where #(= id (:id %))
                                                 (get-in (g/valid-node-value source :build-targets) [0 :user-data :pb :nodes]))]
                (is (= source (get-in option [:user-data :scene])))
                (is (= 42.0 (prop child :test-number)))
                (is (map? (g/valid-node-value source :node-outline)))
                (is (= 42.0 (saved-node-desc-custom-property-value saved-node "test_number" :number)))
                (is (= (murmur/hash32 "TestCustom") (:custom-type built-node)))
                (is (= 42.0 (:number (coll/first-where #(= (murmur/hash64 "test_number") (:id-hash %))
                                                       (:custom-properties built-node)))))))))))))

(defn has-successor?
  ([source-id+source-label target-id+target-label]
   (has-successor? (g/now) source-id+source-label target-id+target-label))
  ([basis [source-id source-label] [target-id target-label]]
   (let [successor-endpoint-array (ig/successors basis source-id source-label)
         length (count successor-endpoint-array)
         target-endpoint (g/endpoint target-id target-label)]
     (loop [index 0]
       (cond
         (= index length) false
         (= target-endpoint (aget successor-endpoint-array index)) true
         :else (recur (unchecked-inc-int index)))))))

(deftest template-layout-visible-layout-property-successors-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [referencing-scene (project/get-resource-node project "/gui/template_layout/panel_l_button_l.gui")
          referenced-scene (project/get-resource-node project "/gui/template_layout/button_l.gui")]

      ;; Add a new node to the referenced scene.
      (let [referenced-scene-node-tree (g/node-value referenced-scene :node-tree)
            added-text-props {:id "added" :font "font" :text "button default"}
            referenced-scene-text (get (scene-gui-node-map referenced-scene) "text")
            referenced-scene-added-text (gui/add-gui-node-with-props! referenced-scene
                                                                      referenced-scene-node-tree
                                                                      (test-util/gui-node-type-info workspace gui/TextNode)
                                                                      added-text-props
                                                                      nil)]

        ;; Override the text property on the added node for the Landscape layout in the referenced scene.
        (with-visible-layout! referenced-scene "Landscape"
          (test-util/prop! referenced-scene-added-text :text "button landscape"))

        (testing "Current layout is reflected across referenced scenes."
          (let [referencing-scene-node-map (scene-gui-node-map referencing-scene)
                referencing-scene-button (get referencing-scene-node-map "button")
                referencing-scene-node-tree (g/node-value referencing-scene :node-tree)
                referencing-scene-referenced-scene (g/node-feeding-into referencing-scene-button :template-resource)
                referencing-scene-referenced-scene-node-tree (g/node-value referencing-scene-referenced-scene :node-tree)
                referencing-scene-referenced-scene-text (get referencing-scene-node-map "button/text")
                referencing-scene-referenced-scene-added-text (get referencing-scene-node-map "button/added")]

            (testing "Successors in referenced scene."
              (is (has-successor? [referenced-scene :visible-layout] [referenced-scene :trivial-gui-scene-info]))
              (is (has-successor? [referenced-scene :trivial-gui-scene-info] [referenced-scene-node-tree :trivial-gui-scene-info]))
              (is (has-successor? [referenced-scene-node-tree :trivial-gui-scene-info] [referenced-scene-text :trivial-gui-scene-info]))
              (is (has-successor? [referenced-scene-node-tree :trivial-gui-scene-info] [referenced-scene-added-text :trivial-gui-scene-info]))
              (is (has-successor? [referenced-scene-text :trivial-gui-scene-info] [referenced-scene-text :prop->value]))
              (is (has-successor? [referenced-scene-added-text :trivial-gui-scene-info] [referenced-scene-added-text :prop->value])))

            (testing "Successors in referencing scene."
              (is (has-successor? [referencing-scene :visible-layout] [referencing-scene :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene :trivial-gui-scene-info] [referencing-scene-node-tree :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-node-tree :trivial-gui-scene-info] [referencing-scene-button :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-button :template-trivial-gui-scene-info] [referencing-scene-referenced-scene :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-referenced-scene :trivial-gui-scene-info] [referencing-scene-referenced-scene-node-tree :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-referenced-scene-node-tree :trivial-gui-scene-info] [referencing-scene-referenced-scene-text :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-referenced-scene-node-tree :trivial-gui-scene-info] [referencing-scene-referenced-scene-added-text :trivial-gui-scene-info]))
              (is (has-successor? [referencing-scene-referenced-scene-text :trivial-gui-scene-info] [referencing-scene-referenced-scene-text :prop->value]))
              (is (has-successor? [referencing-scene-referenced-scene-added-text :trivial-gui-scene-info] [referencing-scene-referenced-scene-added-text :prop->value])))

            (testing "Visible layout selected for referencing scene is reflected in imported nodes."
              (set-visible-layout! referencing-scene "")
              (is (= "panel default" (g/node-value referencing-scene-referenced-scene-text :text)))
              (is (= "button default" (g/node-value referencing-scene-referenced-scene-added-text :text)))

              (set-visible-layout! referencing-scene "Landscape")
              (is (= "panel landscape" (g/node-value referencing-scene-referenced-scene-text :text)))
              (is (= "button landscape" (g/node-value referencing-scene-referenced-scene-added-text :text))))))))))

(deftest template-layout-data-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)]

      (let [proj-path "/gui/template_layout/button.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)]

              (testing "Before modifications."
                (is (= {"Default" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/button_l.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "text")]

              (testing "Before modifications."
                (is (= {"Default" {}
                        "Landscape" {"text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:text "button landscape"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/button_lp.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "text")]

              (testing "Before modifications."
                (is (= {"Default" {}
                        "Landscape" {"text" #{:node-outline :text}}
                        "Portrait" {"text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button landscape"}}
                        "Portrait" {"text" {:font "font"
                                            :text "button portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button landscape"}}
                        "Portrait" {"text" {:font "font"
                                            :text "button portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:text "button landscape"}}
                        "Portrait" {"text" {:text "button portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}
                        "Portrait" {"text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {"text" {:font "font"
                                             :text "button default"}}
                        "Portrait" {"text" {:font "font"
                                            :text "button portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {}
                        "Portrait" {"text" {:font "font"
                                            :text "button portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"text" {:font "font"
                                           :text "button default"}}
                        "Landscape" {}
                        "Portrait" {"text" {:text "button portrait"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_button.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Default layout override."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_button_l.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Default layout override."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_button_lp.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Default layout override."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_l_button.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button default"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_l_button_l.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_l_button_lp.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_lp_button.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel default"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button default"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_lp_button_l.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))))))

      (let [proj-path "/gui/template_layout/panel_lp_button_lp.gui"]
        (testing proj-path
          (with-open [_ (make-restore-point!)]
            (let [scene (project/get-resource-node project proj-path)
                  text (get (scene-gui-node-map scene) "button/text")]

              (testing "Before modifications."
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {"button/text" #{:node-outline :text}}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:parent "button"
                                                    :text "panel landscape"}}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape layout override."
                (with-visible-layout! scene "Landscape"
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {"button/text" #{:node-outline :text}}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "panel default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"
                                                  :text "panel default"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene))))

              (testing "After clearing Landscape and Default layout overrides."
                (with-visible-layout! scene ""
                  (test-util/prop-clear! text :text))
                (is (= {"Default" {}
                        "Landscape" {}
                        "Portrait" {"button/text" #{:node-outline :text}}}
                       (make-visibly-overridden-layout->node->props scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-displayed-layout->node->prop->value scene)))
                (is (= {"Default" {"button/text" {:font "font"
                                                  :text "button default"}}
                        "Landscape" {"button/text" {:font "font"
                                                    :text "button landscape"}}
                        "Portrait" {"button/text" {:font "font"
                                                   :text "panel portrait"}}}
                       (make-built-layout->node->field->value scene)))
                (is (= {"Default" {"button" {:template "/gui/template_layout/button_lp.gui"}
                                   "button/text" {:parent "button"}}
                        "Landscape" {}
                        "Portrait" {"button/text" {:parent "button"
                                                   :text "panel portrait"}}}
                       (make-saved-layout->node->field->value scene)))))))))))

(deftest template-layout-add-referenced-layout-to-referencing-scene-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)]
      (with-open [_ (make-restore-point!)]
        (let [referencing-scene (project/get-resource-node project "/gui/template_layout/panel_button.gui")
              referenced-scene (project/get-resource-node project "/gui/template_layout/button.gui")
              referenced-scene-text (get (scene-gui-node-map referenced-scene) "text")]

          ;; Add the Landscape layout to the referenced scene.
          (add-layout! project app-view referenced-scene "Landscape")

          (testing "After adding Landscape layout to the referenced scene, but not yet to the referencing scene."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button default"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          ;; Add the Landscape layout to the referencing scene as well. Before,
          ;; it was only present in the referenced scene.
          (add-layout! project app-view referencing-scene "Landscape")

          (testing "After adding Landscape layout to the referencing scene, and now to the referenced scene as well."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button default"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button default"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button default"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          ;; Override the text property for the Landscape layout in the referenced scene.
          (with-visible-layout! referenced-scene "Landscape"
            (test-util/prop! referenced-scene-text :text "button landscape"))

          (testing "After overriding the text property for the Landscape layout in the referenced scene."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {"text" #{:node-outline :text}}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button landscape"}}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:text "button landscape"}}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene))))))))))

(deftest template-layout-add-referencing-layout-to-referenced-scene-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)]
      (with-open [_ (make-restore-point!)]
        (let [referencing-scene (project/get-resource-node project "/gui/template_layout/panel_button.gui")
              referenced-scene (project/get-resource-node project "/gui/template_layout/button.gui")
              referenced-scene-text (get (scene-gui-node-map referenced-scene) "text")]

          ;; Add the Landscape layout to the referencing scene.
          (add-layout! project app-view referencing-scene "Landscape")

          (testing "After adding Landscape layout to the referencing scene, but not yet to the referenced scene."
            (testing "Referenced scene."
              (is (= {"Default" {}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "panel default"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          ;; Add the Landscape layout to the referenced scene as well. Before,
          ;; it was only present in the referencing scene.
          (add-layout! project app-view referenced-scene "Landscape")

          (testing "After adding Landscape layout to the referencing scene, and now to the referenced scene as well."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button default"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button default"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button default"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          ;; Override the text property for the Landscape layout in the referenced scene.
          (with-visible-layout! referenced-scene "Landscape"
            (test-util/prop! referenced-scene-text :text "button landscape"))

          (testing "After overriding the text property for the Landscape layout in the referenced scene."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {"text" #{:node-outline :text}}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button landscape"}}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:text "button landscape"}}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          ;; Add a new node to the referenced scene.
          (let [referenced-scene-node-tree (g/node-value referenced-scene :node-tree)
                added-text-props {:id "added" :font "font" :text "button default"}]
            (gui/add-gui-node-with-props! referenced-scene
                                          referenced-scene-node-tree
                                          (test-util/gui-node-type-info workspace gui/TextNode)
                                          added-text-props
                                          nil))

          (testing "After adding a new text node to the referenced scene."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {"text" #{:node-outline :text}}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"added" {:font "font"
                                            :text "button default"}
                                   "text" {:font "font"
                                           :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:font "font"
                                           :text "button landscape"}}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"text" {:text "button landscape"}}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/added" {:font "font"
                                                 :text "button default"}
                                 "button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/added" {:font "font"
                                                   :text "button default"}
                                   "button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/added" {:font "font"
                                                 :text "button default"}
                                 "button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/added" {:parent "button"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene)))))

          (let [referenced-scene-added-text (get (scene-gui-node-map referenced-scene) "added")
                referencing-scene-added-text (get (scene-gui-node-map referencing-scene) "button/added")]

            (testing "Before: Layout overrides are not present in either node (sanity check)."
              (is (= {} (g/node-value referenced-scene-added-text :layout->prop->override)))
              (is (= {} (g/node-value referencing-scene-added-text :layout->prop->override))))

            ;; Override the text property on the added node for the Landscape layout in the referenced scene.
            (with-visible-layout! referenced-scene "Landscape"
              (test-util/prop! referenced-scene-added-text :text "button landscape"))

            (testing "After: Layout override is present only in referenced scene node (sanity check)."
              (is (= {"Landscape" {:text "button landscape"}} (g/node-value referenced-scene-added-text :layout->prop->override)))
              (is (= {} (g/node-value referencing-scene-added-text :layout->prop->override)))))

          (testing "After overriding the text property for the Landscape layout in the referenced scene."
            (testing "Referenced scene."
              (is (= {"Default" {}
                      "Landscape" {"added" #{:node-outline :text}
                                   "text" #{:node-outline :text}}}
                     (make-visibly-overridden-layout->node->props referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"added" {:font "font"
                                            :text "button landscape"}
                                   "text" {:font "font"
                                           :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"added" {:font "font"
                                            :text "button landscape"}
                                   "text" {:font "font"
                                           :text "button landscape"}}}
                     (make-built-layout->node->field->value referenced-scene)))
              (is (= {"Default" {"added" {:font "font"
                                          :text "button default"}
                                 "text" {:font "font"
                                         :text "button default"}}
                      "Landscape" {"added" {:text "button landscape"}
                                   "text" {:text "button landscape"}}}
                     (make-saved-layout->node->field->value referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button/text" #{:node-outline :text}}
                      "Landscape" {}}
                     (make-visibly-overridden-layout->node->props referencing-scene)))
              (is (= {"Default" {"button/added" {:font "font"
                                                 :text "button default"}
                                 "button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/added" {:font "font"
                                                   :text "button landscape"}
                                   "button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-displayed-layout->node->prop->value referencing-scene)))
              (is (= {"Default" {"button/added" {:font "font"
                                                 :text "button default"}
                                 "button/text" {:font "font"
                                                :text "panel default"}}
                      "Landscape" {"button/added" {:font "font"
                                                   :text "button landscape"}
                                   "button/text" {:font "font"
                                                  :text "button landscape"}}}
                     (make-built-layout->node->field->value referencing-scene)))
              (is (= {"Default" {"button" {:template "/gui/template_layout/button.gui"}
                                 "button/added" {:parent "button"}
                                 "button/text" {:parent "button"
                                                :text "panel default"}}
                      "Landscape" {}}
                     (make-saved-layout->node->field->value referencing-scene))))))))))

(deftest template-layout-remove-gui-node-from-referenced-scene-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [referencing-scene (project/get-resource-node project "/gui/template_layout/panel_l_button_l.gui")
          referenced-scene (project/get-resource-node project "/gui/template_layout/button_l.gui")
          referenced-scene-text (get (scene-gui-node-map referenced-scene) "text")]

      ;; Delete the text node from the referenced scene.
      (g/delete-node! referenced-scene-text)

      (testing "After deleting the text node from the referenced scene."
        (testing "Referenced scene."
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-visibly-overridden-layout->node->props referenced-scene)))
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-displayed-layout->node->prop->value referenced-scene)))
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-built-layout->node->field->value referenced-scene)))
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-saved-layout->node->field->value referenced-scene))))

        (testing "Referencing scene."
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-visibly-overridden-layout->node->props referencing-scene)))
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-displayed-layout->node->prop->value referencing-scene)))
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-built-layout->node->field->value referencing-scene)))
          (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}}
                  "Landscape" {}}
                 (make-saved-layout->node->field->value referencing-scene))))))))

(deftest template-layout-add-gui-node-to-referenced-scene-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [referencing-scene (project/get-resource-node project "/gui/template_layout/panel_l_button_l.gui")
          referenced-scene (project/get-resource-node project "/gui/template_layout/button_l.gui")
          referenced-scene-text (get (scene-gui-node-map referenced-scene) "text")
          referenced-scene-node-tree (g/node-value referenced-scene :node-tree)
          added-text-props {:id "added" :font "font" :text "button default"}
          referenced-scene-added-text (gui/add-gui-node-with-props! referenced-scene
                                                                    referenced-scene-node-tree
                                                                    (test-util/gui-node-type-info workspace gui/TextNode)
                                                                    added-text-props
                                                                    nil)
          referencing-scene-added-text (get (scene-gui-node-map referencing-scene) "button/added")]

      ;; Delete the original text node from the referenced scene in order to
      ;; keep the test data simple.
      (g/delete-node! referenced-scene-text)

      (testing "After adding a new text node to the referenced scene."
        (testing "Referenced scene."
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-visibly-overridden-layout->node->props referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {"added" {:font "font"
                                        :text "button default"}}}
                 (make-displayed-layout->node->prop->value referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {}}
                 (make-built-layout->node->field->value referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {}}
                 (make-saved-layout->node->field->value referenced-scene))))

        (testing "Referencing scene."
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-visibly-overridden-layout->node->props referencing-scene)))
          (is (= {"Default" {"button/added" {:font "font"
                                             :text "button default"}}
                  "Landscape" {"button/added" {:font "font"
                                               :text "button default"}}}
                 (make-displayed-layout->node->prop->value referencing-scene)))
          (is (= {"Default" {"button/added" {:font "font"
                                             :text "button default"}}
                  "Landscape" {}}
                 (make-built-layout->node->field->value referencing-scene)))
          (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                             "button/added" {:parent "button"}}
                  "Landscape" {}}
                 (make-saved-layout->node->field->value referencing-scene)))))

      (testing "Before: Layout overrides are not present in either node (sanity check)."
        (is (= {} (g/node-value referenced-scene-added-text :layout->prop->override)))
        (is (= {} (g/node-value referencing-scene-added-text :layout->prop->override))))

      ;; Override the text property for the Landscape layout in the referenced scene.
      (with-visible-layout! referenced-scene "Landscape"
        (test-util/prop! referenced-scene-added-text :text "button landscape"))

      (testing "After: Layout override is present only in referenced scene node (sanity check)."
        (is (= {"Landscape" {:text "button landscape"}} (g/node-value referenced-scene-added-text :layout->prop->override)))
        (is (= {} (g/node-value referencing-scene-added-text :layout->prop->override))))

      (testing "After overriding the text property for the Landscape layout in the referenced scene."
        (testing "Referenced scene."
          (is (= {"Default" {}
                  "Landscape" {"added" #{:node-outline :text}}}
                 (make-visibly-overridden-layout->node->props referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {"added" {:font "font"
                                        :text "button landscape"}}}
                 (make-displayed-layout->node->prop->value referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {"added" {:font "font"
                                        :text "button landscape"}}}
                 (make-built-layout->node->field->value referenced-scene)))
          (is (= {"Default" {"added" {:font "font"
                                      :text "button default"}}
                  "Landscape" {"added" {:text "button landscape"}}}
                 (make-saved-layout->node->field->value referenced-scene))))

        (testing "Referencing scene."
          (is (= {"Default" {}
                  "Landscape" {}}
                 (make-visibly-overridden-layout->node->props referencing-scene)))
          (is (= {"Default" {"button/added" {:font "font"
                                             :text "button default"}}
                  "Landscape" {"button/added" {:font "font"
                                               :text "button landscape"}}}
                 (make-displayed-layout->node->prop->value referencing-scene)))
          (is (= {"Default" {"button/added" {:font "font"
                                             :text "button default"}}
                  "Landscape" {"button/added" {:font "font"
                                               :text "button landscape"}}}
                 (make-built-layout->node->field->value referencing-scene)))
          (is (= {"Default" {"button" {:template "/gui/template_layout/button_l.gui"}
                             "button/added" {:parent "button"}}
                  "Landscape" {}}
                 (make-saved-layout->node->field->value referencing-scene))))))))

(deftest template-layout-resource-rename-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)]
      (let [referencing-scene (project/get-resource-node project "/gui/resources/panel.gui")
            referenced-scene (project/get-resource-node project "/gui/resources/button.gui")

            make-layout->node->resource-field-values
            (fn make-layout->node->resource-field-values [gui-scene-node-id]
              (let [scene-desc (g/valid-node-value gui-scene-node-id :save-value)]
                (make-layout->node->field->value
                  scene-desc
                  (fn node-desc-fn [node-desc _is-override-node-desc]
                    (coll/not-empty (saved-node-desc-resource-field-values node-desc))))))]

        (testing "Before renaming resources."
          (testing "Referenced scene."
            (is (= {"Default" {"box" {:layer "button_layer"
                                      :material "button_material"
                                      :texture "button_texture/button_striped"}
                               "particlefx" {:layer "button_layer"
                                             :material "button_material"
                                             :particlefx "button_particlefx"}
                               "pie" {:layer "button_layer"
                                      :material "button_material"
                                      :texture "button_texture/button_striped"}
                               "spine" {:layer "button_layer"
                                        :material "button_material"
                                        :spine-scene "button_spinescene"}
                               "text" {:font "button_font"
                                       :layer "button_layer"
                                       :material "button_material"}}
                    "Landscape" {"box" {:layer "button_layer"
                                        :material "button_material"
                                        :texture "button_texture/button_striped"}
                                 "particlefx" {:layer "button_layer"
                                               :material "button_material"
                                               :particlefx "button_particlefx"}
                                 "pie" {:layer "button_layer"
                                        :material "button_material"
                                        :texture "button_texture/button_striped"}
                                 "spine" {:layer "button_layer"
                                          :material "button_material"
                                          :spine-scene "button_spinescene"}
                                 "text" {:font "button_font"
                                         :layer "button_layer"
                                         :material "button_material"}}}
                   (make-layout->node->resource-field-values referenced-scene))))

          (testing "Referencing scene."
            (is (= {"Default" {"button_resources" {:layer "button_layer"}
                               "button_resources/box" {:layer "button_layer"
                                                       :material "button_material"
                                                       :texture "button_texture/button_striped"}
                               "button_resources/particlefx" {:layer "button_layer"
                                                              :material "button_material"
                                                              :particlefx "button_particlefx"}
                               "button_resources/pie" {:layer "button_layer"
                                                       :material "button_material"
                                                       :texture "button_texture/button_striped"}
                               "button_resources/spine" {:layer "button_layer"
                                                         :material "button_material"
                                                         :spine-scene "button_spinescene"}
                               "button_resources/text" {:font "button_font"
                                                        :layer "button_layer"
                                                        :material "button_material"}
                               "panel_resources" {:layer "panel_layer"}
                               "panel_resources/box" {:layer "panel_layer"
                                                      :material "panel_material"
                                                      :texture "panel_texture/button_striped"}
                               "panel_resources/particlefx" {:layer "panel_layer"
                                                             :material "panel_material"
                                                             :particlefx "panel_particlefx"}
                               "panel_resources/pie" {:layer "panel_layer"
                                                      :material "panel_material"
                                                      :texture "panel_texture/button_striped"}
                               "panel_resources/spine" {:layer "panel_layer"
                                                        :material "panel_material"
                                                        :spine-scene "panel_spinescene"}
                               "panel_resources/text" {:font "panel_font"
                                                       :layer "panel_layer"
                                                       :material "panel_material"}}
                    "Landscape" {"button_resources/box" {:layer "button_layer"
                                                         :material "button_material"
                                                         :texture "button_texture/button_striped"}
                                 "button_resources/particlefx" {:layer "button_layer"
                                                                :material "button_material"
                                                                :particlefx "button_particlefx"}
                                 "button_resources/pie" {:layer "button_layer"
                                                         :material "button_material"
                                                         :texture "button_texture/button_striped"}
                                 "button_resources/spine" {:layer "button_layer"
                                                           :material "button_material"
                                                           :spine-scene "button_spinescene"}
                                 "button_resources/text" {:font "button_font"
                                                          :layer "button_layer"
                                                          :material "button_material"}
                                 "panel_resources/box" {:layer "panel_layer"
                                                        :material "panel_material"
                                                        :texture "panel_texture/button_striped"}
                                 "panel_resources/particlefx" {:layer "panel_layer"
                                                               :material "panel_material"
                                                               :particlefx "panel_particlefx"}
                                 "panel_resources/pie" {:layer "panel_layer"
                                                        :material "panel_material"
                                                        :texture "panel_texture/button_striped"}
                                 "panel_resources/spine" {:layer "panel_layer"
                                                          :material "panel_material"
                                                          :spine-scene "panel_spinescene"}
                                 "panel_resources/text" {:font "panel_font"
                                                         :layer "panel_layer"
                                                         :material "panel_material"}}}
                   (make-layout->node->resource-field-values referencing-scene)))))

        (testing "After renaming resources in the referenced scene."
          (with-open [_ (make-restore-point!)]

            ;; Rename all resources in the referenced scene.
            (let [button-font (gui-font referenced-scene "button_font")
                  button-layer (gui-layer referenced-scene "button_layer")
                  button-material (gui-material referenced-scene "button_material")
                  button-particlefx (gui-particlefx-resource referenced-scene "button_particlefx")
                  button-spinescene (gui-spine-scene referenced-scene "button_spinescene")
                  button-texture (gui-texture referenced-scene "button_texture")]
              (test-util/prop! button-font :name "button_font_renamed")
              (test-util/prop! button-layer :name "button_layer_renamed")
              (test-util/prop! button-material :name "button_material_renamed")
              (test-util/prop! button-particlefx :name "button_particlefx_renamed")
              (test-util/prop! button-spinescene :name "button_spinescene_renamed")
              (test-util/prop! button-texture :name "button_texture_renamed"))

            (testing "Referenced scene."
              (is (= {"Default" {"box" {:layer "button_layer_renamed"
                                        :material "button_material_renamed"
                                        :texture "button_texture_renamed/button_striped"}
                                 "particlefx" {:layer "button_layer_renamed"
                                               :material "button_material_renamed"
                                               :particlefx "button_particlefx_renamed"}
                                 "pie" {:layer "button_layer_renamed"
                                        :material "button_material_renamed"
                                        :texture "button_texture_renamed/button_striped"}
                                 "spine" {:layer "button_layer_renamed"
                                          :material "button_material_renamed"
                                          :spine-scene "button_spinescene_renamed"}
                                 "text" {:font "button_font_renamed"
                                         :layer "button_layer_renamed"
                                         :material "button_material_renamed"}}
                      "Landscape" {"box" {:layer "button_layer_renamed"
                                          :material "button_material_renamed"
                                          :texture "button_texture_renamed/button_striped"}
                                   "particlefx" {:layer "button_layer_renamed"
                                                 :material "button_material_renamed"
                                                 :particlefx "button_particlefx_renamed"}
                                   "pie" {:layer "button_layer_renamed"
                                          :material "button_material_renamed"
                                          :texture "button_texture_renamed/button_striped"}
                                   "spine" {:layer "button_layer_renamed"
                                            :material "button_material_renamed"
                                            :spine-scene "button_spinescene_renamed"}
                                   "text" {:font "button_font_renamed"
                                           :layer "button_layer_renamed"
                                           :material "button_material_renamed"}}}
                     (make-layout->node->resource-field-values referenced-scene))))

            (testing "Referencing scene."
              ;; Note: "button_layer" existed in both button.gui and panel.gui
              ;; before the rename. After the rename of "button_layer" to
              ;; "button_layer_renamed" in button.gui, we should not see any
              ;; updated references to it in panel.gui, since it has its own
              ;; "button_layer".
              (is (= {"Default" {"button_resources" {:layer "button_layer"}
                                 "button_resources/box" {:layer "button_layer"
                                                         :material "button_material_renamed"
                                                         :texture "button_texture_renamed/button_striped"}
                                 "button_resources/particlefx" {:layer "button_layer"
                                                                :material "button_material_renamed"
                                                                :particlefx "button_particlefx_renamed"}
                                 "button_resources/pie" {:layer "button_layer"
                                                         :material "button_material_renamed"
                                                         :texture "button_texture_renamed/button_striped"}
                                 "button_resources/spine" {:layer "button_layer"
                                                           :material "button_material_renamed"
                                                           :spine-scene "button_spinescene_renamed"}
                                 "button_resources/text" {:font "button_font_renamed"
                                                          :layer "button_layer"
                                                          :material "button_material_renamed"}
                                 "panel_resources" {:layer "panel_layer"}
                                 "panel_resources/box" {:layer "panel_layer"
                                                        :material "panel_material"
                                                        :texture "panel_texture/button_striped"}
                                 "panel_resources/particlefx" {:layer "panel_layer"
                                                               :material "panel_material"
                                                               :particlefx "panel_particlefx"}
                                 "panel_resources/pie" {:layer "panel_layer"
                                                        :material "panel_material"
                                                        :texture "panel_texture/button_striped"}
                                 "panel_resources/spine" {:layer "panel_layer"
                                                          :material "panel_material"
                                                          :spine-scene "panel_spinescene"}
                                 "panel_resources/text" {:font "panel_font"
                                                         :layer "panel_layer"
                                                         :material "panel_material"}}
                      "Landscape" {"button_resources/box" {:layer "button_layer"
                                                           :material "button_material_renamed"
                                                           :texture "button_texture_renamed/button_striped"}
                                   "button_resources/particlefx" {:layer "button_layer"
                                                                  :material "button_material_renamed"
                                                                  :particlefx "button_particlefx_renamed"}
                                   "button_resources/pie" {:layer "button_layer"
                                                           :material "button_material_renamed"
                                                           :texture "button_texture_renamed/button_striped"}
                                   "button_resources/spine" {:layer "button_layer"
                                                             :material "button_material_renamed"
                                                             :spine-scene "button_spinescene_renamed"}
                                   "button_resources/text" {:font "button_font_renamed"
                                                            :layer "button_layer"
                                                            :material "button_material_renamed"}
                                   "panel_resources/box" {:layer "panel_layer"
                                                          :material "panel_material"
                                                          :texture "panel_texture/button_striped"}
                                   "panel_resources/particlefx" {:layer "panel_layer"
                                                                 :material "panel_material"
                                                                 :particlefx "panel_particlefx"}
                                   "panel_resources/pie" {:layer "panel_layer"
                                                          :material "panel_material"
                                                          :texture "panel_texture/button_striped"}
                                   "panel_resources/spine" {:layer "panel_layer"
                                                            :material "panel_material"
                                                            :spine-scene "panel_spinescene"}
                                   "panel_resources/text" {:font "panel_font"
                                                           :layer "panel_layer"
                                                           :material "panel_material"}}}
                     (make-layout->node->resource-field-values referencing-scene))))))

        (testing "After renaming resources in the referencing scene."
          (with-open [_ (make-restore-point!)]

            ;; Rename all resources in the referencing scene.
            (let [panel-font (gui-font referencing-scene "panel_font")
                  panel-layer (gui-layer referencing-scene "panel_layer")
                  panel-material (gui-material referencing-scene "panel_material")
                  panel-particlefx (gui-particlefx-resource referencing-scene "panel_particlefx")
                  panel-spinescene (gui-spine-scene referencing-scene "panel_spinescene")
                  panel-texture (gui-texture referencing-scene "panel_texture")]
              (test-util/prop! panel-font :name "panel_font_renamed")
              (test-util/prop! panel-layer :name "panel_layer_renamed")
              (test-util/prop! panel-material :name "panel_material_renamed")
              (test-util/prop! panel-particlefx :name "panel_particlefx_renamed")
              (test-util/prop! panel-spinescene :name "panel_spinescene_renamed")
              (test-util/prop! panel-texture :name "panel_texture_renamed"))

            (testing "Referenced scene."
              (is (= {"Default" {"box" {:layer "button_layer"
                                        :material "button_material"
                                        :texture "button_texture/button_striped"}
                                 "particlefx" {:layer "button_layer"
                                               :material "button_material"
                                               :particlefx "button_particlefx"}
                                 "pie" {:layer "button_layer"
                                        :material "button_material"
                                        :texture "button_texture/button_striped"}
                                 "spine" {:layer "button_layer"
                                          :material "button_material"
                                          :spine-scene "button_spinescene"}
                                 "text" {:font "button_font"
                                         :layer "button_layer"
                                         :material "button_material"}}
                      "Landscape" {"box" {:layer "button_layer"
                                          :material "button_material"
                                          :texture "button_texture/button_striped"}
                                   "particlefx" {:layer "button_layer"
                                                 :material "button_material"
                                                 :particlefx "button_particlefx"}
                                   "pie" {:layer "button_layer"
                                          :material "button_material"
                                          :texture "button_texture/button_striped"}
                                   "spine" {:layer "button_layer"
                                            :material "button_material"
                                            :spine-scene "button_spinescene"}
                                   "text" {:font "button_font"
                                           :layer "button_layer"
                                           :material "button_material"}}}
                     (make-layout->node->resource-field-values referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"button_resources" {:layer "button_layer"}
                                 "button_resources/box" {:layer "button_layer"
                                                         :material "button_material"
                                                         :texture "button_texture/button_striped"}
                                 "button_resources/particlefx" {:layer "button_layer"
                                                                :material "button_material"
                                                                :particlefx "button_particlefx"}
                                 "button_resources/pie" {:layer "button_layer"
                                                         :material "button_material"
                                                         :texture "button_texture/button_striped"}
                                 "button_resources/spine" {:layer "button_layer"
                                                           :material "button_material"
                                                           :spine-scene "button_spinescene"}
                                 "button_resources/text" {:font "button_font"
                                                          :layer "button_layer"
                                                          :material "button_material"}
                                 "panel_resources" {:layer "panel_layer_renamed"}
                                 "panel_resources/box" {:layer "panel_layer_renamed"
                                                        :material "panel_material_renamed"
                                                        :texture "panel_texture_renamed/button_striped"}
                                 "panel_resources/particlefx" {:layer "panel_layer_renamed"
                                                               :material "panel_material_renamed"
                                                               :particlefx "panel_particlefx_renamed"}
                                 "panel_resources/pie" {:layer "panel_layer_renamed"
                                                        :material "panel_material_renamed"
                                                        :texture "panel_texture_renamed/button_striped"}
                                 "panel_resources/spine" {:layer "panel_layer_renamed"
                                                          :material "panel_material_renamed"
                                                          :spine-scene "panel_spinescene_renamed"}
                                 "panel_resources/text" {:font "panel_font_renamed"
                                                         :layer "panel_layer_renamed"
                                                         :material "panel_material_renamed"}}
                      "Landscape" {"button_resources/box" {:layer "button_layer"
                                                           :material "button_material"
                                                           :texture "button_texture/button_striped"}
                                   "button_resources/particlefx" {:layer "button_layer"
                                                                  :material "button_material"
                                                                  :particlefx "button_particlefx"}
                                   "button_resources/pie" {:layer "button_layer"
                                                           :material "button_material"
                                                           :texture "button_texture/button_striped"}
                                   "button_resources/spine" {:layer "button_layer"
                                                             :material "button_material"
                                                             :spine-scene "button_spinescene"}
                                   "button_resources/text" {:font "button_font"
                                                            :layer "button_layer"
                                                            :material "button_material"}
                                   "panel_resources/box" {:layer "panel_layer_renamed"
                                                          :material "panel_material_renamed"
                                                          :texture "panel_texture_renamed/button_striped"}
                                   "panel_resources/particlefx" {:layer "panel_layer_renamed"
                                                                 :material "panel_material_renamed"
                                                                 :particlefx "panel_particlefx_renamed"}
                                   "panel_resources/pie" {:layer "panel_layer_renamed"
                                                          :material "panel_material_renamed"
                                                          :texture "panel_texture_renamed/button_striped"}
                                   "panel_resources/spine" {:layer "panel_layer_renamed"
                                                            :material "panel_material_renamed"
                                                            :spine-scene "panel_spinescene_renamed"}
                                   "panel_resources/text" {:font "panel_font_renamed"
                                                           :layer "panel_layer_renamed"
                                                           :material "panel_material_renamed"}}}
                     (make-layout->node->resource-field-values referencing-scene))))))))))

(deftest template-layout-shadowing-resource-rename-test
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [make-restore-point! #(test-util/make-system-reverter)]
      (let [referencing-scene (project/get-resource-node project "/gui/resources/shadowing_panel.gui")
            referenced-scene (project/get-resource-node project "/gui/resources/shadowing_button.gui")

            make-layout->node->resource-field-values
            (fn make-layout->node->resource-field-values [gui-scene-node-id]
              (let [scene-desc (g/valid-node-value gui-scene-node-id :save-value)]
                (make-layout->node->field->value
                  scene-desc
                  (fn node-desc-fn [node-desc _is-override-node-desc]
                    (coll/not-empty (saved-node-desc-resource-field-values node-desc))))))]

        (testing "Before renaming resources."
          (testing "Referenced scene."
            (is (= {"Default" {"box" {:layer "shadowing_layer"
                                      :material "shadowing_material"
                                      :texture "shadowing_texture/button_striped"}
                               "particlefx" {:layer "shadowing_layer"
                                             :material "shadowing_material"
                                             :particlefx "shadowing_particlefx"}
                               "pie" {:layer "shadowing_layer"
                                      :material "shadowing_material"
                                      :texture "shadowing_texture/button_striped"}
                               "spine" {:layer "shadowing_layer"
                                        :material "shadowing_material"
                                        :spine-scene "shadowing_spinescene"}
                               "text" {:font "shadowing_font"
                                       :layer "shadowing_layer"
                                       :material "shadowing_material"}}
                    "Landscape" {"box" {:layer "shadowing_layer"
                                        :material "shadowing_material"
                                        :texture "shadowing_texture/button_striped"}
                                 "particlefx" {:layer "shadowing_layer"
                                               :material "shadowing_material"
                                               :particlefx "shadowing_particlefx"}
                                 "pie" {:layer "shadowing_layer"
                                        :material "shadowing_material"
                                        :texture "shadowing_texture/button_striped"}
                                 "spine" {:layer "shadowing_layer"
                                          :material "shadowing_material"
                                          :spine-scene "shadowing_spinescene"}
                                 "text" {:font "shadowing_font"
                                         :layer "shadowing_layer"
                                         :material "shadowing_material"}}}
                   (make-layout->node->resource-field-values referenced-scene))))

          (testing "Referencing scene."
            (is (= {"Default" {"shadowing_resources" {:layer "shadowing_layer"}
                               "shadowing_resources/box" {:layer "shadowing_layer"
                                                          :material "shadowing_material"
                                                          :texture "shadowing_texture/button_striped"}
                               "shadowing_resources/particlefx" {:layer "shadowing_layer"
                                                                 :material "shadowing_material"
                                                                 :particlefx "shadowing_particlefx"}
                               "shadowing_resources/pie" {:layer "shadowing_layer"
                                                          :material "shadowing_material"
                                                          :texture "shadowing_texture/button_striped"}
                               "shadowing_resources/spine" {:layer "shadowing_layer"
                                                            :material "shadowing_material"
                                                            :spine-scene "shadowing_spinescene"}
                               "shadowing_resources/text" {:font "shadowing_font"
                                                           :layer "shadowing_layer"
                                                           :material "shadowing_material"}}
                    "Landscape" {"shadowing_resources/box" {:layer "shadowing_layer"
                                                            :material "shadowing_material"
                                                            :texture "shadowing_texture/button_striped"}
                                 "shadowing_resources/particlefx" {:layer "shadowing_layer"
                                                                   :material "shadowing_material"
                                                                   :particlefx "shadowing_particlefx"}
                                 "shadowing_resources/pie" {:layer "shadowing_layer"
                                                            :material "shadowing_material"
                                                            :texture "shadowing_texture/button_striped"}
                                 "shadowing_resources/spine" {:layer "shadowing_layer"
                                                              :material "shadowing_material"
                                                              :spine-scene "shadowing_spinescene"}
                                 "shadowing_resources/text" {:font "shadowing_font"
                                                             :layer "shadowing_layer"
                                                             :material "shadowing_material"}}}
                   (make-layout->node->resource-field-values referencing-scene)))))

        (testing "After renaming resources in the referenced scene."
          (with-open [_ (make-restore-point!)]

            ;; Rename all resources in the referenced scene.
            (let [button-font (gui-font referenced-scene "shadowing_font")
                  button-layer (gui-layer referenced-scene "shadowing_layer")
                  button-material (gui-material referenced-scene "shadowing_material")
                  button-particlefx (gui-particlefx-resource referenced-scene "shadowing_particlefx")
                  button-spinescene (gui-spine-scene referenced-scene "shadowing_spinescene")
                  button-texture (gui-texture referenced-scene "shadowing_texture")]
              (test-util/prop! button-font :name "shadowing_font_renamed")
              (test-util/prop! button-layer :name "shadowing_layer_renamed")
              (test-util/prop! button-material :name "shadowing_material_renamed")
              (test-util/prop! button-particlefx :name "shadowing_particlefx_renamed")
              (test-util/prop! button-spinescene :name "shadowing_spinescene_renamed")
              (test-util/prop! button-texture :name "shadowing_texture_renamed"))

            (testing "Referenced scene."
              (is (= {"Default" {"box" {:layer "shadowing_layer_renamed"
                                        :material "shadowing_material_renamed"
                                        :texture "shadowing_texture_renamed/button_striped"}
                                 "particlefx" {:layer "shadowing_layer_renamed"
                                               :material "shadowing_material_renamed"
                                               :particlefx "shadowing_particlefx_renamed"}
                                 "pie" {:layer "shadowing_layer_renamed"
                                        :material "shadowing_material_renamed"
                                        :texture "shadowing_texture_renamed/button_striped"}
                                 "spine" {:layer "shadowing_layer_renamed"
                                          :material "shadowing_material_renamed"
                                          :spine-scene "shadowing_spinescene_renamed"}
                                 "text" {:font "shadowing_font_renamed"
                                         :layer "shadowing_layer_renamed"
                                         :material "shadowing_material_renamed"}}
                      "Landscape" {"box" {:layer "shadowing_layer_renamed"
                                          :material "shadowing_material_renamed"
                                          :texture "shadowing_texture_renamed/button_striped"}
                                   "particlefx" {:layer "shadowing_layer_renamed"
                                                 :material "shadowing_material_renamed"
                                                 :particlefx "shadowing_particlefx_renamed"}
                                   "pie" {:layer "shadowing_layer_renamed"
                                          :material "shadowing_material_renamed"
                                          :texture "shadowing_texture_renamed/button_striped"}
                                   "spine" {:layer "shadowing_layer_renamed"
                                            :material "shadowing_material_renamed"
                                            :spine-scene "shadowing_spinescene_renamed"}
                                   "text" {:font "shadowing_font_renamed"
                                           :layer "shadowing_layer_renamed"
                                           :material "shadowing_material_renamed"}}}
                     (make-layout->node->resource-field-values referenced-scene))))

            (testing "Referencing scene."
              ;; After the renames in button.gui, we should not see any updated
              ;; references in panel.gui, since it has its own resources with
              ;; identical names shadowing the resources in button.gui.
              (is (= {"Default" {"shadowing_resources" {:layer "shadowing_layer"}
                                 "shadowing_resources/box" {:layer "shadowing_layer"
                                                            :material "shadowing_material"
                                                            :texture "shadowing_texture/button_striped"}
                                 "shadowing_resources/particlefx" {:layer "shadowing_layer"
                                                                   :material "shadowing_material"
                                                                   :particlefx "shadowing_particlefx"}
                                 "shadowing_resources/pie" {:layer "shadowing_layer"
                                                            :material "shadowing_material"
                                                            :texture "shadowing_texture/button_striped"}
                                 "shadowing_resources/spine" {:layer "shadowing_layer"
                                                              :material "shadowing_material"
                                                              :spine-scene "shadowing_spinescene"}
                                 "shadowing_resources/text" {:font "shadowing_font"
                                                             :layer "shadowing_layer"
                                                             :material "shadowing_material"}}
                      "Landscape" {"shadowing_resources/box" {:layer "shadowing_layer"
                                                              :material "shadowing_material"
                                                              :texture "shadowing_texture/button_striped"}
                                   "shadowing_resources/particlefx" {:layer "shadowing_layer"
                                                                     :material "shadowing_material"
                                                                     :particlefx "shadowing_particlefx"}
                                   "shadowing_resources/pie" {:layer "shadowing_layer"
                                                              :material "shadowing_material"
                                                              :texture "shadowing_texture/button_striped"}
                                   "shadowing_resources/spine" {:layer "shadowing_layer"
                                                                :material "shadowing_material"
                                                                :spine-scene "shadowing_spinescene"}
                                   "shadowing_resources/text" {:font "shadowing_font"
                                                               :layer "shadowing_layer"
                                                               :material "shadowing_material"}}}
                     (make-layout->node->resource-field-values referencing-scene))))))

        (testing "After renaming resources in the referencing scene."
          (with-open [_ (make-restore-point!)]

            ;; Rename all resources in the referencing scene.
            (let [panel-font (gui-font referencing-scene "shadowing_font")
                  panel-layer (gui-layer referencing-scene "shadowing_layer")
                  panel-material (gui-material referencing-scene "shadowing_material")
                  panel-particlefx (gui-particlefx-resource referencing-scene "shadowing_particlefx")
                  panel-spinescene (gui-spine-scene referencing-scene "shadowing_spinescene")
                  panel-texture (gui-texture referencing-scene "shadowing_texture")]
              (test-util/prop! panel-font :name "shadowing_font_renamed")
              (test-util/prop! panel-layer :name "shadowing_layer_renamed")
              (test-util/prop! panel-material :name "shadowing_material_renamed")
              (test-util/prop! panel-particlefx :name "shadowing_particlefx_renamed")
              (test-util/prop! panel-spinescene :name "shadowing_spinescene_renamed")
              (test-util/prop! panel-texture :name "shadowing_texture_renamed"))

            (testing "Referenced scene."
              (is (= {"Default" {"box" {:layer "shadowing_layer"
                                        :material "shadowing_material"
                                        :texture "shadowing_texture/button_striped"}
                                 "particlefx" {:layer "shadowing_layer"
                                               :material "shadowing_material"
                                               :particlefx "shadowing_particlefx"}
                                 "pie" {:layer "shadowing_layer"
                                        :material "shadowing_material"
                                        :texture "shadowing_texture/button_striped"}
                                 "spine" {:layer "shadowing_layer"
                                          :material "shadowing_material"
                                          :spine-scene "shadowing_spinescene"}
                                 "text" {:font "shadowing_font"
                                         :layer "shadowing_layer"
                                         :material "shadowing_material"}}
                      "Landscape" {"box" {:layer "shadowing_layer"
                                          :material "shadowing_material"
                                          :texture "shadowing_texture/button_striped"}
                                   "particlefx" {:layer "shadowing_layer"
                                                 :material "shadowing_material"
                                                 :particlefx "shadowing_particlefx"}
                                   "pie" {:layer "shadowing_layer"
                                          :material "shadowing_material"
                                          :texture "shadowing_texture/button_striped"}
                                   "spine" {:layer "shadowing_layer"
                                            :material "shadowing_material"
                                            :spine-scene "shadowing_spinescene"}
                                   "text" {:font "shadowing_font"
                                           :layer "shadowing_layer"
                                           :material "shadowing_material"}}}
                     (make-layout->node->resource-field-values referenced-scene))))

            (testing "Referencing scene."
              (is (= {"Default" {"shadowing_resources" {:layer "shadowing_layer_renamed"}
                                 "shadowing_resources/box" {:layer "shadowing_layer_renamed"
                                                            :material "shadowing_material_renamed"
                                                            :texture "shadowing_texture_renamed/button_striped"}
                                 "shadowing_resources/particlefx" {:layer "shadowing_layer_renamed"
                                                                   :material "shadowing_material_renamed"
                                                                   :particlefx "shadowing_particlefx_renamed"}
                                 "shadowing_resources/pie" {:layer "shadowing_layer_renamed"
                                                            :material "shadowing_material_renamed"
                                                            :texture "shadowing_texture_renamed/button_striped"}
                                 "shadowing_resources/spine" {:layer "shadowing_layer_renamed"
                                                              :material "shadowing_material_renamed"
                                                              :spine-scene "shadowing_spinescene_renamed"}
                                 "shadowing_resources/text" {:font "shadowing_font_renamed"
                                                             :layer "shadowing_layer_renamed"
                                                             :material "shadowing_material_renamed"}}
                      "Landscape" {"shadowing_resources/box" {:layer "shadowing_layer_renamed"
                                                              :material "shadowing_material_renamed"
                                                              :texture "shadowing_texture_renamed/button_striped"}
                                   "shadowing_resources/particlefx" {:layer "shadowing_layer_renamed"
                                                                     :material "shadowing_material_renamed"
                                                                     :particlefx "shadowing_particlefx_renamed"}
                                   "shadowing_resources/pie" {:layer "shadowing_layer_renamed"
                                                              :material "shadowing_material_renamed"
                                                              :texture "shadowing_texture_renamed/button_striped"}
                                   "shadowing_resources/spine" {:layer "shadowing_layer_renamed"
                                                                :material "shadowing_material_renamed"
                                                                :spine-scene "shadowing_spinescene_renamed"}
                                   "shadowing_resources/text" {:font "shadowing_font_renamed"
                                                               :layer "shadowing_layer_renamed"
                                                               :material "shadowing_material_renamed"}}}
                     (make-layout->node->resource-field-values referencing-scene))))))))))

(defn- round-num
  ^double [^double num]
  (math/round-with-precision num 0.001))

(defn- round-vec [double-vec]
  (into (empty double-vec)
        (map round-num)
        double-vec))

(defn- round-layout->node->field->value [layout->node->field->value]
  (coll/update-vals
    layout->node->field->value
    coll/update-vals
    coll/update-vals-kv
    (fn [field value]
      (case field
        (:alpha) (round-num value)
        (:position :rotation :scale) (round-vec value)
        value))))

(def ^:private gui-alpha-pb-field-index (gui/prop-key->pb-field-index :alpha))
(def ^:private gui-enabled-pb-field-index (gui/prop-key->pb-field-index :enabled))
(def ^:private gui-inherit-alpha-pb-field-index (gui/prop-key->pb-field-index :inherit-alpha))
(def ^:private gui-layer-pb-field-index (gui/prop-key->pb-field-index :layer))
(def ^:private gui-position-pb-field-index (gui/prop-key->pb-field-index :position))
(def ^:private gui-rotation-pb-field-index (gui/prop-key->pb-field-index :rotation))
(def ^:private gui-scale-pb-field-index (gui/prop-key->pb-field-index :scale))

(deftest template-props-baked-into-imported-node-descs-test
  (testing "Template children are reparented to the template node's parent."
    (test-util/with-temp-project-content
      {"/imported.gui"
       {:nodes
        [{:type :type-box
          :id "box"}
         {:type :type-box
          :id "box_child"
          :parent "box"}]}

       "/importing.gui"
       {:nodes
        [{:type :type-box
          :id "imported_parent"}
         {:type :type-template
          :id "imported"
          :parent "imported_parent"
          :template "/imported.gui"}
         {:type :type-box
          :template-node-child true
          :id "imported/box"
          :parent "imported"}
         {:type :type-box
          :template-node-child true
          :id "imported/box_child"
          :parent "imported/box"}]

        :layouts
        [{:name "Unaltered"}]}}

      (is (= {"Default" {"imported_parent" {}
                         "imported/box" {:parent "imported_parent"}
                         "imported/box_child" {:parent "imported/box"}}
              "Unaltered" {}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value))))))

  (testing "Template may disable imported children."
    (test-util/with-temp-project-content
      {"/off.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :enabled false}]}

       "/on.gui"
       {:nodes
        [{:type :type-box
          :id "box"}]}

       "/importing.gui"
       {:nodes
        [{:type :type-template
          :id "disabled_off"
          :template "/off.gui"
          :enabled false}
         {:type :type-box
          :template-node-child true
          :id "disabled_off/box"
          :parent "disabled_off"}
         {:type :type-template
          :id "enabled_off"
          :template "/off.gui"}
         {:type :type-box
          :template-node-child true
          :id "enabled_off/box"
          :parent "enabled_off"}
         {:type :type-template
          :id "disabled_on"
          :template "/on.gui"
          :enabled false}
         {:type :type-box
          :template-node-child true
          :id "disabled_on/box"
          :parent "disabled_on"}
         {:type :type-template
          :id "enabled_on"
          :template "/on.gui"}
         {:type :type-box
          :template-node-child true
          :id "enabled_on/box"
          :parent "enabled_on"}]

        :layouts
        [{:name "Unaltered"}
         {:name "Altered Parent"
          :nodes
          [{:type :type-template
            :id "disabled_off"
            :template "/off.gui"
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-template
            :id "enabled_off"
            :template "/off.gui"
            :enabled false
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-template
            :id "disabled_on"
            :template "/on.gui"
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-template
            :id "enabled_on"
            :template "/on.gui"
            :enabled false
            :overridden-fields [gui-enabled-pb-field-index]}]}
         {:name "Altered Child"
          :nodes
          [{:type :type-box
            :template-node-child true
            :id "disabled_off/box"
            :parent "disabled_off"
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "enabled_off/box"
            :parent "enabled_off"
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "disabled_on/box"
            :parent "disabled_on"
            :enabled false
            :overridden-fields [gui-enabled-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "enabled_on/box"
            :parent "enabled_on"
            :enabled false
            :overridden-fields [gui-enabled-pb-field-index]}]}]}}

      (is (= {"Default" {"disabled_off/box" {:enabled false}
                         "enabled_off/box" {:enabled false}
                         "disabled_on/box" {:enabled false}
                         "enabled_on/box" {}}
              "Unaltered" {}
              "Altered Parent" {"disabled_on/box" {}
                                "enabled_on/box" {:enabled false}}
              "Altered Child" {"enabled_off/box" {}
                               "enabled_on/box" {:enabled false}}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value))))))

  (testing "Template layer is applied to imported nodes with no layer specified."
    (test-util/with-temp-project-content
      {"/unlayered.gui"
       {:nodes
        [{:type :type-box
          :id "box"}]}

       "/layered.gui"
       {:layers
        [{:name "imported_layer"}]

        :nodes
        [{:type :type-box
          :id "box"
          :layer "imported_layer"}]}

       "/importing.gui"
       {:layers
        [{:name "importing_layer"}
         {:name "other_importing_layer"}]

        :nodes
        [{:type :type-template
          :id "unlayered"
          :template "/unlayered.gui"
          :layer "importing_layer"}
         {:type :type-box
          :template-node-child true
          :id "unlayered/box"
          :parent "unlayered"}
         {:type :type-template
          :id "layered"
          :template "/layered.gui"
          :layer "importing_layer"}
         {:type :type-box
          :template-node-child true
          :id "layered/box"
          :parent "layered"}]

        :layouts
        [{:name "Unaltered"}
         {:name "Altered Parent"
          :nodes
          [{:type :type-template
            :id "unlayered"
            :template "/unlayered.gui"
            :layer "other_importing_layer"
            :overridden-fields [gui-layer-pb-field-index]}
           {:type :type-template
            :id "layered"
            :template "/layered.gui"
            :layer "other_importing_layer"
            :overridden-fields [gui-layer-pb-field-index]}]}
         {:name "Altered Child"
          :nodes
          [{:type :type-box
            :template-node-child true
            :id "unlayered/box"
            :parent "unlayered"
            :layer "other_importing_layer"
            :overridden-fields [gui-layer-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "layered/box"
            :parent "layered"
            :layer "other_importing_layer"
            :overridden-fields [gui-layer-pb-field-index]}]}]}}

      (is (= {"Default" {"unlayered/box" {:layer "importing_layer"}
                         "layered/box" {:layer "imported_layer"}}
              "Unaltered" {}
              "Altered Parent" {"unlayered/box" {:layer "other_importing_layer"}}
              "Altered Child" {"unlayered/box" {:layer "other_importing_layer"}
                               "layered/box" {:layer "other_importing_layer"}}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value))))))

  (testing "Template alpha is applied to imported nodes."
    (test-util/with-temp-project-content
      {"/forsaking.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :alpha 0.5
          :inherit-alpha false}]}

       "/inheriting.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :alpha 0.5
          :inherit-alpha true}]}

       "/importing.gui"
       {:nodes
        [{:type :type-template
          :id "forsaking"
          :template "/forsaking.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "forsaking/box"
          :parent "forsaking"}
         {:type :type-template
          :id "inheriting"
          :template "/inheriting.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "inheriting/box"
          :parent "inheriting"}]

        :layouts
        [{:name "Unaltered"}
         {:name "Altered Parent"
          :nodes
          [{:type :type-template
            :id "forsaking"
            :template "/forsaking.gui"
            :alpha 0.75
            :overridden-fields [gui-alpha-pb-field-index]}
           {:type :type-template
            :id "inheriting"
            :template "/inheriting.gui"
            :alpha 0.75
            :overridden-fields [gui-alpha-pb-field-index]}]}
         {:name "Altered Child"
          :nodes
          [{:type :type-box
            :template-node-child true
            :id "forsaking/box"
            :parent "forsaking"
            :alpha 0.75
            :overridden-fields [gui-alpha-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "inheriting/box"
            :parent "inheriting"
            :alpha 0.75
            :overridden-fields [gui-alpha-pb-field-index]}]}]}}

      (is (= {"Default" {"inheriting/box" {:alpha 0.25}
                         "forsaking/box" {:alpha 0.5}}
              "Unaltered" {}
              "Altered Parent" {"inheriting/box" {:alpha 0.375}}
              "Altered Child" {"inheriting/box" {:alpha 0.375}
                               "forsaking/box" {:alpha 0.75}}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value)
                 (round-layout->node->field->value))))))

  (testing "Overriding inherit-alpha."
    (test-util/with-temp-project-content
      {"/forsaking.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :inherit-alpha false}]}

       "/inheriting.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :inherit-alpha true}]}

       "/importing.gui"
       {:nodes
        [{:type :type-template
          :id "forsaking"
          :template "/forsaking.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "forsaking/box"
          :parent "forsaking"}
         {:type :type-template
          :id "not_forsaking"
          :template "/forsaking.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "not_forsaking/box"
          :parent "not_forsaking"
          :inherit-alpha true
          :overridden-fields [gui-inherit-alpha-pb-field-index]}
         {:type :type-template
          :id "inheriting"
          :template "/inheriting.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "inheriting/box"
          :parent "inheriting"}
         {:type :type-template
          :id "not_inheriting"
          :template "/inheriting.gui"
          :alpha 0.5}
         {:type :type-box
          :template-node-child true
          :id "not_inheriting/box"
          :parent "not_inheriting"
          :inherit-alpha false
          :overridden-fields [gui-inherit-alpha-pb-field-index]}]

        :layouts
        [{:name "Unaltered"}
         {:name "Altered Child"
          :nodes
          [{:type :type-box
            :template-node-child true
            :id "forsaking/box"
            :parent "forsaking"
            :inherit-alpha true
            :overridden-fields [gui-inherit-alpha-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "not_forsaking/box"
            :parent "not_forsaking"
            :inherit-alpha false
            :overridden-fields [gui-inherit-alpha-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "inheriting/box"
            :parent "inheriting"
            :inherit-alpha false
            :overridden-fields [gui-inherit-alpha-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "not_inheriting/box"
            :parent "not_inheriting"
            :inherit-alpha true
            :overridden-fields [gui-inherit-alpha-pb-field-index]}]}]}}

      (is (= {"Default" {"inheriting/box" {:alpha 0.5}
                         "not_inheriting/box" {}
                         "forsaking/box" {}
                         "not_forsaking/box" {:alpha 0.5}}
              "Unaltered" {}
              "Altered Child" {"inheriting/box" {}
                               "not_inheriting/box" {:alpha 0.5}
                               "forsaking/box" {:alpha 0.5}
                               "not_forsaking/box" {}}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value)
                 (round-layout->node->field->value))))))

  (testing "Template transform is applied to imported node transforms."
    (test-util/with-temp-project-content
      {"/untransformed.gui"
       {:nodes
        [{:type :type-box
          :id "box"}]}

       "/transformed.gui"
       {:nodes
        [{:type :type-box
          :id "box"
          :position [10.0 0.0 0.0 1.0]
          :rotation [0.0 0.0 90.0 0.0]
          :scale [2.0 2.0 1.0 1.0]}]}

       "/importing.gui"
       {:nodes
        [{:type :type-template
          :id "untransformed"
          :template "/untransformed.gui"
          :position [10.0 0.0 0.0 1.0]
          :rotation [0.0 0.0 90.0 0.0]
          :scale [2.0 2.0 1.0 1.0]}
         {:type :type-box
          :template-node-child true
          :id "untransformed/box"
          :parent "untransformed"}
         {:type :type-template
          :id "transformed"
          :template "/transformed.gui"
          :position [10.0 0.0 0.0 1.0]
          :rotation [0.0 0.0 90.0 0.0]
          :scale [2.0 2.0 1.0 1.0]}
         {:type :type-box
          :template-node-child true
          :id "transformed/box"
          :parent "transformed"}]

        :layouts
        [{:name "Unaltered"}
         {:name "Altered Parent"
          :nodes
          [{:type :type-template
            :id "untransformed"
            :template "/untransformed.gui"
            :position [20.0 0.0 0.0 1.0]
            :rotation [0.0 0.0 180.0 0.0]
            :scale [3.0 3.0 1.0 1.0]
            :overridden-fields [gui-position-pb-field-index
                                gui-rotation-pb-field-index
                                gui-scale-pb-field-index]}
           {:type :type-template
            :id "transformed"
            :template "/transformed.gui"
            :position [20.0 0.0 0.0 1.0]
            :rotation [0.0 0.0 180.0 0.0]
            :scale [3.0 3.0 1.0 1.0]
            :overridden-fields [gui-position-pb-field-index
                                gui-rotation-pb-field-index
                                gui-scale-pb-field-index]}]}
         {:name "Altered Child"
          :nodes
          [{:type :type-box
            :template-node-child true
            :id "untransformed/box"
            :parent "untransformed"
            :position [20.0 0.0 0.0 1.0]
            :rotation [0.0 0.0 180.0 0.0]
            :scale [3.0 3.0 1.0 1.0]
            :overridden-fields [gui-position-pb-field-index
                                gui-rotation-pb-field-index
                                gui-scale-pb-field-index]}
           {:type :type-box
            :template-node-child true
            :id "transformed/box"
            :parent "transformed"
            :position [20.0 0.0 0.0 1.0]
            :rotation [0.0 0.0 180.0 0.0]
            :scale [3.0 3.0 1.0 1.0]
            :overridden-fields [gui-position-pb-field-index
                                gui-rotation-pb-field-index
                                gui-scale-pb-field-index]}]}]}}

      (is (= {"Default" {"transformed/box" {:position [10.0 20.0 0.0 1.0]
                                            :rotation [0.0 0.0 180.0 0.0]
                                            :scale [4.0 4.0 1.0 1.0]}
                         "untransformed/box" {:position [10.0 0.0 0.0 1.0]
                                              :rotation [0.0 0.0 90.0 0.0]
                                              :scale [2.0 2.0 1.0 1.0]}}
              "Unaltered" {}
              "Altered Parent" {"transformed/box" {:position [-10.0 0.0 0.0 1.0]
                                                   :rotation [0.0 0.0 -90.0 0.0]
                                                   :scale [6.0 6.0 1.0 1.0]}
                                "untransformed/box" {:position [20.0 0.0 0.0 1.0]
                                                     :rotation [0.0 0.0 180.0 0.0]
                                                     :scale [3.0 3.0 1.0 1.0]}}
              "Altered Child" {"transformed/box" {:position [10.0 40.0 0.0 1.0]
                                                  :rotation [0.0 0.0 -90.0 0.0]
                                                  :scale [6.0 6.0 1.0 1.0]}
                               "untransformed/box" {:position [10.0 40.0 0.0 1.0]
                                                    :rotation [0.0 0.0 -90.0 0.0]
                                                    :scale [6.0 6.0 1.0 1.0]}}}
             (-> (project/get-resource-node project "/importing.gui")
                 (make-built-layout->node->field->value)
                 (round-layout->node->field->value)))))))

(deftest selected-font-style-layout-and-template-overrides
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [scene (test-util/resource-node project "/gui/resources/button.gui")
          node (gui-node scene "text")]
      (is (= "default" (g/node-value node :style)))
      (test-util/prop! node :style "link")
      (is (= "link" (:style (g/node-value node :text-layout))))
      (with-visible-layout! scene "Landscape"
        (test-util/prop! node :style "")
        (is (= "" (:style (g/node-value node :text-layout)))))
      (is (= "link" (g/node-value node :style)))
      (is (= "" (get-in (g/node-value node :layout->prop->override) ["Landscape" :style])))
      (test-util/with-prop [node :style "missing"]
        (is (g/error-fatal? (test-util/prop-error node :style))))
      (let [saved (g/node-value scene :save-value)
            text (coll/first-where #(= "text" (:id %)) (:nodes saved))
            landscape (coll/first-where #(= "Landscape" (:name %)) (:layouts saved))
            override (coll/first-where #(= "text" (:id %)) (:nodes landscape))]
        (is (= "link" (:style text)))
        (is (= "" (:style override)))
        (is (contains? (set (:overridden-fields override)) 51))))))

(deftest selected-font-style-template-override
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [button (test-util/resource-node project "/gui/template_layout/button.gui")
          panel (test-util/resource-node project "/gui/template_layout/panel_button.gui")
          text (gui-node button "text")
          template-text (gui-node panel "button/text")]
      (test-util/prop! text :style "link")
      (is (= "link" (g/node-value template-text :style)))
      (test-util/prop! template-text :style "")
      (is (= "" (g/node-value template-text :style)))
      (let [saved (coll/first-where #(= "button/text" (:id %)) (:nodes (g/node-value panel :save-value)))]
        (is (= "" (:style saved)))
        (is (contains? (set (:overridden-fields saved)) 51)))
      (test-util/prop! text :style "default")
      (is (= "" (g/node-value template-text :style))))))

(deftest missing-style-in-hidden-layout-is-build-error
  (test-util/with-loaded-project "test/resources/gui_project"
    (let [scene (test-util/resource-node project "/gui/resources/button.gui")
          node (gui-node scene "text")]
      (with-visible-layout! scene "Landscape"
        (test-util/prop! node :style "missing"))
      (is (= "default" (g/node-value node :style)))
      (is (g/error-fatal? (g/node-value scene :build-targets))))))

;; Template edits must reject pending scene materializations without losing old
;; snapshots. A newer evaluation-context must rebuild the override tree and
;; saved override mappings on demand, rather than reuse the obsolete result.
(deftest gui-template-materialization-source-snapshot-test
  (doseq [edit [:add :remove :rename]]
    (test-util/with-loaded-project
      (let [scene (project/get-resource-node project "/gui/scene.gui")
            template (project/get-resource-node project "/gui/sub_scene.gui")
            old-evaluation-context (g/make-evaluation-context)
            other-old-evaluation-context (g/make-evaluation-context)
            original-shell (g/node-by-id (g/now) scene)]
        (is (in/shell-node? original-shell))
        (g/materialize-node! scene old-evaluation-context)
        (let [old-node-ids (g/node-value scene :node-ids old-evaluation-context)
              template-node-ids (g/node-value template :node-ids)
              box (template-node-ids "sub_box")
              added (case edit
                      :add (gui/add-gui-node-with-props!
                             template
                             (g/node-value template :node-tree)
                             (test-util/gui-node-type-info workspace gui/BoxNode)
                             {:id "added_during_materialization"}
                             nil)
                      :remove (do (g/transact (g/delete-node box)) nil)
                      :rename (do (g/transact (g/set-property box :id "renamed_during_materialization")) nil))]
          (g/update-system-from-evaluation-context! old-evaluation-context)
          (is (identical? original-shell (g/node-by-id (g/now) scene)))
          (is (not (contains? (g/cache) (g/endpoint scene :node-ids))))
          (let [new-evaluation-context (g/make-evaluation-context)]
            (g/materialize-node! scene new-evaluation-context)
            (let [new-node-ids (g/node-value scene :node-ids new-evaluation-context)]
              (case edit
                :add (do
                       (is (contains? new-node-ids "sub_scene/added_during_materialization"))
                       (is (not (contains? new-node-ids "added_during_materialization")))
                       (is (= 1 (count (g/overrides @(:basis-ref new-evaluation-context) added)))))
                :remove (is (not (contains? new-node-ids "sub_scene/sub_box")))
                :rename (do
                          (is (not (contains? new-node-ids "sub_scene/sub_box")))
                          (is (contains? new-node-ids "sub_scene/renamed_during_materialization"))
                          ;; The saved "sub_box" override must not be applied
                          ;; to a differently named node during fresh loading.
                          (is (= (g/node-value box :manual-size)
                                 (g/node-value (new-node-ids "sub_scene/renamed_during_materialization") :manual-size new-evaluation-context)))))
              (is (= old-node-ids (g/node-value scene :node-ids other-old-evaluation-context)))
              (g/update-system-from-evaluation-context! other-old-evaluation-context)
              (is (identical? original-shell (g/node-by-id (g/now) scene)))
              (g/update-system-from-evaluation-context! new-evaluation-context)
              (g/clear-system-cache!)
              (is (= new-node-ids (g/node-value scene :node-ids))))))))))

;; GUI arc values reach preview/save data; invalid edits report property and
;; build errors without preventing preview.
(deftest gui-text-arc-properties-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")
          authored {:arc-radius -200.0 :arc-angle 120.0}]
      (is (= 100.0 (g/node-value node :arc-radius)))
      (is (= 0.0 (g/node-value node :arc-angle)))
      (doseq [[property value] authored]
        (test-util/prop! node property value))
      (is (= authored (select-keys (g/node-value node :text-data) [:arc-radius :arc-angle])))
      (let [saved (coll/first-where #(= "multi_line_text" (:id %)) (:nodes (g/node-value scene :save-value)))]
        (is (= authored (select-keys saved [:arc-radius :arc-angle]))))
      (let [property (get-in (properties/coalesce [(g/node-value node :_properties)]) [:properties :arc-angle])]
        (properties/set-values! property [999.0])
        (is (= 999.0 (g/node-value node :arc-angle)))
        (is (g/error-fatal? (test-util/prop-error node :arc-angle)))
        (is (g/error-fatal? (g/node-value scene :build-targets))))
      (test-util/prop! node :arc-angle 120.0)
      (test-util/with-prop [node :arc-radius Double/POSITIVE_INFINITY]
        (is (g/error-fatal? (test-util/prop-error node :arc-radius)))
        (is (g/error-fatal? (g/node-value node :own-build-errors)))
        (is (not (g/error? (g/node-value node :text-data))))))))

;; Invalid GUI arc edits retain textbox positioning, guides and framing bounds;
;; correcting the edit restores the curved preview.
(deftest gui-text-invalid-arc-preview-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")]
      (test-util/prop! node :pivot :pivot-nw)
      (let [straight-layout (g/node-value node :text-layout)
            straight-offset (:offset (g/node-value node :text-data))
            straight-aabb (g/node-value node :aabb)
            straight-lines (:line-data (g/node-value node :scene-renderable-user-data))]
        (test-util/prop! node :arc-angle 120.0)
        (let [arc-aabb (g/node-value node :aabb)
              arc-lines (:line-data (g/node-value node :scene-renderable-user-data))]
          (doseq [[property value] [[:arc-angle -1.0]
                                    [:arc-angle 361.0]
                                    [:arc-radius Double/POSITIVE_INFINITY]
                                    [:arc-radius Double/NaN]]]
            (testing (str property " = " value)
              (test-util/with-prop [node property value]
                (is (g/error-fatal? (test-util/prop-error node property)))
                (is (g/error-fatal? (g/node-value scene :build-targets)))
                (is (= straight-layout (g/node-value node :text-layout)))
                (is (= straight-offset (:offset (g/node-value node :text-data))))
                (is (= straight-aabb (g/node-value node :aabb)))
                (is (= straight-lines (:line-data (g/node-value node :scene-renderable-user-data))))
                (is (not (test-util/prop-read-only? node :manual-size))))
              (is (= arc-aabb (g/node-value node :aabb)))
              (is (= arc-lines (:line-data (g/node-value node :scene-renderable-user-data))))
              (is (test-util/prop-read-only? node :manual-size)))))))))

;; Arc mode keeps Line Break editable, ignores stored Size and restores the
;; original textbox layout when disabled.
(deftest gui-text-arc-layout-mode-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")]
      (test-util/prop! node :text "Alpha beta gamma\nDelta epsilon")
      (test-util/prop! node :manual-size [40.0 200.0 0.0])
      (test-util/prop! node :line-break true)
      (let [wrapped (g/node-value node :text-layout)]
        (is (< 2 (:line-count wrapped)))
        (test-util/prop! node :arc-radius 200.0)
        (doseq [angle [90.0 360.0]]
          (test-util/prop! node :arc-angle angle)
          (is (test-util/prop-read-only? node :manual-size))
          (is (not (test-util/prop-read-only? node :line-break)))
          (let [text-layout (g/node-value node :text-layout)
                bounds (g/node-value node :aabb)]
            (test-util/with-prop [node :manual-size [800.0 1000.0 0.0]]
              (is (= bounds (g/node-value node :aabb)))
              (is (= text-layout (g/node-value node :text-layout))))
            (test-util/with-prop [node :text ""]
              (is (< (Math/abs (- (double (:layout-width text-layout))
                                  (double (:layout-width (g/node-value node :text-layout))))) 0.001)))))
        (test-util/prop! node :arc-radius 30.0)
        (test-util/prop! node :arc-angle 90.0)
        (is (< 2 (:line-count (g/node-value node :text-layout))))
        (test-util/with-prop [node :line-break false]
          (is (= 2 (:line-count (g/node-value node :text-layout)))))
        (test-util/prop! node :arc-angle 0.0)
        (is (= wrapped (g/node-value node :text-layout)))
        (is (not (test-util/prop-read-only? node :manual-size)))))))

(defn- line-vertices [renderables]
  (let [vertex-buffer (#'gui/gen-lines-vb renderables)
        component-count (quot (long (:size gui/color-vtx)) Float/BYTES)]
    (coll/into-> (buffers/as-primitive-array (vtx2/buf vertex-buffer) :float) []
      (partition-all component-count)
      (map vec))))

;; GUI outlines reuse native guides and bounds, selecting the additional
;; baseline and center-marker vertices only for selected nodes, with selection
;; colors and world transforms applied.
(deftest gui-text-arc-guide-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")]
      (test-util/prop! node :text "AA\nAA")
      (test-util/prop! node :arc-radius 200.0)
      (doseq [angle [90.0 360.0]]
        (test-util/prop! node :arc-angle angle)
        (let [arc-data (g/node-value node :arc-data)
              outline (g/node-value node :scene-outline-renderable)
              guide (:line-data arc-data)
              selected-lines (:selected-line-data arc-data)
              renderable (assoc outline :world-transform math/identity-mat4)
              transform (doto (Matrix4d.)
                          (.setIdentity)
                          (.setTranslation (Vector3d. 10.0 -5.0 0.0)))
              unselected (line-vertices [renderable])
              selected (line-vertices [(assoc renderable :selected :self-selected :world-transform transform)])
              expected-positions (mapv (fn [[x y z]]
                                         (mapv float [(+ (double x) 10.0) (- (double y) 5.0) z]))
                                       selected-lines)]
          (is (= (:aabb arc-data) (g/node-value node :aabb)))
          (is (identical? guide (:line-data (g/node-value node :scene-renderable-user-data))))
          (is (identical? selected-lines (get-in outline [:user-data :selected-line-data])))
          (is (= (mapv #(mapv float %) guide) (mapv #(subvec % 0 3) unselected)))
          (is (= expected-positions (mapv #(subvec % 0 3) selected)))
          (is (< (count unselected) (count selected)))
          (is (coll/every? #(= (mapv float colors/selected-outline-color) (subvec % 3)) selected)))))))

;; GUI layout overrides preserve base arc settings and serialize the override.
(deftest gui-text-arc-layout-override-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")]
      (test-util/prop! node :arc-radius 200.0)
      (test-util/prop! node :arc-angle 120.0)
      (add-layout! project app-view scene "Portrait")
      (with-visible-layout! scene "Portrait"
        (let [property (get-in (properties/coalesce [(g/node-value node :_properties)]) [:properties :arc-angle])]
          (properties/set-values! property [360.0]))
        (is (= 360.0 (g/node-value node :arc-angle))))
      (is (= 120.0 (g/node-value node :arc-angle)))
      (let [saved (g/node-value scene :save-value)
            base-node (coll/first-where #(= "multi_line_text" (:id %)) (:nodes saved))
            layout (coll/first-where #(= "Portrait" (:name %)) (:layouts saved))
            override (coll/first-where #(= "multi_line_text" (:id %)) (:nodes layout))]
        (is (= 200.0 (:arc-radius base-node)))
        (is (= 120.0 (:arc-angle base-node)))
        (is (= 360.0 (:arc-angle override)))
        (is (contains? (set (:overridden-fields override)) (gui/prop-key->pb-field-index :arc-angle)))))))

;; Arc preview entries use the GUI node origin regardless of the textbox pivot.
(deftest gui-text-arc-origin-test
  (test-util/with-loaded-project
    (let [scene (test-util/resource-node project "/logic/main.gui")
          node (gui-node scene "multi_line_text")]
      (test-util/prop! node :arc-angle 90.0)
      (doseq [pivot [:pivot-center :pivot-nw :pivot-se]
              radius [-200.0 200.0 400.0]]
        (test-util/prop! node :pivot pivot)
        (test-util/prop! node :arc-radius radius)
        (is (= {:arc-radius radius :arc-angle 90.0 :offset [0.0 0.0]}
               (select-keys (g/node-value node :text-data) [:arc-radius :arc-angle :offset])))))))
