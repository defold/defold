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

(ns integration.editor-tab-test
  (:require [cljfx.api :as fx]
            [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.cljfx-form-view :as cljfx-form-view]
            [editor.code.view :as code-view]
            [editor.editor-tab :as editor-tab]
            [editor.gl :as gl]
            [editor.properties-view :as properties-view]
            [editor.scene :as scene]
            [editor.scene-visibility :as scene-visibility]
            [editor.ui :as ui]
            [editor.view :as view]
            [editor.workspace :as workspace]
            [integration.test-util :as test-util]
            [util.coll :as coll])
  (:import [javafx.collections ObservableList]
           [javafx.event Event]
           [javafx.scene Parent Scene]
           [javafx.scene.control SplitPane Tab TabPane]
           [javafx.scene.layout AnchorPane GridPane Region VBox]
           [javafx.stage Stage]))

(set! *warn-on-reflection* true)

(g/defnode TestNonResourceWorkbenchView
  (inherits view/NonResourceWorkbenchView)
  (property parent g/Any))

(defn- make-test-view [parent _opts]
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (g/make-node TestNonResourceWorkbenchView :parent parent)))))

(defn- make-test-tab-spec [_opts]
  {:instance-key ::test-tab
   :title "Test Tab"
   :tooltip "A tab that is not a resource"
   :style-classes #{"test-tab"}
   :make-view-fn make-test-view})

(use-fixtures :once
  (fn with-registered-test-tab-type [run-tests!]
    (editor-tab/register-type! ::test-tab {:make-tab-spec-fn make-test-tab-spec})
    (try
      (run-tests!)
      (finally
        (editor-tab/unregister-type! ::test-tab)))))

(defn- setup-editor-tabs-split!
  "Builds the parts of the editor tab area that the AppView reaches for: a
  SplitPane with a single TabPane, below the quick help controls that
  refresh-tab-panes updates."
  ^SplitPane [app-view]
  (let [editor-tabs-split (SplitPane.)]
    (.add (.getItems editor-tabs-split) (TabPane.))
    (ui/children! (AnchorPane.)
                  [editor-tabs-split
                   (doto (VBox.) (.setId "quick-help-box"))
                   (doto (GridPane.) (.setId "quick-help-items"))])
    (g/transact
      {:undoable false}
      (concat
        (g/set-property app-view :editor-tabs-split editor-tabs-split)
        (g/set-property app-view :localization test-util/localization)))
    editor-tabs-split))

(defn- tab-pane-tabs
  ^ObservableList [^SplitPane editor-tabs-split]
  (.getTabs ^TabPane (first (.getItems editor-tabs-split))))

(defn- open-test-tab! [app-view]
  (app-view/open-editor-tab! app-view test-util/localization ::test-tab {}))

(defn- resize-and-layout! [^Region region width height]
  (.resize region width height)
  (.applyCss region)
  (.layout region))

;; Verifies that resizing leaves hidden plain and wrapped tab content unchanged,
;; then sizes it on selection, guarding against the hidden viewport work in #13227.
(deftest hidden-editor-tab-layout-test
  @(fx/on-fx-thread
     (test-util/with-loaded-project
       (doseq [wrap-content-fn [nil
                                (fn [parent]
                                  (doto (VBox.)
                                    (ui/children! [parent])))]]
         (let [tab-pane (TabPane.)
               tab-spec (assoc (make-test-tab-spec {}) :wrap-content-fn wrap-content-fn)
               ^Tab first-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs tab-pane) tab-spec {})
               ^Tab second-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs tab-pane) tab-spec {})]
           (Scene. tab-pane)
           (.select (.getSelectionModel tab-pane) first-tab)
           (resize-and-layout! tab-pane 400.0 300.0)

           (let [first-bounds (.getLayoutBounds (.getContent first-tab))]
             (is (pos? (.getWidth first-bounds)))
             (is (pos? (.getHeight first-bounds)))

             (.select (.getSelectionModel tab-pane) second-tab)
             (resize-and-layout! tab-pane 640.0 480.0)

             (let [second-bounds (.getLayoutBounds (.getContent second-tab))]
               (is (= first-bounds (.getLayoutBounds (.getContent first-tab))))
               (is (> (.getWidth second-bounds) (.getWidth first-bounds)))
               (is (> (.getHeight second-bounds) (.getHeight first-bounds)))

               (.select (.getSelectionModel tab-pane) first-tab)
               (resize-and-layout! tab-pane 640.0 480.0)
               (is (= second-bounds (.getLayoutBounds (.getContent first-tab)))))))))))

