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

(ns integration.curve-view-test
  (:require [clojure.test :refer :all]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.camera :as camera]
            [editor.curve-view :as curve-view]
            [editor.handler :as handler]
            [editor.mouse-binding :as mouse-binding]
            [editor.mouse-binding-test :refer [with-mouse-bindings]]
            [editor.properties :as properties]
            [editor.scene :as scene]
            [editor.scene-selection :as selection]
            [editor.types :as types]
            [editor.ui :as ui]
            [integration.test-util :as test-util]
            [internal.graph.types :as gt])
  (:import [editor.curve_view SubSelectionProvider]
           [javafx.event Event]
           [javafx.scene Node]
           [javafx.scene.control Tab]
           [javafx.scene.layout AnchorPane Region]
           [javax.vecmath Point3d]))

(set! *warn-on-reflection* true)

(defn- world->screen [view x y]
  (let [world-p (Point3d. x y 0.0)
        camera (g/node-value view :camera)
        viewport (g/node-value view :viewport)
        screen-p (camera/camera-project camera viewport world-p)]
    [(.x screen-p) (.y screen-p)]))

(defn- mouse-move! [view world-x world-y]
  (let [[x y] (world->screen view world-x world-y)]
    (test-util/mouse-move! view x y)))

(defn- mouse-click!
  ([view world-x world-y]
   (mouse-click! view world-x world-y []))
  ([view world-x world-y modifiers]
   (let [[x y] (world->screen view world-x world-y)]
     (test-util/mouse-click! view x y modifiers))))

(defn- mouse-dbl-click!
  ([view world-x world-y]
   (mouse-dbl-click! view world-x world-y []))
  ([view world-x world-y modifiers]
   (let [[x y] (world->screen view world-x world-y)]
     (test-util/mouse-dbl-click! view x y modifiers))))

(defn- mouse-drag! [view world-x0 world-y0 world-x1 world-y1]
  (let [[x0 y0] (world->screen view world-x0 world-y0)
        [x1 y1] (world->screen view world-x1 world-y1)]
    (test-util/mouse-drag! view x0 y0 x1 y1)))

(defn- sub-selection [app-view node-id property]
  (->> (g/node-value app-view :sub-selection)
       (filterv (fn [[nid prop sub-sel]] (and (= node-id nid) (= property prop) sub-sel)))
       (mapv last)))

(defn- make-curve-view! [app-view width height]
  (let [[curve-view]
        (ui/run-now (curve-view/make-view! app-view test-util/localization {}))]
    (g/transact
      {:undoable false}
      (g/set-property curve-view :viewport (types/->Region 0 width 0 height)))
    curve-view))

(defn- curve-controller [view]
  (reduce
    (fn [_ arc]
      (let [source-node-id (gt/source-id arc)]
        (when (g/node-instance? curve-view/CurveController source-node-id)
          (reduced source-node-id))))
    nil
    (g/inputs (g/now) view :input-handlers)))

;; GL panes expose cleanup immediately; callers own disposal even when a
;; resource tab closes before the pane's first layout.
(deftest gl-pane-disposal-test
  (test-util/with-loaded-project
    (ui/run-now
      (testing "The GL helper returns cleanup without attaching it to a tab"
        (let [[view-id]
              (g/tx-nodes-added (g/transact (g/make-node scene/SceneView)))

              tab (Tab.)

              [^Region pane dispose!]
              (scene/make-gl-pane! view-id {:tab tab :camera (camera/make-camera)})]
          (try
            (is (nil? (ui/on-closed tab)))
            (scene/suspend-scene-view! view-id)
            (.resize pane 400.0 300.0)
            (.layout pane)
            (is (= (types/->Region 0 400.0 0 300.0) (g/node-value view-id :viewport)))
            (is (nil? (ui/on-closed tab)))
            (let [dispatcher (.getEventDispatcher pane)]
              (Event/fireEvent tab (Event. Tab/CLOSED_EVENT))
              (is (identical? dispatcher (.getEventDispatcher pane)))
              (is (not (identical? ui/null-event-dispatcher dispatcher))))
            (finally
              (dispose!)))
          (is (identical? ui/null-event-dispatcher (.getEventDispatcher pane)))))
      (testing "Resource views attach cleanup to their tab before layout"
        (let [tab (Tab.)

              view-id
              (scene/make-view (AnchorPane.)
                               (test-util/resource-node project "/logic/atlas_sprite.collection")
                               {:tab tab
                                :app-view app-view
                                :prefs (test-util/make-test-prefs)
                                :select-fn (partial app-view/select app-view)})

              pane (.getParent ^Node (g/node-value view-id :image-view))]
          (is (some? (ui/on-closed tab)))
          (Event/fireEvent tab (Event. Tab/CLOSED_EVENT))
          (is (identical? ui/null-event-dispatcher (.getEventDispatcher pane)))))
      (testing "Curve views pass cleanup to their owner"
        (let [[view-id _ dispose!]
              (curve-view/make-view! app-view test-util/localization {})

              pane (.getParent ^Node (g/node-value view-id :image-view))]
          (dispose!)
          (is (identical? ui/null-event-dispatcher (.getEventDispatcher pane))))))))