;; Verifies that moving a tab between groups keeps each group's selected content
;; responsive to resizing, guarding against using the globally active tab as the layout condition.
(deftest selected-editor-tabs-in-split-groups-layout-test
  @(fx/on-fx-thread
     (test-util/with-loaded-project
       (let [editor-tabs-split (SplitPane.)
             first-pane (TabPane.)
             second-pane (TabPane.)
             ^Tab first-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs first-pane) (make-test-tab-spec {}) {})
             ^Tab second-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs first-pane) (make-test-tab-spec {}) {})]
         (.add (.getItems editor-tabs-split) first-pane)
         (.add (.getItems editor-tabs-split) second-pane)
         (Scene. editor-tabs-split)
         (.select (.getSelectionModel first-pane) second-tab)
         (resize-and-layout! editor-tabs-split 800.0 300.0)

         (.remove (.getTabs first-pane) second-tab)
         (.add (.getTabs second-pane) second-tab)
         (.select (.getSelectionModel first-pane) first-tab)
         (.select (.getSelectionModel second-pane) second-tab)
         (resize-and-layout! editor-tabs-split 800.0 300.0)

         (let [first-bounds (.getLayoutBounds (.getContent first-tab))
               second-bounds (.getLayoutBounds (.getContent second-tab))]
           (is (pos? (.getWidth first-bounds)))
           (is (pos? (.getHeight first-bounds)))
           (is (pos? (.getWidth second-bounds)))
           (is (pos? (.getHeight second-bounds)))

           (resize-and-layout! editor-tabs-split 1040.0 400.0)
           (is (> (.getWidth (.getLayoutBounds (.getContent first-tab))) (.getWidth first-bounds)))
           (is (> (.getHeight (.getLayoutBounds (.getContent first-tab))) (.getHeight first-bounds)))
           (is (> (.getWidth (.getLayoutBounds (.getContent second-tab))) (.getWidth second-bounds)))
           (is (> (.getHeight (.getLayoutBounds (.getContent second-tab))) (.getHeight second-bounds))))))))

;; Verifies that selecting a previously resized scene tab renders at its current
;; size immediately, preventing one frame that stretches the old scene image.
(deftest selected-scene-tab-refreshes-after-layout-test
  @(fx/on-fx-thread
     (test-util/with-loaded-project
       (let [rendered-bounds (atom {})]
         (with-redefs [scene/refresh-scene-view!
                       (fn [view-id _dt]
                         (swap! rendered-bounds assoc view-id
                                (.getLayoutBounds ^Parent (g/node-value view-id :parent))))
                       scene/suspend-scene-view! (fn [_view-id])
                       scene/resume-scene-view! (fn [_view-id])]
           (let [tab-pane (TabPane.)
                 tab-spec (assoc (make-test-tab-spec {}) :view-type {:id :scene})
                 ^Tab first-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs tab-pane) tab-spec {})
                 ^Tab second-tab (app-view/make-editor-tab! app-view test-util/localization (.getTabs tab-pane) tab-spec {})]
             (Scene. tab-pane)
             (resize-and-layout! tab-pane 400.0 300.0)

             (doseq [[width height] [[640.0 480.0] [320.0 240.0]]]
               (.select (.getSelectionModel tab-pane) second-tab)
               (resize-and-layout! tab-pane width height)

               (let [expected-bounds (.getLayoutBounds (.getContent second-tab))]
                 (is (not= expected-bounds (.getLayoutBounds (.getContent first-tab))))
                 (reset! rendered-bounds {})
                 (.select (.getSelectionModel tab-pane) first-tab)

                 (is (= expected-bounds (.getLayoutBounds (.getContent first-tab))))
                 (is (= {(editor-tab/view-node-id first-tab) expected-bounds}
                        @rendered-bounds))))))))))