(deftest selection
  (test-util/with-loaded-project
    (let [curve-view (make-curve-view! app-view 400 400)
          node-id (test-util/open-tab! project app-view "/particlefx/fireworks_big.particlefx")
          emitter (:node-id (test-util/outline node-id [0]))
          modifier (first selection/toggle-modifiers)]
      (app-view/select! app-view [emitter])
      (are [x y mods selection] (do
                                  (mouse-click! curve-view x y mods)
                                  (= selection (sub-selection app-view emitter :particle-key-alpha)))
        0.0 0.0 [] [1]
        0.11 0.99 [] [2]
        0.0 0.0 [modifier] [2 1]
        0.11 0.99 [modifier] [1]))))

(defn- cp [nid property idx]
  (some-> (g/node-value nid property)
          (types/geom-aabbs [idx])
          (get idx)
          first
          (subvec 0 2)))

(defn- cp? [exp act]
  (if act
    (let [delta (mapv - exp act)]
      (->> (mapv * delta delta)
           (reduce +)
           (Math/sqrt)
           (> 1.0E-2)))
    false))

(deftest move-control-point
  (test-util/with-loaded-project
    (let [curve-view (make-curve-view! app-view 800 400)
          node-id (test-util/open-tab! project app-view "/particlefx/fireworks_big.particlefx")
          emitter (:node-id (test-util/outline node-id [0]))
          original-curve (g/node-value emitter :particle-key-alpha)]
      (app-view/select! app-view [emitter])
      (mouse-move! curve-view -100.0 -100.0)
      (mouse-move! curve-view 0.0 0.0)
      (mouse-drag! curve-view 0.0 0.0 0.1 0.1)
      (is (cp? [0.0 0.1] (cp emitter :particle-key-alpha 1)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      ;; X limit for first control point
      (mouse-drag! curve-view 0.0 0.1 0.1 0.1)
      (is (cp? [0.0 0.1] (cp emitter :particle-key-alpha 1)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      (mouse-drag! curve-view 0.0 0.1 -0.1 0.1)
      (is (cp? [0.0 0.1] (cp emitter :particle-key-alpha 1)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      ;; Box selection
      (mouse-drag! curve-view -1.0 -1.0 0.2 1.0)
      ;; Multi-selection movement
      (mouse-drag! curve-view 0.0 0.1 0.0 0.2)
      (is (cp? [0.00 0.20] (cp emitter :particle-key-alpha 1)))
      (is (cp? [0.11 1.09] (cp emitter :particle-key-alpha 2)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      ;; X limit for second control point
      (mouse-drag! curve-view 0.11 1.09 -0.1 1.09)
      (is (< (first (cp emitter :particle-key-alpha 1))
             (first (cp emitter :particle-key-alpha 2))))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha)))))

(deftest add-delete-control-point
  (test-util/with-loaded-project
    (let [curve-view (make-curve-view! app-view 800 400)
          node-id (test-util/open-tab! project app-view "/particlefx/fireworks_big.particlefx")
          emitter (:node-id (test-util/outline node-id [0]))
          controller (curve-controller curve-view)
          context (handler/->context :curve-view {} (SubSelectionProvider. app-view))
          original-curve (g/node-value emitter :particle-key-alpha)]
      (app-view/select! app-view [emitter])
      ; First control point can't be deleted
      (mouse-dbl-click! curve-view 0.0 0.0)
      (is (cp? [0.0 0.0] (cp emitter :particle-key-alpha 1)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      ; But second can
      (mouse-dbl-click! curve-view 0.05 0.5)
      (is (cp? [0.05 0.62] (cp emitter :particle-key-alpha 9)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      (mouse-dbl-click! curve-view 0.05 0.62)
      (is (nil? (cp emitter :particle-key-alpha 9)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
      ; Emitter changes are undoable, but controller changes are not
      (g/undo! :undo/global)
      (is (cp? [0.05 0.62] (cp emitter :particle-key-alpha 9)))
      (is (nil? (g/node-value controller :handle)))
      (mouse-move! curve-view 0.05 0.62)
      (g/redo! :undo/global)
      (is (nil? (cp emitter :particle-key-alpha 9)))
      (is (nil? (g/node-value controller :handle)))
      ; Delete through handler
      (mouse-drag! curve-view 0.0 -2.0 1.0 2.0)
      (test-util/handler-run :edit.delete [context] {})
      (is (every? (fn [i] (nil? (cp emitter :particle-key-alpha (+ i 2)))) (range 6)))
      (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha)))))

(deftest add-delete-control-point-mouse-binding-override
  (test-util/with-loaded-project
    (with-mouse-bindings
      (mouse-binding/register!
        ::curve-view/curve-view-camera
        "Curve Editor"
        [{:command :curve-view.add-control-point
          :action ["Add Control Point"]
          :binding {:button :middle :modifiers #{}}}
         {:command :curve-view.delete-control-point
          :action ["Delete Control Point"]
          :binding {:button :secondary :modifiers #{}}}])
      (let [view (make-curve-view! app-view 800 400)
            node-id (test-util/open-tab! project app-view "/particlefx/fireworks_big.particlefx")
            emitter (:node-id (test-util/outline node-id [0]))
            original-curve (g/node-value emitter :particle-key-alpha)
            controller (curve-controller view)
            point-count #(properties/curve-point-count (g/node-value emitter :particle-key-alpha))]
        (app-view/select! app-view [emitter])
        (is (= 8 (point-count)))
        (let [[x y] (world->screen view 0.05 0.5)
              tool-picking-rect (selection/calc-picking-rect [x y 0.0] [x y 0.0])]
          (g/transact
            {:undoable false}
            (g/set-property view :tool-picking-rect tool-picking-rect))
          (is (= :curve (first (g/node-value view :curve-handle))))
          (curve-view/handle-input controller nil {:type :mouse-pressed
                                                   :button :middle
                                                   :click-count 1
                                                   :modifiers #{}
                                                   :world-pos (Point3d. 0.05 0.5 0.0)}
                                   nil))
        (is (= 9 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
        (let [[x y] (world->screen view 0.05 0.62)
              tool-picking-rect (selection/calc-picking-rect [x y 0.0] [x y 0.0])]
          (g/transact
            {:undoable false}
            (g/set-property view :tool-picking-rect tool-picking-rect))
          (is (= :control-point (first (g/node-value view :curve-handle))))
          (curve-view/handle-input controller nil {:type :mouse-pressed
                                                   :button :secondary
                                                   :click-count 1
                                                   :modifiers #{}
                                                   :world-pos (Point3d. 0.05 0.62 0.0)}
                                   nil))
        (is (= 8 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
        ; Double-click should still add/delete despite mouse binding overrides
        (mouse-dbl-click! view 0.05 0.5)
        (is (= 9 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
        (mouse-dbl-click! view 0.05 0.62)
        (is (= 8 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))))))

(deftest add-delete-control-point-persisted-mouse-binding-override
  (test-util/with-loaded-project
    (with-mouse-bindings
      (mouse-binding/register!
        ::curve-view/curve-view-camera
        "Curve Editor"
        [{:command :curve-view.add-control-point
          :action ["Add Control Point"]
          :binding {:button :primary :modifiers #{:shift}}}
         {:command :curve-view.delete-control-point
          :action ["Delete Control Point"]
          :binding {:button :primary :modifiers #{:alt}}}])
      (mouse-binding/set-user-overrides!
        {::curve-view/curve-view-camera
         {:curve-view.add-control-point
          {:bindings [{:button :middle :modifiers #{}}]}
          :curve-view.delete-control-point
          {:bindings [{:button :secondary :modifiers #{}}]}}})
      (let [view (make-curve-view! app-view 800 400)
            node-id (test-util/open-tab! project app-view "/particlefx/fireworks_big.particlefx")
            emitter (:node-id (test-util/outline node-id [0]))
            original-curve (g/node-value emitter :particle-key-alpha)
            controller (curve-controller view)
            point-count #(properties/curve-point-count (g/node-value emitter :particle-key-alpha))]
        (app-view/select! app-view [emitter])
        (is (= 8 (point-count)))
        (let [[x y] (world->screen view 0.05 0.5)
              tool-picking-rect (selection/calc-picking-rect [x y 0.0] [x y 0.0])]
          (g/transact
            {:undoable false}
            (g/set-property view :tool-picking-rect tool-picking-rect))
          (is (= :curve (first (g/node-value view :curve-handle))))
          (curve-view/handle-input controller nil {:type :mouse-pressed
                                                   :button :middle
                                                   :click-count 1
                                                   :modifiers #{}
                                                   :world-pos (Point3d. 0.05 0.5 0.0)}
                                   nil))
        (is (= 9 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))
        (let [[x y] (world->screen view 0.05 0.62)
              tool-picking-rect (selection/calc-picking-rect [x y 0.0] [x y 0.0])]
          (g/transact
            {:undoable false}
            (g/set-property view :tool-picking-rect tool-picking-rect))
          (is (= :control-point (first (g/node-value view :curve-handle))))
          (curve-view/handle-input controller nil {:type :mouse-pressed
                                                   :button :secondary
                                                   :click-count 1
                                                   :modifiers #{}
                                                   :world-pos (Point3d. 0.05 0.62 0.0)}
                                   nil))
        (is (= 8 (point-count)))
        (test-util/ensure-number-type-preserving! original-curve (g/node-value emitter :particle-key-alpha))))))