(deftest open-non-resource-tab-test
  (test-util/with-loaded-project
    (let [editor-tabs-split (setup-editor-tabs-split! app-view)
          ^Tab tab (open-test-tab! app-view)
          view-id (editor-tab/view-node-id tab)]

      (testing "it opens as an editor tab"
        (is (= [tab] (vec (tab-pane-tabs editor-tabs-split))))
        (is (= "Test Tab" (.getText tab)))
        (is (contains? (set (.getStyleClass tab)) "test-tab"))
        (is (g/node-instance? view/NonResourceWorkbenchView view-id)))

      (testing "it has no resource"
        (g/with-evaluation-context [evaluation-context (g/make-evaluation-context)]
          (is (nil? (editor-tab/resource-node-id tab evaluation-context))))
        (is (= {} (get (g/node-value app-view :open-views) view-id)))
        (is (not (contains? (set (g/node-value app-view :open-resource-nodes)) nil))))

      (testing "opening it again selects the same tab"
        (is (identical? tab (open-test-tab! app-view)))
        (is (= [tab] (vec (tab-pane-tabs editor-tabs-split)))))

      (testing "its title survives a tab refresh"
        (g/node-value app-view :refresh-tab-panes)
        (is (= "Test Tab" (.getText tab))))

      (testing "resource synchronization does not close it"
        (app-view/remove-invalid-tabs! (.getItems editor-tabs-split)
                                       (g/node-value app-view :open-views))
        (is (= [tab] (vec (tab-pane-tabs editor-tabs-split))))))))

;; Switching away from a scene must disconnect both sidebars, even while
;; the scene tab remains open and its view still has an outline.
(deftest non-resource-tab-clears-sidebars-test
  ;; Initialize JOGL off the FX thread, as the editor does at startup.
  ;; Its first AWT call can otherwise deadlock scene layout on macOS.
  (gl/info)
  (test-util/with-loaded-project
    (let [prefs (test-util/make-test-prefs)

          resource
          (workspace/find-resource workspace "/logic/atlas_sprite.collection")

          [app-view properties-view editor-tabs-split]
          (ui/run-now
            (let [root (ui/load-fxml "editor.fxml")
                  stage (doto (Stage.) (.setScene (Scene. root)))
                  _ (.applyCss root)
                  editor-tabs-split (.lookup root "#editor-tabs-split")
                  menu-bar (.lookup root "#menu-bar")

                  [app-view]
                  (app-view/make-app-view project stage menu-bar editor-tabs-split prefs test-util/localization)

                  properties-view (properties-view/make-properties-view)

                  scene-visibility
                  (scene-visibility/make-scene-visibility-node! prefs app-view)]
              (g/transact
                {:undoable false}
                [(g/connect project :_node-id app-view :project-id)
                 (g/connect project :selected-node-properties-by-resource-node app-view :selected-node-properties-by-resource-node)
                 (g/connect properties-view :_node-id app-view :properties-view)
                 (g/connect scene-visibility :_node-id app-view :scene-visibility)])
              (.applyCss root)
              [app-view properties-view editor-tabs-split]))]
      (try
        ;; The scene replaces its pending view on the FX thread.
        (let [completion
              (ui/run-now
                (is (app-view/open-resource! app-view prefs test-util/localization project resource))
                (let [view (g/node-value app-view :active-view)
                      load-state (g/node-value view :load-state)]
                  (:completion @load-state)))]
          (is (= :ready (deref completion 30000 ::timeout))))
        (ui/run-now
          (is (= resource (g/node-value app-view :active-resource)))
          (is (coll/not-empty (g/valid-node-value app-view :active-outline)))
          (is (coll/not-empty (g/valid-node-value properties-view :displayed-node-properties)))

          (let [tab (open-test-tab! app-view)]
            (is (identical? tab (g/node-value app-view :active-tab)))
            (is (nil? (g/node-value app-view :active-outline)))
            (is (nil? (g/node-value properties-view :displayed-node-properties)))
            ;; The old scene also reports nil when its selection clears.
            (is (= (editor-tab/view-node-id tab)
                   (g/node-feeding-into properties-view :displayed-node-properties)))))
        (finally
          (ui/run-now
            (doseq [^Tab tab (tab-pane-tabs editor-tabs-split)]
              (Event/fireEvent tab (Event. Tab/CLOSED_EVENT))))
          ;; Tab deletion is queued until after the close event.
          (test-util/await-queued-ui-actions!))))))

(deftest close-non-resource-tab-test
  (test-util/with-loaded-project
    (setup-editor-tabs-split! app-view)
    (let [game-project (test-util/resource-node project "/game.project")
          ^Tab tab (open-test-tab! app-view)
          view-id (editor-tab/view-node-id tab)]
      (test-util/with-ui-run-later-rebound
        (Event/fireEvent tab (Event. Tab/CLOSED_EVENT)))

      (testing "closing it disposes its view node without deleting project resource nodes"
        (is (nil? (g/node-by-id view-id)))
        (is (g/node-by-id game-project)))

      (testing "closing it detaches the view from the tab"
        (is (nil? (editor-tab/view-node-id tab)))
        (is (not (contains? (g/node-value app-view :open-views) view-id)))))))

(deftest remove-invalid-tabs-test
  (test-util/with-loaded-project
    (let [editor-tabs-split (setup-editor-tabs-split! app-view)
          ;; A resource-backed view whose resource node is gone reports no view
          ;; data, which is how its tab is closed during resource
          ;; synchronization.
          resourceless-view (first
                              (g/tx-nodes-added
                                (g/transact
                                  {:undoable false}
                                  (g/make-node view/WorkbenchView))))
          tab (doto (Tab. "Gone")
                (editor-tab/set-view-node-id! resourceless-view))]
      (g/transact
        {:undoable false}
        (g/connect resourceless-view :view-data app-view :open-views))
      (.add (tab-pane-tabs editor-tabs-split) tab)
      (app-view/remove-invalid-tabs! (.getItems editor-tabs-split)
                                     (g/node-value app-view :open-views))
      (is (= [] (vec (tab-pane-tabs editor-tabs-split)))))))

;; Resource views supply outline data, while both code/text views and views
;; without a resource supply nil instead of relying on pane type checks.
(deftest resource-view-outline-test
  (test-util/with-loaded-project
    (let [resource-node
          (test-util/resource-node project "/logic/atlas_sprite.collection")

          [scene-view code-view non-resource-view]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [scene-view scene/SceneView
                             code-view [code-view/CodeEditorView
                                        :gutter-view (code-view/->CodeEditorGutterView)]
                             _non-resource-view view/NonResourceWorkbenchView]
                (view/connect-resource-node scene-view resource-node)
                (view/connect-resource-node code-view resource-node))))]
      (is (= (g/node-value resource-node :node-outline)
             (g/node-value scene-view :node-outline)))
      (is (nil? (g/node-value code-view :node-outline)))
      (is (nil? (g/node-value non-resource-view :node-outline))))))

(g/defnode TestViewPropertyData
  (property selected-node-properties g/Any)
  (property resource-properties g/Any)
  (property preview-overrides g/Any))

;; Views control property presentation without changing shared selection data;
;; code/text eligibility, form suppression, and scene previews stay independent.
(deftest view-displayed-properties-test
  (test-util/with-loaded-project
    (let [selected [{:node-id 1 :properties {:test {:value 7}}}]

          [data scene-view code-view form-view]
          (g/tx-nodes-added
            (g/transact
              (g/make-nodes [data [TestViewPropertyData
                                   :selected-node-properties selected
                                   :resource-properties {:properties {:test {:visible false}}}]
                             scene-view scene/SceneView
                             code-view [code-view/CodeEditorView
                                        :gutter-view (code-view/->CodeEditorGutterView)]
                             form-view cljfx-form-view/CljfxFormView]
                (g/connect data :selected-node-properties scene-view :selected-node-properties)
                (g/connect data :selected-node-properties code-view :selected-node-properties)
                (g/connect data :selected-node-properties form-view :selected-node-properties)
                (g/connect data :resource-properties code-view :resource-properties)
                (g/connect data :preview-overrides scene-view :preview-overrides))))]
      (testing "A resource with hidden properties suppresses only code/text presentation"
        (is (= selected (g/node-value scene-view :displayed-node-properties)))
        (is (nil? (g/node-value code-view :displayed-node-properties)))
        (is (nil? (g/node-value form-view :displayed-node-properties))))
      (testing "A visible resource property forwards the original selection data"
        (g/set-property! data :resource-properties {:properties {:test {}}})
        (is (= selected (g/node-value code-view :displayed-node-properties)))
        (is (nil? (g/node-value form-view :displayed-node-properties))))
      (testing "Scene preview values affect presentation while selection data stays unchanged"
        (g/set-property! data :preview-overrides {1 {:test 9}})
        (is (= 9 (get-in (g/node-value scene-view :displayed-node-properties) [0 :properties :test :value])))
        (is (= selected (g/node-value data :selected-node-properties)))
        (is (= selected (g/node-value code-view :displayed-node-properties))))
      (testing "An empty selection remains distinct from an unavailable properties pane"
        (g/set-property! data :selected-node-properties [])
        (is (= [] (g/node-value scene-view :displayed-node-properties)))
        (is (= [] (g/node-value code-view :displayed-node-properties)))
        (g/set-property! data :resource-properties nil)
        (is (nil? (g/node-value code-view :displayed-node-properties))))
      (testing "Resource property errors suppress code/text presentation"
        (g/set-property! data :resource-properties (g/error-fatal "Invalid resource properties"))
        (is (nil? (g/node-value code-view :displayed-node-properties)))))))
