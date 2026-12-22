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

(ns editor.fxui
  (:require [cljfx.api :as fx]
            [cljfx.coerce :as fx.coerce]
            [cljfx.component :as fx.component]
            [cljfx.composite :as fx.composite]
            [cljfx.fx.anchor-pane :as fx.anchor-pane]
            [cljfx.fx.button :as fx.button]
            [cljfx.fx.check-box :as fx.check-box]
            [cljfx.fx.color-picker :as fx.color-picker]
            [cljfx.fx.column-constraints :as fx.column-constraints]
            [cljfx.fx.grid-pane :as fx.grid-pane]
            [cljfx.fx.h-box :as fx.h-box]
            [cljfx.fx.image-view :as fx.image-view]
            [cljfx.fx.label :as fx.label]
            [cljfx.fx.list-cell :as fx.list-cell]
            [cljfx.fx.menu-button :as fx.menu-button]
            [cljfx.fx.pane :as fx.pane]
            [cljfx.fx.password-field :as fx.password-field]
            [cljfx.fx.region :as fx.region]
            [cljfx.fx.scroll-pane :as fx.scroll-pane]
            [cljfx.fx.slider :as fx.slider]
            [cljfx.fx.stack-pane :as fx.stack-pane]
            [cljfx.fx.stage :as fx.stage]
            [cljfx.fx.svg-path :as fx.svg-path]
            [cljfx.fx.tab-pane :as fx.tab-pane]
            [cljfx.fx.text-area :as fx.text-area]
            [cljfx.fx.text-field :as fx.text-field]
            [cljfx.fx.toggle-button :as fx.toggle-button]
            [cljfx.fx.tooltip :as fx.tooltip]
            [cljfx.fx.tree-view :as fx.tree-view]
            [cljfx.fx.v-box :as fx.v-box]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [cljfx.prop :as fx.prop]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.color-dropper :as color-dropper]
            [editor.editor-extensions.ui-docs :as ui-docs]
            [editor.error-reporting :as error-reporting]
            [editor.future :as future]
            [editor.graph-observer :as graph-observer]
            [editor.localization :as localization]
            [editor.os :as os]
            [editor.prefs :as prefs]
            [editor.system :as system]
            [editor.ui :as ui]
            [editor.util :as util]
            [util.coll :as coll]
            [util.fn :as fn])
  (:import [clojure.lang MultiFn]
           [com.defold.control ButtonWithCappedMinWidth ListCell ResizableImageView]
           [java.util Collection]
           [java.util.concurrent CompletionException]
           [javafx.animation Animation KeyFrame KeyValue SequentialTransition Timeline TranslateTransition]
           [javafx.application Platform]
           [javafx.beans Observable]
           [javafx.beans.binding Bindings]
           [javafx.beans.property ReadOnlyProperty]
           [javafx.beans.value ChangeListener ObservableValue]
           [javafx.collections ObservableList]
           [javafx.css PseudoClass]
           [javafx.event Event EventHandler]
           [javafx.geometry Bounds Insets]
           [javafx.scene Node Parent]
           [javafx.scene.control ChoiceBox ComboBoxBase Control ControlHelper ListView MenuButton ScrollPane Slider TextInputControl Tooltip]
           [javafx.scene.control.skin ScrollPaneSkin SliderSkin]
           [javafx.scene.input DragEvent KeyCode KeyEvent MouseEvent]
           [javafx.scene.layout Region StackPane]
           [javafx.scene.paint Color]
           [javafx.scene.shape SVGPath]
           [javafx.stage PopupWindow PopupWindow$AnchorLocation Window]
           [javafx.util Callback Duration]))

(set! *warn-on-reflection* true)

(defn- read-endpoint [endpoint]
  (g/maybe-node-value (g/endpoint-node-id endpoint)
                      (g/endpoint-label endpoint)
                      (ui/lifecycle-evaluation-context)))

(def ext-graph-value
  "Supplies a graph :endpoint's value to :desc under :key (default :value).

  The tree must provide a scope via ui/ext-with-evaluation-context. Read from
  that scope on every advance, even when another change triggered the render
  before the app-view observer delivered the invalidation."
  (reify fx.lifecycle/Lifecycle
    (create [_ {:keys [endpoint desc key] :or {key :value}} opts]
      (let [value (read-endpoint endpoint)

            unsubscribe!
            (graph-observer/subscribe! endpoint (:fx.opt/request-render opts))]
        (try
          (with-meta
            {:endpoint endpoint
             :unsubscribe! unsubscribe!
             :child (fx.lifecycle/create fx.lifecycle/dynamic
                                         (some-> desc (assoc key value))
                                         opts)}
            ui/child-instance-meta)
          (catch Throwable error
            (unsubscribe!)
            (throw error)))))
    (advance [_ {:keys [endpoint child unsubscribe!] :as component}
              {next-endpoint :endpoint :keys [desc key] :or {key :value}}
              opts]
      (let [value (read-endpoint next-endpoint)

            next-child
            (fx.lifecycle/advance fx.lifecycle/dynamic
                                  child
                                  (some-> desc (assoc key value))
                                  opts)]
        (if (= endpoint next-endpoint)
          (assoc component :child next-child)
          (let [unsubscribe-next!
                (graph-observer/subscribe! next-endpoint (:fx.opt/request-render opts))]
            (unsubscribe!)
            (assoc component
              :endpoint next-endpoint
              :child next-child
              :unsubscribe! unsubscribe-next!)))))
    (delete [_ {:keys [unsubscribe! child]} opts]
      (unsubscribe!)
      (fx.lifecycle/delete fx.lifecycle/dynamic child opts))))

(def ext-with-instances
  "Owns a map of dynamic :inputs and supplies their instances to :desc.

  The instances map is injected under :key (default :instances), including nil
  values. Inputs advance before :desc and are deleted after it. A nil :desc
  unmounts the child without unmounting the inputs."
  (let [inputs-lifecycle (fx.lifecycle/map-of fx.lifecycle/dynamic)]
    (reify fx.lifecycle/Lifecycle
      (create [_ {:keys [inputs desc key] :or {key :instances}} opts]
        (let [inputs (fx.lifecycle/create inputs-lifecycle inputs opts)]
          (with-meta
            {:inputs inputs
             :child (fx.lifecycle/create fx.lifecycle/dynamic
                                         (some-> desc (assoc key (fx.component/instance inputs)))
                                         opts)}
            ui/child-instance-meta)))
      (advance [_ {:keys [child] :as component} {:keys [inputs desc key] :or {key :instances}} opts]
        (let [inputs
              (fx.lifecycle/advance inputs-lifecycle (:inputs component) inputs opts)]
          (assoc component
            :inputs inputs
            :child (fx.lifecycle/advance fx.lifecycle/dynamic child
                                         (some-> desc (assoc key (fx.component/instance inputs)))
                                         opts))))
      (delete [_ {:keys [inputs child]} opts]
        (fx.lifecycle/delete fx.lifecycle/dynamic child opts)
        (fx.lifecycle/delete inputs-lifecycle inputs opts)))))

(defn event->window
  ^Window [^Event event]
  (.getWindow (.getScene ^Node (.getSource event))))

(defn identity-aware-observable-list-mutator [get-list-fn]
  (let [set-all! #(.setAll ^ObservableList (get-list-fn %1) ^Collection %2)]
    (reify fx.mutator/Mutator
      (assign! [_ instance coerce value]
        (set-all! instance (coerce value)))
      (replace! [_ instance coerce old-value new-value]
        (when-not (identical? old-value new-value)
          (set-all! instance (coerce new-value))))
      (retract! [_ instance _ _]
        (set-all! instance [])))))

(def ^:private tuple-lifecycle-instance-meta
  {`fx.component/instance #(mapv fx.component/instance %)})

(defn tuple-lifecycle [& lifecycles]
  (let [lifecycles (vec lifecycles)
        len (count lifecycles)]
    (reify fx.lifecycle/Lifecycle
      (create [_ descs opts]
        (assert (= len (count descs)))
        (with-meta (mapv #(fx.lifecycle/create %1 %2 opts) lifecycles descs)
          tuple-lifecycle-instance-meta))
      (advance [_ components descs opts]
        (assert (= len (count descs)))
        (with-meta (mapv #(fx.lifecycle/advance %1 %2 %3 opts) lifecycles components descs)
          tuple-lifecycle-instance-meta))
      (delete [_ components opts]
        (mapv #(fx.lifecycle/delete %1 %2 opts) lifecycles components)))))

(def ext-reapply-props-on-key-changed
  "Advances :desc normally and reapplies :props whenever :key changes.

  The :props map uses cljfx prop definitions as keys. These props are owned by
  this extension and must be omitted from the wrapped description. Prop value
  lifecycles are preserved on key changes; their values are retracted and
  assigned again after advancing the child."
  (reify fx.lifecycle/Lifecycle
    (create [_ {:keys [desc props key] :or {props {}}} opts]
      (let [child (fx.lifecycle/create fx.lifecycle/dynamic desc opts)
            instance (fx.component/instance child)]
        (with-meta {:child child
                    :key key
                    :props (fx.lifecycle/advance-prop-map {} props {} instance opts)}
          ui/child-instance-meta)))
    (advance [_ component {:keys [desc props key] :or {props {}}} opts]
      (let [old-instance (fx.component/instance (:child component))
            child (fx.lifecycle/advance fx.lifecycle/dynamic (:child component) desc opts)
            instance (fx.component/instance child)
            old-props (:props component)
            prop-components
            (cond
              (not (identical? old-instance instance))
              (do
                (doseq [[prop value] old-props]
                  (fx.lifecycle/delete (fx.prop/lifecycle prop) value opts))
                (fx.lifecycle/advance-prop-map {} props {} instance opts))

              (= key (:key component))
              (fx.lifecycle/advance-prop-map old-props props {} instance opts)

              :else
              (do
                (doseq [[prop value] old-props]
                  (fx.prop/retract! prop old-instance value))
                (let [prop-components
                      (reduce-kv
                        (fn [acc prop desc]
                          (let [value (if-let [entry (find old-props prop)]
                                        (fx.lifecycle/advance (fx.prop/lifecycle prop) (val entry) desc opts)
                                        (fx.lifecycle/create (fx.prop/lifecycle prop) desc opts))]
                            (fx.prop/assign! prop instance value)
                            (assoc acc prop value)))
                        {}
                        props)]
                  (doseq [[prop value] old-props
                          :when (not (contains? props prop))]
                    (fx.lifecycle/delete (fx.prop/lifecycle prop) value opts))
                  prop-components)))]
        (assoc component :child child :key key :props prop-components)))
    (delete [_ {:keys [child props]} opts]
      (doseq [[prop value] props]
        (fx.lifecycle/delete (fx.prop/lifecycle prop) value opts))
      (fx.lifecycle/delete fx.lifecycle/dynamic child opts))))

(extend-protocol fx.lifecycle/Lifecycle
  MultiFn
  (create [_ desc opts]
    (fx.lifecycle/create fx.lifecycle/dynamic-fn->dynamic desc opts))
  (advance [_ component desc opts]
    (fx.lifecycle/advance fx.lifecycle/dynamic-fn->dynamic component desc opts))
  (delete [_ component opts]
    (fx.lifecycle/delete fx.lifecycle/dynamic-fn->dynamic component opts)))

(defn focus-when-on-scene! [^Node node]
  (if (some? (.getScene node))
    (.requestFocus node)
    (.addListener (.sceneProperty node)
                  (reify ChangeListener
                    (changed [this _ _ new-scene]
                      (when (some? new-scene)
                        (.removeListener (.sceneProperty node) this)
                        (.requestFocus node)))))))

(defn ext-focused-by-default
  "Function component that mimics extension lifecycle. Focuses node specified by
   `:desc` key when it gets added to scene graph"
  [{:keys [desc]}]
  {:fx/type fx/ext-on-instance-lifecycle
   :on-created focus-when-on-scene!
   :desc desc})

(defn tab-pane
  "TabPane initialized with the Defold tab command context and key handling."
  [props]
  {:fx/type fx/ext-on-instance-lifecycle
   :on-created ui/init-tab-pane!
   :desc (assoc props :fx/type fx.tab-pane/lifecycle)})

(def ^{:arglists '([props])} slider
  "Slider component with a guard for JavaFX SliderSkin drag events that did not start on the thumb."
  (let [drag-start-guard-prop
        (fx/make-binding-prop
          (fn bind-drag-start-guard [^Slider slider _]
            ;; The event handlers need the ^EventHandler hints: without them, every
            ;; interop call site coerces the fn into a fresh adapter, and the filters
            ;; can no longer be removed.
            (let [thumb-pressed (volatile! false)
                  ^EventHandler on-thumb-pressed  (fn on-thumb-pressed [_] (vreset! thumb-pressed true))
                  ^EventHandler on-thumb-released (fn on-thumb-released [_] (vreset! thumb-pressed false))
                  ^EventHandler on-thumb-dragged  (fn on-thumb-dragged [^Event event] (when-not @thumb-pressed (.consume event)))]
              (.setSkin slider (SliderSkin. slider))
              (when-let [^Node thumb (.lookup slider ".thumb")]
                (doto thumb
                  (.addEventFilter MouseEvent/MOUSE_PRESSED on-thumb-pressed)
                  (.addEventFilter MouseEvent/MOUSE_RELEASED on-thumb-released)
                  (.addEventFilter MouseEvent/MOUSE_DRAGGED on-thumb-dragged))
                #(doto thumb
                   (.removeEventFilter MouseEvent/MOUSE_PRESSED on-thumb-pressed)
                   (.removeEventFilter MouseEvent/MOUSE_RELEASED on-thumb-released)
                   (.removeEventFilter MouseEvent/MOUSE_DRAGGED on-thumb-dragged)))))
          fx.lifecycle/scalar)]
    (fn slider [props]
      (assoc props
        :fx/type fx.slider/lifecycle
        drag-start-guard-prop true))))

(def ext-with-advance-events
  "Extension lifecycle that notifies all listeners even during advancing

  Expected keys:
  - `:desc` (required) - description of underlying component"
  (reify fx.lifecycle/Lifecycle
    (create [_ {:keys [desc]} opts]
      (binding [fx.lifecycle/*in-progress?* false]
        (fx.lifecycle/create fx.lifecycle/dynamic desc opts)))
    (advance [_ component {:keys [desc]} opts]
      (binding [fx.lifecycle/*in-progress?* false]
        (fx.lifecycle/advance fx.lifecycle/dynamic component desc opts)))
    (delete [_ component opts]
      (binding [fx.lifecycle/*in-progress?* false]
        (fx.lifecycle/delete fx.lifecycle/dynamic component opts)))))

(def ^:private ext-ensure-scroll-pane-child-visible-impl
  (fx/make-ext-with-props
    {:ensure-visible
     (fx.prop/make
       (fx.mutator/setter
         (fn [^ScrollPane pane ^Node child]
           (when child
             (let [content-height (-> pane .getContent .getBoundsInLocal .getHeight)
                   viewport-bounds (.getViewportBounds pane)
                   viewport-height (.getHeight viewport-bounds)
                   viewport-bottom (- (.getHeight viewport-bounds) (.getMinY viewport-bounds))
                   child-bounds (-> pane .getContent (.sceneToLocal (.localToScene child (.getBoundsInLocal child))))]
               (when (< viewport-height content-height)
                 (cond
                   ;; when child view is below viewport, scroll down
                   (< viewport-bottom (.getMaxY child-bounds))
                   (.setVvalue pane (/ (- (.getMaxY child-bounds) (.getHeight viewport-bounds))
                                       (- content-height viewport-height)))
                   ;; when child view is above viewport, scroll down
                   (< (.getMinY child-bounds) (- (.getMinY viewport-bounds)))
                   (.setVvalue pane (/ (.getMinY child-bounds)
                                       (- content-height viewport-height)))))))))
       fx.lifecycle/dynamic)}))

(def ext-with-extra-props
  (fx/make-ext-with-props {}))

(def ext-with-anchor-pane-props
  (fx/make-ext-with-props fx.anchor-pane/props))

(def ext-with-stack-pane-props
  (fx/make-ext-with-props fx.stack-pane/props))

(defn ext-ensure-scroll-pane-child-visible
  "Extension lifecycle that ensures ScrollPane's child node is visible

  This extension will perform scroll whenever the child node is changed

  Expected props:

    :scroll-pane-desc    cljfx description (required) that resolves to
                         a ScrollPane instance
    :child-desc          cljfx description (optional) that resolves to a Node
                         that is also present in the ScrollPane's content. This
                         can be achieved using fx/ext-let-refs + fx/ext-get-ref"
  [{:keys [scroll-pane-desc child-desc]}]
  {:fx/type ext-ensure-scroll-pane-child-visible-impl
   :props (if (some? child-desc)
            {:ensure-visible child-desc}
            {})
   :desc scroll-pane-desc})

(def ext-map-event-handler
  "Extension lifecycle that injects a map-event handler into wrapped desc

  Expected props:
    :desc    required, wrapped component description
    :key     optional, keyword in wrapped :desc where callback fn will be
             assoc-ed, defaults to :map-event-handler

  The injected callback is a 1-arg function that expects an event map and
  forwards it unchanged to :fx.opt/map-event-handler"
  (reify fx.lifecycle/Lifecycle
    (create [_ {:keys [desc key] :or {key :map-event-handler}} opts]
      (fx.lifecycle/create fx.lifecycle/dynamic (assoc desc key (:fx.opt/map-event-handler opts)) opts))
    (advance [_ component {:keys [desc key] :or {key :map-event-handler}} opts]
      (fx.lifecycle/advance fx.lifecycle/dynamic component (assoc desc key (:fx.opt/map-event-handler opts)) opts))
    (delete [_ component opts]
      (fx.lifecycle/delete fx.lifecycle/dynamic component opts))))

(defn make-event-filter-prop
  "Creates a prop-config that will add event filter for specified `event-type`

  Value for such prop in component description is expected to be an event
  handler (either EventHandler, function or event map)"
  [event-type]
  (fx.prop/make
    (fx.mutator/adder-remover #(.addEventFilter ^Node %1 event-type %2)
                              #(.removeEventFilter ^Node %1 event-type %2))
    (fx.lifecycle/wrap-coerce fx.lifecycle/event-handler
                              fx.coerce/event-handler)))

(def prop-filter-key-pressed (make-event-filter-prop KeyEvent/KEY_PRESSED))
(def prop-filter-mouse-pressed (make-event-filter-prop MouseEvent/MOUSE_PRESSED))
(def prop-filter-drag-over (make-event-filter-prop DragEvent/DRAG_OVER))

(defn make-event-handler-prop
  "Creates a prop-config that will add event handler for specified `event-type`

  Value for such prop in component description is expected to be an event
  handler (either EventHandler, function or event map)"
  [event-type]
  (fx.prop/make
    (fx.mutator/adder-remover #(.addEventHandler ^Node %1 event-type %2)
                              #(.removeEventHandler ^Node %1 event-type %2))
    (fx.lifecycle/wrap-coerce fx.lifecycle/event-handler
                              fx.coerce/event-handler)))

(def prop-handler-key-pressed (make-event-handler-prop KeyEvent/KEY_PRESSED))

(def text-input-selection-prop
  "Prop-config that will set selection of a TextInputControl component

  Value for such prop in component description is expected to be a 2-element
  vector of anchor and caret indices"
  (fx.prop/make
    (reify fx.mutator/Mutator
      (assign! [_ instance coerce value]
        (let [[anchor caret] (coerce value)]
          (.selectRange ^TextInputControl instance anchor caret)))
      (replace! [_ instance coerce _ new-value]
        (let [[anchor caret] (coerce new-value)]
          (.selectRange ^TextInputControl instance anchor caret)))
      (retract! [_ _ _ _]))
    fx.lifecycle/scalar))

(def list-cell-factory-prop
  "Prop-config that provides simple list cell instead of text-field based one

  Value for such prop is a function of list view item that returns cell's prop
  map (without `:fx/type`)"
  (fx.prop/make
    (fx.mutator/setter #(.setCellFactory ^ListView %1 %2))
    (fx.lifecycle/detached-prop-map fx.list-cell/props)
    :coerce
    #(reify Callback
       (call [_ _]
         (let [props-vol (volatile! {})]
           (proxy [ListCell] []
             (updateItem [item empty]
               (let [^ListCell this this
                     props @props-vol]
                 (proxy-super updateItem item empty)
                 (vreset! props-vol (% props this item empty))))))))))

(defn mount-renderer-and-await-result!
  "Mounts `renderer` and blocks current thread until `state-atom`'s value
  receives a `::result` key"
  [state-atom renderer]
  (let [event-loop-key (Object.)
        result-promise (promise)]
    (future
      (error-reporting/catch-all!
        (let [result @result-promise]
          (fx/unmount-renderer state-atom renderer)
          (fx/on-fx-thread
            (Platform/exitNestedEventLoop event-loop-key result)))))
    (add-watch state-atom event-loop-key
               (fn [k r _ n]
                 (let [result (::result n ::no-result)]
                   (when-not (= result ::no-result)
                     (deliver result-promise result)
                     (remove-watch r k)))))
    (fx/mount-renderer state-atom renderer)
    (Platform/enterNestedEventLoop event-loop-key)))

(defn dialog-showing? [props]
  (not (contains? props ::result)))

(defn- throw-if-headless! []
  (when (system/defold-headless?)
    (throw (UnsupportedOperationException. "Dialogs are unavailable in headless mode."))))

(defn show-dialog-and-await-result!
  "Creates a dialog, shows it and block current thread until dialog has a result
  (which is checked by the presence of a ::result key in the state map)

  Kv-args:
    :event-handler    required, 2-argument event handler, receives current state
                      as a first argument and event map as second, returns new
                      state. Once state of a dialog has ::result key in it, the
                      dialog interaction is considered complete and dialog will
                      close
    :description      required, fx description used for this dialog, gets merged
                      into current state map, meaning that state map contents,
                      including eventually a ::result key, will also be present
                      in description props. Use `editor.fxui/dialog-showing?`
                      and pass it resulting props to check if dialog stage's
                      :showing property should be set to true
    :initial-state    optional, defaults to {}, map containing initial state of
                      a dialog, should not contain ::result key to be shown. The
                      map will be put into a private state-atom accessible from
                      the event-handler.
    :state-atom       optional, will be used instead of initial-state when you
                      need to access the state from outside of this function.
    :error-handler    optional, 1-arg Throwable handler, by default it shows an
                      error dialog and reports the exception to sentry"
  [& {:keys [state-atom initial-state event-handler description error-handler]
      :or {error-handler error-reporting/report-exception!}}]
  (throw-if-headless!)
  (let [state-atom (or state-atom
                       (atom (or initial-state {})))
        renderer (fx/create-renderer
                   :error-handler error-handler
                   :opts {:fx.opt/map-event-handler #(swap! state-atom event-handler %)}
                   :middleware (fx/wrap-map-desc merge description))]
    (mount-renderer-and-await-result! state-atom renderer)))

(defn show-stateless-dialog-and-await-result!
  "Shows a dialog and blocks the current thread until it delivers a result.

  Args:
    desc-fn    required, 1-argument fn that receives a `result-fn` and returns
               an fx description of a dialog stage.

  The dialog completes by calling `result-fn` with the result value, which
  closes the stage and makes this fn return that value.

  If rendering fails, this fn closes the dialog and throws the exception."
  [desc-fn]
  (throw-if-headless!)
  (let [event-loop-key (Object.)
        result-future (future/make)
        result-fn (fn deliver-result! [x] (future/complete! result-future x))
        desc (desc-fn result-fn)
        opts {:fx.opt/error-handler #(future/fail! result-future %)}
        component (fx/create-component desc opts)]
    (future/io
      (try
        (.join result-future)
        (finally
          (fx/run-later
            (error-reporting/catch-all!
              (try
                (fx/delete-component component opts)
                (finally
                  (Platform/exitNestedEventLoop event-loop-key nil))))))))
    (Platform/enterNestedEventLoop event-loop-key)
    (try
      (.join result-future)
      (catch CompletionException e
        (throw (.getCause e))))))

(defn stage
  "Generic `:stage` that mirrors behavior of `editor.ui/make-stage`"
  [props]
  (assoc props
    :fx/type fx.stage/lifecycle
    :on-focused-changed ui/focus-change-listener
    :icons (if (os/is-mac-os?) [] [ui/application-icon-image])))

(defn dialog-stage
  "Generic dialog `:stage` that mirrors behavior of `editor.ui/make-dialog-stage`"
  [props]
  (let [owner (:owner props ::no-owner)]
    (-> props
        (assoc :fx/type stage)
        (assoc :owner (cond
                        (= owner ::no-owner)
                        {:fx/type fx/ext-instance-factory
                         :create ui/main-stage}

                        (:fx/type owner)
                        owner

                        :else
                        {:fx/type ui/ext-value
                         :value owner}))
        (util/provide-defaults
          :resizable false
          :style :decorated
          :modality (if (nil? owner) :application-modal :window-modal)))))

(defn add-style-classes [props & classes]
  (update props :style-class (fn [style-class]
                               (let [existing-classes (cond
                                                        (nil? style-class) []
                                                        (string? style-class) [style-class]
                                                        :else style-class)]
                                 (into existing-classes classes)))))

(defn prepend-style-classes [props & classes]
  (update
    props
    :style-class
    (fn [style-class]
      (cond
        (nil? style-class) (vec classes)
        (string? style-class) (persistent! (conj! (reduce conj! (transient []) classes) style-class))
        :else (persistent! (reduce conj! (reduce conj! (transient []) classes) style-class))))))

(defn ^:deprecated legacy-label
  "Generic `:label` with sensible defaults (`:wrap-text` is true)

  Deprecated: use [[label]] or [[paragraph]]

  Additional keys:
  - `:variant` (optional, default `:label`) - a styling variant, either `:label`
     or `:header`"
  [{:keys [variant]
    :or {variant :label}
    :as props}]
  (-> props
      (assoc :fx/type fx.label/lifecycle)
      (dissoc :variant)
      (util/provide-defaults :wrap-text true)
      (add-style-classes (case variant
                           :label "label"
                           :header "header"))))

(defn- resolve-alignment [props]
  (let [alignment (get props :alignment ::not-found)]
    (case alignment
      (::not-found :top-left :top-center :top-right :center-left :center :center-right :bottom-left :bottom-center :bottom-right) props
      :top (assoc props :alignment :top-center)
      :left (assoc props :alignment :center-left)
      :right (assoc props :alignment :center-right)
      :bottom (assoc props :alignment :bottom-center))))

(defn tooltip [props]
  (-> props
      (assoc :fx/type fx.tooltip/lifecycle)
      (util/provide-defaults :wrap-text true :max-width 600)))

(defonce ^:private custom-tooltip-node-showing-key (Object.))

(def prop-custom-tooltip-node-showing
  (fx/make-prop
    (fx.mutator/setter
      (fn set-custom-tooltip-node-showing [^Node node value]
        (.put (.getProperties node) custom-tooltip-node-showing-key value)))
    fx.lifecycle/scalar))

(defn- node-showing-property
  ^ObservableValue [^Node node]
  (condp instance? node
    ComboBoxBase (.showingProperty ^ComboBoxBase node)
    MenuButton (.showingProperty ^MenuButton node)
    ChoiceBox (.showingProperty ^ChoiceBox node)
    (Bindings/valueAt (.getProperties node) custom-tooltip-node-showing-key)))

(defn- show-tooltip! [^Tooltip tooltip ^Node node]
  (let [screen-bounds (.localToScreen node (.getBoundsInLocal node))
        below-y (+ 8.0 (.getMaxY screen-bounds))

        place-above-if-needed!
        (fn place-above-if-needed! []
          (when (and (= PopupWindow$AnchorLocation/WINDOW_TOP_LEFT (.getAnchorLocation tooltip))
                     (< (.getAnchorY tooltip) (.getMaxY screen-bounds)))
            ;; Auto-fix can move the popup over its owner, causing a mouse exit
            ;; that hides it and starts another hover. Anchor above the owner so
            ;; subsequent layout changes grow the tooltip away from the pointer.
            (.setAnchorLocation tooltip PopupWindow$AnchorLocation/WINDOW_BOTTOM_LEFT)
            (.setAnchorY tooltip (- (.getMinY screen-bounds) 8.0))))

        ^ChangeListener anchor-listener
        (fn on-tooltip-anchor-changed [_ _ _]
          (place-above-if-needed!))

        hide-listener
        (reify ChangeListener
          (changed [this observable _ showing]
            (when-not showing
              (.removeListener observable this)
              (.removeListener (.anchorYProperty tooltip) anchor-listener))))]
    (.setAnchorLocation tooltip PopupWindow$AnchorLocation/WINDOW_TOP_LEFT)

    ;; Observe both initial auto-fix and later Markdown layout changes.
    (.addListener (.anchorYProperty tooltip) anchor-listener)
    (.addListener (.showingProperty tooltip) hide-listener)

    (.show tooltip node (.getMinX screen-bounds) below-y)
    (place-above-if-needed!)))

(def prop-immediate-tooltip
  (fx/make-binding-prop
    (fn bind-immediate-tooltip [^Node node ^Tooltip tooltip]
      (let [showing-property (node-showing-property node)
            show! (fn show! []
                    (when (and (not (.isShowing tooltip))
                               (not (.getValue showing-property)))
                      (show-tooltip! tooltip node)))
            ^EventHandler on-enter (fn [_] (show!))
            ^EventHandler on-exit (fn [_] (.hide tooltip))
            ^ChangeListener showing-property-listener (fn [_ _ showing]
                                                        (if showing
                                                          (.hide tooltip)
                                                          (when (.isHover node) (show!))))]
        (when (.isHover node) (show!))
        (.addEventHandler node MouseEvent/MOUSE_ENTERED on-enter)
        (.addEventHandler node MouseEvent/MOUSE_EXITED on-exit)
        (.addListener showing-property showing-property-listener)
        #(do
           (.removeEventHandler node MouseEvent/MOUSE_ENTERED on-enter)
           (.removeEventHandler node MouseEvent/MOUSE_EXITED on-exit)
           (.removeListener showing-property showing-property-listener))))
    fx.lifecycle/dynamic))

(def ^:private prop-delayed-tooltip
  (fx/make-binding-prop
    (fn bind-delayed-tooltip [^Node node ^Tooltip tooltip]
      (let [showing-property (node-showing-property node)
            ^Timeline show-timeline (doto (Timeline.
                                            ^KeyFrame/1 (into-array
                                                          KeyFrame
                                                          [(KeyFrame.
                                                             (Duration/millis 200)
                                                             ^KeyValue/1 (into-array KeyValue []))]))
                                      (.setOnFinished
                                        (fn [_]
                                          (show-tooltip! tooltip node))))
            show! (fn show! []
                    (when (and (not (.isShowing tooltip))
                               (not (.getValue showing-property)))
                      (.playFromStart show-timeline)))
            hide! (fn hide! []
                    (.stop show-timeline)
                    (.hide tooltip))
            ^EventHandler on-enter (fn [_] (show!))
            ^EventHandler on-exit (fn [_] (hide!))
            ^ChangeListener showing-property-listener (fn [_ _ showing]
                                                        (if showing
                                                          (hide!)
                                                          (when (.isHover node) (show!))))]
        (when (.isHover node) (show!))
        (.addEventHandler node MouseEvent/MOUSE_ENTERED on-enter)
        (.addEventHandler node MouseEvent/MOUSE_EXITED on-exit)
        (.addListener showing-property showing-property-listener)
        #(do
           (.stop show-timeline)
           (.removeEventHandler node MouseEvent/MOUSE_ENTERED on-enter)
           (.removeEventHandler node MouseEvent/MOUSE_EXITED on-exit)
           (.removeListener showing-property showing-property-listener))))
    fx.lifecycle/dynamic))

(defn apply-tooltip [props v]
  (cond
    (:fx/type v)
    (assoc props prop-delayed-tooltip v)

    (string? v)
    (assoc props prop-delayed-tooltip {:fx/type tooltip :text v})

    (and (map? v)
         (string? (:message v))
         (case (:severity v) (:error :warning :info) true false))
    (assoc props
      (case (:severity v) :info prop-delayed-tooltip prop-immediate-tooltip)
      {:fx/type tooltip :text (:message v)})

    :else
    (throw (ex-info (str "Unexpected tooltip value: " v) {:tooltip v}))))

(defn- resolve-tooltip
  "Replace :tooltip prop with prop-delayed-tooltip or prop-immediate-tooltip

  Works on any Node, not just Controls

  The tooltip may work in the following modes:
    immediate    shown on hover and when the input becomes focused, used for
                 important information (e.g. errors, warnings)
    delayed      shown after a delay, used for hints. This prevents clutter and
                 tooltip noize when moving the mouse around

  Supports the following values:
  - cljfx desc (used as is and delayed mode)
  - string (tooltip text, used in delayed mode)
  - map with the following keys (all required):
      :severity    :error, :warning or :info
      :message     string"
  [props]
  (if-let [v (:tooltip props)]
    (-> props (dissoc :tooltip) (apply-tooltip v))
    props))

(defn ^:deprecated legacy-button
  "Generic `:button` with styling determined by `:variant`.

  Deprecated: use [[button]]

  Additional keys:
  - `:variant` (optional, default `:secondary`) - a styling variant, either
    `:secondary`, `:primary`, `:icon` or `:danger`"
  [{:keys [variant]
    :or {variant :secondary}
    :as props}]
  (-> props
      (assoc :fx/type fx.button/lifecycle)
      (dissoc :variant)
      (add-style-classes "button" (case variant
                                    :primary "button-primary"
                                    :secondary "button-secondary"
                                    :danger "button-danger"
                                    :icon "button-icon"))
      resolve-alignment
      resolve-tooltip))

(defn menu-button
  "Generic menu button

  Supports all :menu-button props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string"
  [props]
  (-> props
      (assoc :fx/type fx.menu-button/lifecycle)
      (prepend-style-classes "menu-button")
      resolve-alignment
      resolve-tooltip))

(defn toggle-button
  "Toggle button

  Supports all :toggle-button props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string"
  [props]
  (-> props
      (assoc :fx/type fx.toggle-button/lifecycle)
      (prepend-style-classes "toggle-button")
      (add-style-classes "ext-toggle-button")
      resolve-alignment
      resolve-tooltip))

(defn ^:deprecated legacy-menu-button
  "Generic `:menu-button` with styling determined by `:variant`.

  Deprecated: use [[menu-button]]

  Additional keys:
  - `:variant` (optional, default `:secondary`) - a styling variant, either
    `:secondary` or `:icon`"
  [{:keys [variant]
    :or {variant :secondary}
    :as props}]
  (-> props
      (assoc :fx/type fx.menu-button/lifecycle)
      (dissoc :variant)
      (add-style-classes "menu-button" (case variant
                                         :secondary "button-secondary"
                                         :icon "button-icon"))
      resolve-alignment
      resolve-tooltip))

(defn two-col-input-grid-pane
  "Grid pane whose children are partitioned into pairs and displayed in 2
  columns, useful for multiple label + input fields"
  [props]
  (-> props
      (assoc :fx/type fx.grid-pane/lifecycle
             :column-constraints [{:fx/type fx.column-constraints/lifecycle}
                                  {:fx/type fx.column-constraints/lifecycle
                                   :hgrow :always}])
      (add-style-classes "input-grid-pane")
      (update :children (fn [children]
                          (into []
                                (comp
                                  (partition-all 2)
                                  (map-indexed
                                    (fn [row [label input]]
                                      [(assoc label
                                         :grid-pane/column 0
                                         :grid-pane/row row
                                         :grid-pane/halignment :right)
                                       (assoc input
                                         :grid-pane/column 1
                                         :grid-pane/row row)]))
                                  cat)
                                children)))))

(defn ^:deprecated legacy-text-field
  "Generic `:text-field`

  Additional keys:
  - `:variant` (optional, default `:default`) - a styling variant, either
    `:default` or `:error`"
  [{:keys [variant]
    :or {variant :default}
    :as props}]
  (-> props
      (assoc :fx/type fx.text-field/lifecycle)
      (dissoc :variant)
      (add-style-classes "text-field" (case variant
                                        :default "text-field-default"
                                        :error "text-field-error"))))

(defn ^:deprecated legacy-text-area
  "Generic `:text-area`

  Additional keys:
  - `:variant` (optional, default `:default`) - a styling variant, either
    `:default`, `:error` or `:borderless`"
  [{:keys [variant]
    :or {variant :default}
    :as props}]
  (-> props
      (assoc :fx/type fx.text-area/lifecycle)
      (dissoc :variant)
      (add-style-classes "text-area" (case variant
                                       :default "text-area-default"
                                       :error "text-area-error"
                                       :borderless "text-area-borderless"))))

(def ^:private ext-with-popup-window-on-props
  (fx/make-ext-with-props
    {:on (fx.prop/make
           (fx.mutator/adder-remover
             (fn [^PopupWindow popup [^Node on anchor-x anchor-y on-window]]
               (condp instance? on
                 Node (if on-window
                        (.show popup (.getWindow (.getScene ^Node on)) (double anchor-x) (double anchor-y))
                        (.show popup ^Node on (double anchor-x) (double anchor-y)))
                 Window (.show popup ^Window on (double anchor-x) (double anchor-y))))
             (fn [^PopupWindow popup _]
               (.hide popup)))
           (tuple-lifecycle fx.lifecycle/dynamic fx.lifecycle/scalar fx.lifecycle/scalar fx.lifecycle/scalar))}))

(defn with-popup-window
  "Helper lifecycle that adds a managed popup window to the wrapped node

  Supported props:
    :desc    required node or window desc that will show a popup
    :popup   optional popup window desc, with these additional props:
               :showing      whether the popup is showing, default false
               :anchor-x     screen anchor x, default 0
               :anchor-y     screen anchor y, default 0
               :on-window    force the popup owner to be a window when the desc
                             is node, default false; this is useful when you
                             want to auto-hide it even when clicking on the desc
                             node"
  [{:keys [desc popup]}]
  {:fx/type fx/ext-let-refs
   :refs {::on desc}
   :desc {:fx/type fx/ext-let-refs
          :refs (when-let [{:keys [showing anchor-x anchor-y on-window]
                            :or {anchor-x 0.0 anchor-y 0.0 on-window false}} popup]
                  {::popup {:fx/type ext-with-popup-window-on-props
                            :props (when showing
                                     {:on [{:fx/type fx/ext-get-ref :ref ::on} anchor-x anchor-y on-window]})
                            :desc (dissoc popup :showing :anchor-x :anchor-y :on-window)}})
          :desc {:fx/type fx/ext-get-ref :ref ::on}}})

(defn- icon-svg-path-data
  ^String [type]
  (case type
    (:icon/android) "M28.5,11c-0.6,0-1.1,0.2-1.5,0.5v0c0-3.4-1.8-6.3-4.4-8l1.1-2.2c0.1-0.2,0-0.5-0.2-0.7c-0.2-0.1-0.5,0-0.7,0.2L21.7,3c-1.3-0.6-2.7-1-4.2-1s-2.9,0.4-4.2,1l-1.1-2.1c-0.1-0.2-0.4-0.3-0.7-0.2c-0.2,0.1-0.3,0.4-0.2,0.7l1.1,2.2C9.8,5.2,8,8.1,8,11.5v0C7.6,11.2,7.1,11,6.5,11C5.1,11,4,12.1,4,13.5v8C4,22.9,5.1,24,6.5,24c0.6,0,1.1-0.2,1.5-0.5v1c0,1.4,1.1,2.5,2.5,2.5H11v4.5c0,1.4,1.1,2.5,2.5,2.5s2.5-1.1,2.5-2.5V27h3v4.6c0,1.3,1.1,2.4,2.4,2.4h0.3c1.3,0,2.4-1.1,2.4-2.4V27h0.5c1.4,0,2.5-1.1,2.5-2.5v-1c0.4,0.3,0.9,0.5,1.5,0.5c1.4,0,2.5-1.1,2.5-2.5v-8C31,12.1,29.9,11,28.5,11zM17.5,3c4.5,0,8.2,3.5,8.5,8H9C9.3,6.5,13,3,17.5,3zM6.5,23C5.7,23,5,22.3,5,21.5v-8C5,12.7,5.7,12,6.5,12S8,12.7,8,13.5v8C8,22.3,7.3,23,6.5,23zM26,24.5c0,0.8-0.7,1.5-1.5,1.5H23v5.6c0,0.8-0.6,1.4-1.4,1.4h-0.3c-0.8,0-1.4-0.6-1.4-1.4V26h-5v5.5c0,0.8-0.7,1.5-1.5,1.5S12,32.3,12,31.5V26h-1.5C9.7,26,9,25.3,9,24.5v-3v-8V12h17v1.5v8V24.5zM30,21.5c0,0.8-0.7,1.5-1.5,1.5S27,22.3,27,21.5v-8c0-0.8,0.7-1.5,1.5-1.5s1.5,0.7,1.5,1.5V21.5zM12.5,7.3c0-0.5,0.4-0.8,0.8-0.8c0.5,0,0.9,0.4,0.9,0.8s-0.4,0.9-0.9,0.9C12.9,8.2,12.5,7.8,12.5,7.3zM20.8,7.3c0-0.5,0.4-0.8,0.9-0.8c0.5,0,0.8,0.4,0.8,0.8s-0.4,0.9-0.8,0.9C21.2,8.2,20.8,7.8,20.8,7.3z"
    (:icon/apple) "M16.5,8.6l0.4,0c0.1,0,0.2,0,0.4,0c1.4,0,2.6-0.5,3.8-1.5c1.6-1.3,2.5-3,2.9-5C24,1.6,24,1.1,24,0.5l0-0.5h-0.5c-0.1,0-0.4,0-0.5,0.1c-1.1,0.2-2.2,0.6-3.1,1.2c-1.8,1.2-2.9,2.9-3.4,5c-0.1,0.6-0.2,1.2-0.1,1.9L16.5,8.6zM17.4,6.5c0.4-1.9,1.4-3.4,3-4.4c0.8-0.5,1.6-0.9,2.6-1c0,0.3,0,0.6-0.1,0.9c-0.3,1.8-1.1,3.3-2.5,4.4c-1,0.8-2,1.2-3.1,1.2C17.3,7.2,17.4,6.9,17.4,6.5zM30.6,24.3c-2.6-1.3-4-3.2-4.2-5.8c-0.2-2.6,0.9-4.6,3.3-6.3l0.3-0.3l-0.2-0.4c0-0.1-0.1-0.1-0.1-0.2c-0.8-1-1.8-1.8-2.9-2.4c-1.6-0.8-3.2-1-4.9-0.8c-1.2,0.2-2.3,0.6-3.4,1.1c-1,0.4-1.7,0.4-2.4,0.1c-0.6-0.3-1.2-0.5-1.8-0.7c-0.7-0.3-1.5-0.5-2.3-0.5c-2.7,0-4.9,1-6.7,3.2c-1.2,1.5-2,3.3-2.2,5.5c-0.3,2.5,0.1,5.1,1,8c0.6,1.7,1.3,3.2,2.2,4.6c0.8,1.2,1.7,2.6,3,3.6c0.9,0.7,1.8,1.1,2.7,1.1c0.1,0,0.2,0,0.4,0c0.7-0.1,1.5-0.3,2.4-0.7c1.8-0.8,3.4-0.8,5.1-0.1l0.2,0.1c0.3,0.1,0.7,0.3,1,0.4c1.5,0.5,2.8,0.4,4-0.3c0.7-0.4,1.3-1,1.9-1.7c0.8-1,1.9-2.5,2.7-4.1c0.3-0.6,0.5-1.2,0.8-1.8l0.5-1.2L30.6,24.3zM29.6,25.4c-0.2,0.6-0.5,1.2-0.8,1.7c-0.7,1.5-1.7,2.9-2.5,3.9c-0.5,0.7-1.1,1.2-1.7,1.5c-0.9,0.5-1.9,0.6-3.2,0.2c-0.3-0.1-0.6-0.2-0.9-0.4l-0.2-0.1c-1.9-0.8-3.9-0.8-5.9,0.1c-0.8,0.4-1.5,0.6-2.1,0.6c-0.8,0.1-1.6-0.2-2.4-0.9c-1.2-1-2-2.3-2.8-3.4c-0.8-1.3-1.5-2.7-2.1-4.3c-0.9-2.7-1.2-5.1-1-7.5c0.2-2,0.9-3.6,2-5c1.5-1.9,3.5-2.8,5.8-2.8c0,0,0,0,0.1,0c0.7,0,1.4,0.2,2,0.4c0.6,0.2,1.2,0.4,1.8,0.7c1.3,0.5,2.4,0.2,3.3-0.1c1.1-0.4,2-0.8,3.1-1c1.5-0.2,2.9,0,4.4,0.7c0.9,0.4,1.7,1,2.4,1.9c-2.4,1.8-3.5,4.2-3.3,6.9c0.2,2.8,1.6,5,4.3,6.4L29.6,25.4z"
    (:icon/archive) "M32,9.2c0-0.6-0.2-1.2-0.7-1.6l-5.9-5.9C25,1.2,24.4,1,23.8,1L4.3,1C3.6,1,3,1.6,3,2.3l0,30.4C3,33.4,3.6,34,4.3,34l26.4,0c0.7,0,1.3-0.6,1.3-1.3L32,9.2zM30.7,33L4.3,33C4.1,33,4,32.9,4,32.7L4,2.3C4,2.1,4.1,2,4.3,2l19.5,0c0.3,0,0.7,0.1,0.9,0.4l5.9,5.9C30.8,8.5,31,8.9,31,9.2l0,23.5C31,32.9,30.9,33,30.7,33zM29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM18,13.5c0,0.3-0.2,0.5-0.5,0.5S17,13.8,17,13.5s0.2-0.5,0.5-0.5S18,13.2,18,13.5zM18,11.5c0,0.3-0.2,0.5-0.5,0.5S17,11.8,17,11.5s0.2-0.5,0.5-0.5S18,11.2,18,11.5zM18,9.5c0,0.3-0.2,0.5-0.5,0.5S17,9.8,17,9.5C17,9.2,17.2,9,17.5,9S18,9.2,18,9.5zM18,7.5c0,0.3-0.2,0.5-0.5,0.5S17,7.8,17,7.5S17.2,7,17.5,7S18,7.2,18,7.5zM18,5.5c0,0.3-0.2,0.5-0.5,0.5S17,5.8,17,5.5C17,5.2,17.2,5,17.5,5S18,5.2,18,5.5zM18,3.5c0,0.3-0.2,0.5-0.5,0.5S17,3.8,17,3.5S17.2,3,17.5,3S18,3.2,18,3.5zM15.9,12.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,12.9,15.9,12.6zM15.9,10.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,10.9,15.9,10.6zM15.9,8.6c0-0.3,0.2-0.5,0.5-0.5S17,8.2,17,8.6c0,0.3-0.2,0.5-0.5,0.5S15.9,8.9,15.9,8.6zM18,17.5c0,0.3-0.2,0.5-0.5,0.5S17,17.8,17,17.5s0.2-0.5,0.5-0.5S18,17.2,18,17.5zM18,15.5c0,0.3-0.2,0.5-0.5,0.5S17,15.8,17,15.5c0-0.3,0.2-0.5,0.5-0.5S18,15.2,18,15.5zM15.9,16.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,16.9,15.9,16.6zM15.9,14.5c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5c0,0.3-0.2,0.5-0.5,0.5S15.9,14.9,15.9,14.5zM15.9,6.6c0-0.3,0.2-0.5,0.5-0.5S17,6.2,17,6.6s-0.2,0.5-0.5,0.5S15.9,6.9,15.9,6.6zM15.9,4.6c0-0.3,0.2-0.5,0.5-0.5S17,4.2,17,4.6c0,0.3-0.2,0.5-0.5,0.5S15.9,4.9,15.9,4.6zM18,19.5v2.9c0,0.3-0.2,0.5-0.5,0.5h-0.9c-0.3,0-0.5-0.2-0.5-0.5v-2.9c0-0.3,0.2-0.5,0.5-0.5h0.9C17.8,19,18,19.2,18,19.5z"
    (:icon/circle-check) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM26,13c0.2,0.2,0.2,0.5,0,0.7L15.8,23.9C15.7,24,15.6,24,15.5,24s-0.3-0.1-0.4-0.1l-6-6c-0.2-0.2-0.2-0.5,0-0.7s0.5-0.2,0.7,0l5.6,5.6l9.8-9.8C25.5,12.8,25.8,12.8,26,13z"
    (:icon/circle-happy) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM22,13c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C23.7,13.6,22.9,13,22,13zM13,13c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C14.7,13.6,13.9,13,13,13zM19.5,18c-0.5,0-3.5,0-4,0c-0.3,0-0.6,0.5-0.5,0.8c0.3,1.3,1.3,2.2,2.5,2.2s2.2-0.9,2.5-2.2C20.1,18.5,19.8,18,19.5,18z"
    (:icon/circle-info) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM18.4,10.5c0,0.5-0.4,0.9-0.9,0.9c-0.5,0-0.9-0.4-0.9-0.9c0-0.5,0.4-0.9,0.9-0.9C18,9.6,18.4,10,18.4,10.5zM18,14.5v11c0,0.3-0.2,0.5-0.5,0.5c-0.3,0-0.5-0.2-0.5-0.5v-11c0-0.3,0.2-0.5,0.5-0.5C17.8,14,18,14.2,18,14.5z"
    (:icon/circle-plus) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM26.5,17.5c0,0.3-0.2,0.5-0.5,0.5h-8v8c0,0.3-0.2,0.5-0.5,0.5S17,26.3,17,26v-8H9c-0.3,0-0.5-0.2-0.5-0.5S8.7,17,9,17h8V9c0-0.3,0.2-0.5,0.5-0.5S18,8.7,18,9v8h8C26.3,17,26.5,17.2,26.5,17.5z"
    (:icon/circle-question) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM18,24.5c0,0.3-0.2,0.5-0.5,0.5S17,24.8,17,24.5c0-0.3,0.2-0.5,0.5-0.5S18,24.2,18,24.5zM21.9,13.4c0.3,1.2,0.1,2.5-0.6,3.5c-0.7,1-1.8,1.7-3,1.9c-0.2,0-0.3,0.2-0.3,0.3v2.3c0,0.3-0.2,0.5-0.5,0.5S17,21.8,17,21.5v-2.3c0-0.6,0.5-1.2,1.1-1.3c0.9-0.2,1.8-0.7,2.3-1.5c0.5-0.8,0.7-1.8,0.5-2.8c-0.3-1.3-1.3-2.3-2.6-2.6c-1.1-0.2-2.2,0-3,0.7c-0.8,0.7-1.3,1.7-1.3,2.7c0,0.3-0.2,0.5-0.5,0.5S13,14.8,13,14.5c0-1.4,0.6-2.7,1.7-3.5c1.1-0.9,2.5-1.2,3.9-0.9C20.2,10.5,21.5,11.8,21.9,13.4z"
    (:icon/circle-sad) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM19.6,26.5c-0.3,0.1-0.6-0.1-0.6-0.4c-0.2-0.7-0.8-1.1-1.5-1.1s-1.3,0.5-1.5,1.1c-0.1,0.3-0.3,0.4-0.6,0.4c-0.3-0.1-0.4-0.3-0.4-0.6c0.3-1.1,1.3-1.9,2.5-1.9s2.2,0.8,2.5,1.9C20.1,26.1,19.9,26.4,19.6,26.5zM27,19.1c-0.3,1.1-1.3,1.9-2.5,1.9s-2.2-0.8-2.5-1.9c-0.1-0.3,0.1-0.5,0.4-0.6c0.3-0.1,0.6,0.1,0.6,0.4c0.2,0.7,0.8,1.1,1.5,1.1c0.7,0,1.3-0.5,1.5-1.1c0.1-0.2,0.3-0.4,0.5-0.4c0,0,0.1,0,0.1,0C26.9,18.6,27.1,18.9,27,19.1zM13,19.1c-0.3,1.1-1.3,1.9-2.5,1.9S8.3,20.2,8,19.1c-0.1-0.3,0.1-0.5,0.4-0.6c0.3-0.1,0.6,0.1,0.6,0.4c0.2,0.7,0.8,1.1,1.5,1.1c0.7,0,1.3-0.5,1.5-1.1c0.1-0.2,0.3-0.4,0.5-0.4c0,0,0.1,0,0.1,0C12.9,18.6,13.1,18.9,13,19.1z"
    (:icon/circle-x) "M17.5,0C7.8,0,0,7.8,0,17.5S7.8,35,17.5,35S35,27.2,35,17.5S27.2,0,17.5,0zM17.5,34C8.4,34,1,26.6,1,17.5S8.4,1,17.5,1S34,8.4,34,17.5S26.6,34,17.5,34zM24.1,11.6l-5.9,5.9l5.9,5.9c0.2,0.2,0.2,0.5,0,0.7c-0.1,0.1-0.2,0.1-0.4,0.1s-0.3,0-0.4-0.1l-5.9-5.9l-5.9,5.9c-0.1,0.1-0.2,0.1-0.4,0.1s-0.3,0-0.4-0.1c-0.2-0.2-0.2-0.5,0-0.7l5.9-5.9l-5.9-5.9c-0.2-0.2-0.2-0.5,0-0.7s0.5-0.2,0.7,0l5.9,5.9l5.9-5.9c0.2-0.2,0.5-0.2,0.7,0S24.3,11.4,24.1,11.6z"
    (:icon/circle-x-fill) "M16.417 10.283A7.917 7.917 0 1 1 8.5 2.366a7.916 7.916 0 0 1 7.917 7.917zm-6.804.01 3.032-3.033a.792.792 0 0 0-1.12-1.12L8.494 9.173 5.46 6.14a.792.792 0 0 0-1.12 1.12l3.034 3.033-3.033 3.033a.792.792 0 0 0 1.12 1.119l3.032-3.033 3.033 3.033a.792.792 0 0 0 1.12-1.12z"
    (:icon/clone) "M29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7L7,2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3l0,26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7zM27.5,31c-0.3,0-0.5,0.2-0.5,0.5l0,1.2c0,0.2-0.1,0.3-0.3,0.3L4.3,33C4.1,33,4,32.9,4,32.7L4,6.3C4,6.1,4.1,6,4.3,6l1.2,0C5.8,6,6,5.8,6,5.5C6,5.2,5.8,5,5.5,5L4.3,5C3.6,5,3,5.6,3,6.3l0,26.4C3,33.4,3.6,34,4.3,34l22.4,0c0.7,0,1.3-0.6,1.3-1.3l0-1.2C28,31.2,27.8,31,27.5,31zM22.5,17H20v-2.5c0-0.3-0.2-0.5-0.5-0.5S19,14.2,19,14.5V17h-2.5c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5H19v2.5c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V18h2.5c0.3,0,0.5-0.2,0.5-0.5S22.8,17,22.5,17z"
    (:icon/cross) "M30.1,29.6c0.2,0.2,0.2,0.5,0,0.7c-0.1,0.1-0.2,0.1-0.4,0.1s-0.3,0-0.4-0.1L17.2,18.2L5.1,30.4c-0.1,0.1-0.2,0.1-0.4,0.1s-0.3,0-0.4-0.1c-0.2-0.2-0.2-0.5,0-0.7l12.1-12.1L4.4,5.4c-0.2-0.2-0.2-0.5,0-0.7s0.5-0.2,0.7,0l12.1,12.1L29.4,4.6c0.2-0.2,0.5-0.2,0.7,0s0.2,0.5,0,0.7L18,17.5L30.1,29.6z"
    (:icon/cross-thick) "M19 6.41L17.59 5 12 10.59 6.41 5 5 6.41 10.59 12 5 17.59 6.41 19 12 13.41 17.59 19 19 17.59 13.41 12z"
    (:icon/download) "M34,25v8.5c0,0.3-0.2,0.5-0.5,0.5h-32C1.2,34,1,33.8,1,33.5V25c0-0.3,0.2-0.5,0.5-0.5S2,24.7,2,25v8h31v-8c0-0.3,0.2-0.5,0.5-0.5S34,24.7,34,25zM27,17.7l-9,9V2c0-0.3-0.2-0.5-0.5-0.5S17,1.7,17,2v24.8l-9-9c-0.1-0.1-0.2-0.1-0.4-0.1s-0.3,0-0.4,0.1c-0.2,0.2-0.2,0.5,0,0.7l9.9,9.9c0,0,0.1,0.1,0.2,0.1c0.1,0.1,0.3,0.1,0.4,0c0.1,0,0.1-0.1,0.2-0.1l9.9-9.9c0.2-0.2,0.2-0.5,0-0.7S27.2,17.6,27,17.7z"
    (:icon/facebook) "M26.1,0.2C25.7,0.2,23.8,0,21.5,0c-2.5,0-4.6,0.8-6.1,2.3C13.8,3.9,13,6.2,13,8.9V12H9H8v1v6v1h1h4v14v1h1h6h1v-1V20h4.1h0.9l0.1-0.9l0.8-6l0.1-1.1h-1.1H21V9.4c0-2,0.8-2.4,1.9-2.4L26,7l1,0V6V1.2V0.4L26.1,0.2zM26,6l-3.1,0C20.5,6,20,7.8,20,9.4V13h5.8l-0.8,6H20v15h-6V19H9v-6h5V8.9c0-5,3-7.9,7.5-7.9c2.1,0,4,0.2,4.5,0.2V6z"
    (:icon/file-check) "M28,31.5l0,1.2c0,0.7-0.6,1.3-1.3,1.3L4.3,34C3.6,34,3,33.4,3,32.7L3,6.3C3,5.6,3.6,5,4.3,5l1.2,0C5.7,5,6,5.2,6,5.5C6,5.8,5.8,6,5.5,6L4.3,6C4.1,6,4,6.1,4,6.3l0,26.4C4,32.9,4.1,33,4.3,33l22.4,0c0.2,0,0.3-0.1,0.3-0.3l0-1.2c0-0.3,0.2-0.5,0.5-0.5C27.8,31,28,31.2,28,31.5zM23.1,15.1l-4.6,4.6l-2.6-2.6c-0.2-0.2-0.5-0.2-0.7,0s-0.2,0.5,0,0.7l3,3c0.1,0.1,0.2,0.1,0.4,0.1s0.3,0,0.4-0.1l5-5c0.2-0.2,0.2-0.5,0-0.7S23.3,15,23.1,15.1zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7L7,2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3l0,26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7zM29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9z"
    (:icon/file-edit) "M8,8.5C8,8.2,8.2,8,8.5,8h11C19.8,8,20,8.2,20,8.5S19.8,9,19.5,9h-11C8.2,9,8,8.8,8,8.5zM8.5,14h7c0.3,0,0.5-0.2,0.5-0.5S15.8,13,15.5,13h-7C8.2,13,8,13.2,8,13.5S8.2,14,8.5,14zM27,13.5c0-0.3-0.2-0.5-0.5-0.5h-8c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h8C26.8,14,27,13.8,27,13.5zM24,18.5c0-0.3-0.2-0.5-0.5-0.5h-15C8.2,18,8,18.2,8,18.5S8.2,19,8.5,19h15C23.8,19,24,18.8,24,18.5zM8.5,24h2c0.3,0,0.5-0.2,0.5-0.5S10.8,23,10.5,23h-2C8.2,23,8,23.2,8,23.5S8.2,24,8.5,24zM18.5,24c0.3,0,0.5-0.2,0.5-0.5S18.8,23,18.5,23h-5c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5H18.5zM8.5,29h11c0.3,0,0.5-0.2,0.5-0.5S19.8,28,19.5,28h-11C8.2,28,8,28.2,8,28.5S8.2,29,8.5,29zM33.9,20.9l-8,8c-0.1,0.1-0.2,0.1-0.4,0.1h-3c-0.3,0-0.5-0.2-0.5-0.5v-3c0-0.1,0.1-0.3,0.1-0.4l8-8c0.2-0.2,0.5-0.2,0.7,0l3,3C34,20.3,34,20.7,33.9,20.9zM30.8,22.5l-2.3-2.3l-5,5l2.3,2.3L30.8,22.5zM24.8,28L23,26.2v1.1l0.7,0.7H24.8zM32.8,20.5l-2.3-2.3l-1.3,1.3l2.3,2.3L32.8,20.5zM29.5,9.5C29.5,9.2,29.3,9,29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1l4.9,0C29.3,10,29.5,9.8,29.5,9.5zM32,25.5c0-0.3-0.2-0.5-0.5-0.5S31,25.2,31,25.5v5l0,0v2.2c0,0.1-0.1,0.2-0.2,0.2H4.3C4.1,33,4,32.9,4,32.8V2.2C4,2.1,4.1,2,4.3,2h19.6c0.3,0,0.5,0.1,0.7,0.3l6.1,6.1C30.9,8.6,31,8.9,31,9.1v3.4l0,0v3c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V14h0V9.1c0-0.5-0.2-1-0.6-1.4l-6.1-6.1C24.9,1.2,24.4,1,23.9,1H4.3C3.6,1,3,1.6,3,2.2v30.5C3,33.4,3.6,34,4.3,34h26.5c0.7,0,1.2-0.6,1.2-1.2v-3.2h0V25.5z"
    (:icon/file-generic) "M8,8.5C8,8.2,8.2,8,8.5,8h11C19.8,8,20,8.2,20,8.5S19.8,9,19.5,9h-11C8.2,9,8,8.8,8,8.5zM8.5,14h7c0.3,0,0.5-0.2,0.5-0.5S15.8,13,15.5,13h-7C8.2,13,8,13.2,8,13.5S8.2,14,8.5,14zM32,27.7v1.8h0v3.2c0,0.7-0.6,1.2-1.2,1.2H4.3C3.6,34,3,33.4,3,32.8V2.2C3,1.6,3.6,1,4.3,1h19.6c0.5,0,1,0.2,1.4,0.6l6.1,6.1C31.8,8.1,32,8.6,32,9.1V14h0v11.5V27.7zM31,9.1c0-0.3-0.1-0.5-0.3-0.7l-6.1-6.1C24.4,2.1,24.1,2,23.9,2H4.3C4.1,2,4,2.1,4,2.2v30.5C4,32.9,4.1,33,4.3,33h26.5c0.1,0,0.2-0.1,0.2-0.2v-2.2l0,0v-2.8v-2.2v-13l0,0V9.1zM26.5,28h-4c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h4c0.3,0,0.5-0.2,0.5-0.5S26.8,28,26.5,28zM19.5,28h-11C8.2,28,8,28.2,8,28.5S8.2,29,8.5,29h11c0.3,0,0.5-0.2,0.5-0.5S19.8,28,19.5,28zM8.5,24h4c0.3,0,0.5-0.2,0.5-0.5S12.8,23,12.5,23h-4C8.2,23,8,23.2,8,23.5S8.2,24,8.5,24zM26.5,23h-11c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h11c0.3,0,0.5-0.2,0.5-0.5S26.8,23,26.5,23zM26.5,18h-18C8.2,18,8,18.2,8,18.5S8.2,19,8.5,19h18c0.3,0,0.5-0.2,0.5-0.5S26.8,18,26.5,18zM29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9zM26.5,13h-8c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h8c0.3,0,0.5-0.2,0.5-0.5S26.8,13,26.5,13z"
    (:icon/file-happy) "M29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7L7,2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3l0,26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7zM27.5,31c-0.3,0-0.5,0.2-0.5,0.5l0,1.2c0,0.2-0.1,0.3-0.3,0.3L4.3,33C4.1,33,4,32.9,4,32.7L4,6.3C4,6.1,4.1,6,4.3,6l1.2,0C5.8,6,6,5.8,6,5.5C6,5.2,5.8,5,5.5,5L4.3,5C3.6,5,3,5.6,3,6.3l0,26.4C3,33.4,3.6,34,4.3,34l22.4,0c0.7,0,1.3-0.6,1.3-1.3l0-1.2C28,31.2,27.8,31,27.5,31zM24,14c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C25.7,14.6,24.9,14,24,14zM15,14c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C16.7,14.6,15.9,14,15,14zM21.5,19c-0.5,0-3.5,0-4,0c-0.3,0-0.6,0.5-0.5,0.8c0.3,1.3,1.3,2.2,2.5,2.2s2.2-0.9,2.5-2.2C22.1,19.5,21.8,19,21.5,19z"
    (:icon/file-happy-2) "M29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM32,9.1v23.6c0,0.7-0.6,1.2-1.2,1.2H4.2C3.6,34,3,33.4,3,32.8V2.2C3,1.6,3.6,1,4.2,1h19.6c0.5,0,1,0.2,1.4,0.6l6.1,6.1C31.8,8.1,32,8.6,32,9.1zM31,9.1c0-0.3-0.1-0.5-0.3-0.7l-6.1-6.1C24.4,2.1,24.1,2,23.9,2H4.2C4.1,2,4,2.1,4,2.2v30.5C4,32.9,4.1,33,4.2,33h26.5c0.1,0,0.2-0.1,0.2-0.2V9.1zM22,15c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C23.7,15.6,22.9,15,22,15zM13,15c-0.9,0-1.7,0.6-2,1.4c-0.1,0.3,0.1,0.5,0.3,0.6c0.3,0.1,0.5-0.1,0.6-0.3c0.1-0.4,0.5-0.6,1-0.6s0.9,0.3,1,0.6c0.1,0.2,0.3,0.4,0.5,0.4c0,0,0.1,0,0.1,0c0.3-0.1,0.4-0.4,0.3-0.6C14.7,15.6,13.9,15,13,15zM19.5,20c-0.5,0-3.5,0-4,0c-0.3,0-0.6,0.5-0.5,0.8c0.3,1.3,1.3,2.2,2.5,2.2s2.2-0.9,2.5-2.2C20.1,20.5,19.8,20,19.5,20z"
    (:icon/file-link) "M14.6,11.6C14.2,12,14,12.4,14,13s0.2,1,0.6,1.4l1.1,1.1c0.2,0.2,0.2,0.5,0,0.7c-0.2,0.2-0.5,0.2-0.7,0l-1.1-1.1C13.3,14.5,13,13.8,13,13s0.3-1.5,0.9-2.1c1.1-1.1,3.1-1.1,4.2,0l3.1,3.1c0.6,0.6,0.9,1.3,0.9,2.1s-0.3,1.5-0.9,2.1c0,0-0.2,0.2-0.6,0.4c-0.1,0-0.1,0-0.2,0c-0.2,0-0.4-0.1-0.5-0.3c-0.1-0.3,0-0.5,0.3-0.6c0.1,0,0.2-0.1,0.2-0.1c0.4-0.4,0.6-0.9,0.6-1.4s-0.2-1-0.6-1.4l-3.1-3.1C16.6,10.8,15.3,10.8,14.6,11.6zM27.5,31c-0.3,0-0.5,0.2-0.5,0.5l0,1.2c0,0.2-0.1,0.3-0.3,0.3L4.3,33C4.1,33,4,32.9,4,32.7L4,6.3C4,6.1,4.1,6,4.3,6l1.2,0C5.8,6,6,5.8,6,5.5C6,5.2,5.7,5,5.5,5L4.3,5C3.6,5,3,5.6,3,6.3l0,26.4C3,33.4,3.6,34,4.3,34l22.4,0c0.7,0,1.3-0.6,1.3-1.3l0-1.2C28,31.2,27.8,31,27.5,31zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7L7,2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3l0,26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7zM29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9zM24.4,21.5c0.4-0.4,0.6-0.9,0.6-1.4s-0.2-1-0.6-1.4l-1.1-1.1c-0.2-0.2-0.2-0.5,0-0.7c0.2-0.2,0.5-0.2,0.7,0l1.1,1.1c0.6,0.6,0.9,1.3,0.9,2.1s-0.3,1.5-0.9,2.1c-1.1,1.1-3.1,1.1-4.2,0l-3.1-3.1C17.3,18.6,17,17.8,17,17s0.3-1.5,0.9-2.1c0,0,0.2-0.2,0.6-0.4c0.1,0,0.1,0,0.2,0c0.2,0,0.4,0.1,0.5,0.3c0.1,0.3,0,0.5-0.3,0.6c-0.1,0-0.2,0.1-0.2,0.1C18.2,16,18,16.5,18,17s0.2,1,0.6,1.4l3.1,3.1C22.4,22.2,23.7,22.2,24.4,21.5z"
    (:icon/file-loading) "M17.8,17.1c0.1,0.1,0.2,0.2,0.2,0.4c0,0.1,0,0.1,0,0.2c0,0.1-0.1,0.1-0.1,0.2c0,0-0.1,0.1-0.2,0.1c-0.1,0-0.1,0-0.2,0c-0.1,0-0.1,0-0.2,0c-0.1,0-0.1-0.1-0.2-0.1c0,0-0.1-0.1-0.1-0.2c0-0.1,0-0.1,0-0.2c0-0.1,0-0.3,0.1-0.4c0.1-0.1,0.4-0.2,0.5-0.1C17.8,17.1,17.8,17.1,17.8,17.1zM19.1,17.1C19,17.2,19,17.4,19,17.5c0,0.1,0,0.1,0,0.2c0,0.1,0.1,0.1,0.1,0.2c0.1,0.1,0.2,0.2,0.4,0.2c0.1,0,0.1,0,0.2,0c0.1,0,0.1-0.1,0.2-0.1c0,0,0.1-0.1,0.1-0.2c0-0.1,0-0.1,0-0.2c0-0.1,0-0.3-0.2-0.4C19.7,17,19.3,17,19.1,17.1zM27.5,31c-0.3,0-0.5,0.2-0.5,0.5l0,1.2c0,0.2-0.1,0.3-0.3,0.3H4.3C4.1,33,4,32.9,4,32.7V6.3C4,6.1,4.1,6,4.3,6l1.2,0C5.8,6,6,5.8,6,5.5C6,5.2,5.7,5,5.5,5L4.3,5C3.6,5,3,5.6,3,6.3v26.4C3,33.4,3.6,34,4.3,34h22.4c0.7,0,1.3-0.6,1.3-1.3l0-1.2C28,31.2,27.8,31,27.5,31zM29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9zM21.1,17.1C21,17.2,21,17.4,21,17.5s0,0.3,0.1,0.3c0,0,0.1,0.1,0.2,0.1c0.1,0,0.1,0,0.2,0c0.1,0,0.1,0,0.2,0c0.1,0,0.1-0.1,0.2-0.1c0.1-0.1,0.2-0.2,0.2-0.3s0-0.3-0.2-0.4C21.7,17,21.3,17,21.1,17.1zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7V2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3v26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7z"
    (:icon/file-loading2) "M32,9.2c0-0.6-0.2-1.2-0.7-1.6l-5.9-5.9C25,1.2,24.4,1,23.8,1L8.3,1C7.6,1,7,1.6,7,2.3l0,26.4C7,29.4,7.6,30,8.3,30l22.4,0c0.7,0,1.3-0.6,1.3-1.3L32,9.2zM30.7,29L8.3,29C8.1,29,8,28.9,8,28.7L8,2.3C8,2.1,8.1,2,8.3,2l15.5,0c0.3,0,0.7,0.1,0.9,0.4l5.9,5.9C30.8,8.5,31,8.9,31,9.2l0,19.5C31,28.9,30.9,29,30.7,29zM28,31.5l0,1.2c0,0.7-0.6,1.3-1.3,1.3L4.3,34C3.6,34,3,33.4,3,32.7L3,6.3C3,5.6,3.6,5,4.3,5l1.2,0C5.7,5,6,5.2,6,5.5C6,5.8,5.8,6,5.5,6L4.3,6C4.1,6,4,6.1,4,6.3l0,26.4C4,32.9,4.1,33,4.3,33l22.4,0c0.2,0,0.3-0.1,0.3-0.3l0-1.2c0-0.3,0.2-0.5,0.5-0.5C27.8,31,28,31.2,28,31.5zM29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM23,16.5c0,1.9-1.6,3.5-3.5,3.5c-0.2,0-0.4,0-0.6,0c-0.3,0-0.5-0.3-0.4-0.6c0-0.3,0.3-0.4,0.6-0.4c1.5,0.3,2.9-0.9,2.9-2.5c0-0.3,0.2-0.5,0.5-0.5S23,16.2,23,16.5zM17.6,18.2c0.2,0.2,0.2,0.5,0,0.7C17.5,19,17.4,19,17.3,19c-0.1,0-0.3-0.1-0.4-0.2c-0.6-0.6-0.9-1.5-0.9-2.3c0-0.4,0.1-0.8,0.2-1.2c0.1-0.3,0.4-0.4,0.6-0.3c0.3,0.1,0.4,0.4,0.3,0.6C17,15.9,17,16.2,17,16.5C17,17.1,17.2,17.7,17.6,18.2zM19.5,14c-0.4,0-0.9,0.1-1.3,0.3c-0.1,0-0.2,0.1-0.2,0.1c-0.2,0-0.3-0.1-0.4-0.3c-0.1-0.2-0.1-0.5,0.2-0.7c0.5-0.3,1.1-0.5,1.7-0.5c0.3,0,0.5,0.2,0.5,0.5S19.8,14,19.5,14z"
    (:icon/file-medal) "M32,32.5c0,0.8-0.7,1.5-1.5,1.5h-26C3.7,34,3,33.3,3,32.5v-30C3,1.7,3.7,1,4.5,1h19.4c0.5,0,1,0.2,1.4,0.6l6.1,6.1C31.8,8.1,32,8.6,32,9.1v3.4c0,0.3-0.2,0.5-0.5,0.5S31,12.8,31,12.5V9.1c0-0.3-0.1-0.5-0.3-0.7l-6.1-6.1C24.4,2.1,24.1,2,23.9,2H4.5C4.2,2,4,2.2,4,2.5v30C4,32.8,4.2,33,4.5,33h26c0.3,0,0.5-0.2,0.5-0.5c0-0.3,0.2-0.5,0.5-0.5S32,32.2,32,32.5zM8.5,9h11C19.8,9,20,8.8,20,8.5S19.8,8,19.5,8h-11C8.2,8,8,8.2,8,8.5S8.2,9,8.5,9zM8.5,14h7c0.3,0,0.5-0.2,0.5-0.5S15.8,13,15.5,13h-7C8.2,13,8,13.2,8,13.5S8.2,14,8.5,14zM21.5,13.5c0-0.3-0.2-0.5-0.5-0.5h-2.5c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5H21C21.3,14,21.5,13.8,21.5,13.5zM8.5,19h10c0.3,0,0.5-0.2,0.5-0.5S18.8,18,18.5,18h-10C8.2,18,8,18.2,8,18.5S8.2,19,8.5,19zM8.5,24h4c0.3,0,0.5-0.2,0.5-0.5S12.8,23,12.5,23h-4C8.2,23,8,23.2,8,23.5S8.2,24,8.5,24zM18.5,23h-3c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h3c0.3,0,0.5-0.2,0.5-0.5S18.8,23,18.5,23zM8.5,29H20c0.3,0,0.5-0.2,0.5-0.5S20.3,28,20,28H8.5C8.2,28,8,28.2,8,28.5S8.2,29,8.5,29zM23.5,3.5C23.2,3.5,23,3.7,23,4v5c0,0.6,0.5,1,1,1h5c0.3,0,0.5-0.2,0.5-0.5S29.3,9,29,9l-5,0V4C24,3.7,23.8,3.5,23.5,3.5zM34.3,20l0.6,2c0.1,0.2,0,0.4-0.2,0.6l-1.7,1.2L33,24.1v6.4c0,0.2-0.1,0.3-0.2,0.4C32.7,31,32.6,31,32.5,31c-0.1,0-0.1,0-0.2,0L28,29L23.7,31c-0.2,0.1-0.3,0.1-0.5,0S23,30.7,23,30.5v-6.4l-0.1-0.4l-1.7-1.2C21,22.4,21,22.2,21,22l0.6-2L21,18c-0.1-0.2,0-0.4,0.2-0.6l1.7-1.2l0.6-1.9c0.1-0.2,0.3-0.3,0.5-0.3H26l1.7-1.2c0.2-0.1,0.4-0.1,0.6,0L30,14H32c0.2,0,0.4,0.1,0.5,0.3l0.6,1.9l1.7,1.2C35,17.6,35,17.8,35,18L34.3,20zM32,29.7V26h-2l-1.7,1.2c-0.1,0.1-0.2,0.1-0.3,0.1s-0.2,0-0.3-0.1L26,26h-2v3.7l3.8-1.7c0.1-0.1,0.3-0.1,0.4,0L32,29.7zM33.3,20.2c0-0.1,0-0.2,0-0.3l0.6-1.8L32.4,17c-0.1-0.1-0.1-0.1-0.2-0.2L31.7,15h-1.9c-0.1,0-0.2,0-0.3-0.1L28,13.8l-1.5,1.1C26.4,15,26.3,15,26.2,15h-1.9l-0.6,1.7c0,0.1-0.1,0.2-0.2,0.2l-1.5,1.1l0.6,1.8c0,0.1,0,0.2,0,0.3l-0.6,1.8l1.5,1.1c0.1,0.1,0.1,0.1,0.2,0.2l0.2,0.5c0,0,0,0.1,0.1,0.2l0.4,1.1h1.9c0.1,0,0.2,0,0.3,0.1l1.5,1.1l1.5-1.1c0.1-0.1,0.2-0.1,0.3-0.1h1.9l0.4-1.1c0-0.1,0-0.1,0.1-0.2l0.2-0.5c0-0.1,0.1-0.2,0.2-0.2l1.5-1.1L33.3,20.2zM32,20c0,2.2-1.8,4-4,4s-4-1.8-4-4s1.8-4,4-4S32,17.8,32,20zM31,20c0-1.7-1.3-3-3-3s-3,1.3-3,3s1.3,3,3,3S31,21.7,31,20z"
    (:icon/file-question) "M31.4,7.7l-6.1-6.1C24.9,1.2,24.4,1,23.9,1H4.3C3.6,1,3,1.6,3,2.2v30.5C3,33.4,3.6,34,4.3,34h26.5c0.7,0,1.3-0.6,1.3-1.2V9.1C32,8.6,31.8,8.1,31.4,7.7zM31,32.8c0,0.1-0.1,0.2-0.2,0.2H4.3C4.1,33,4,32.9,4,32.8V2.2C4,2.1,4.1,2,4.3,2h19.6c0.3,0,0.5,0.1,0.7,0.3l6.1,6.1C30.9,8.6,31,8.9,31,9.1V32.8zM29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM17,26.5c0,0.3-0.2,0.5-0.5,0.5S16,26.8,16,26.5c0-0.3,0.2-0.5,0.5-0.5S17,26.2,17,26.5zM20.9,15.4c0.3,1.2,0.1,2.5-0.6,3.5c-0.7,1-1.8,1.7-3,1.9c-0.2,0-0.3,0.2-0.3,0.3v2.3c0,0.3-0.2,0.5-0.5,0.5S16,23.8,16,23.5v-2.3c0-0.6,0.5-1.2,1.1-1.3c0.9-0.2,1.8-0.7,2.3-1.5c0.5-0.8,0.7-1.8,0.5-2.8c-0.3-1.3-1.3-2.3-2.6-2.6c-1.1-0.2-2.2,0-3,0.7c-0.8,0.7-1.3,1.7-1.3,2.7c0,0.3-0.2,0.5-0.5,0.5S12,16.8,12,16.5c0-1.4,0.6-2.7,1.7-3.5c1.1-0.9,2.5-1.2,3.9-0.9C19.2,12.5,20.5,13.8,20.9,15.4z"
    (:icon/file-sad) "M29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM32,28.7c0,0.7-0.6,1.3-1.3,1.3L8.3,30C7.6,30,7,29.4,7,28.7L7,2.3C7,1.6,7.6,1,8.3,1l15.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,28.7zM31,28.7l0-19.5c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L8.3,2C8.1,2,8,2.1,8,2.3l0,26.4C8,28.9,8.1,29,8.3,29l22.4,0C30.9,29,31,28.9,31,28.7zM27.5,31C27.5,31,27.5,31,27.5,31c-0.3,0-0.5,0.2-0.5,0.5l0,1.2c0,0.2-0.1,0.3-0.3,0.3L4.3,33C4.1,33,4,32.9,4,32.7L4,6.3C4,6.1,4.1,6,4.3,6l1.2,0C5.8,6,6,5.8,6,5.5C6,5.2,5.8,5,5.5,5c0,0,0,0,0,0L4.3,5C3.6,5,3,5.6,3,6.3l0,26.4C3,33.4,3.6,34,4.3,34l22.4,0c0.7,0,1.3-0.6,1.3-1.3l0-1.2C28,31.2,27.8,31,27.5,31zM25.6,14c-0.3-0.1-0.5,0.1-0.6,0.3c-0.1,0.4-0.5,0.6-1,0.6s-0.9-0.3-1-0.6c-0.1-0.3-0.4-0.4-0.6-0.3c-0.3,0.1-0.4,0.4-0.3,0.6c0.2,0.8,1.1,1.4,2,1.4s1.7-0.6,2-1.4C26.1,14.4,25.9,14.1,25.6,14zM16.6,14c-0.3-0.1-0.5,0.1-0.6,0.3c-0.1,0.4-0.5,0.6-1,0.6s-0.9-0.3-1-0.6c-0.1-0.3-0.4-0.4-0.6-0.3c-0.3,0.1-0.4,0.4-0.3,0.6c0.2,0.8,1.1,1.4,2,1.4s1.7-0.6,2-1.4C17.1,14.4,16.9,14.1,16.6,14zM19.5,19c-1.2,0-2.2,0.5-2.5,1.3c-0.1,0.3,0,0.5,0.3,0.6c0.3,0.1,0.5,0,0.6-0.3c0.1-0.3,0.7-0.7,1.5-0.7s1.4,0.4,1.5,0.7c0.1,0.2,0.3,0.3,0.5,0.3c0.1,0,0.1,0,0.2,0c0.3-0.1,0.4-0.4,0.3-0.6C21.7,19.5,20.7,19,19.5,19z"
    (:icon/file-sad-2) "M29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM32,9.1v23.6c0,0.7-0.6,1.2-1.2,1.2H4.3C3.6,34,3,33.4,3,32.8V2.2C3,1.6,3.6,1,4.3,1h19.6c0.5,0,1,0.2,1.4,0.6l6.1,6.1C31.8,8.1,32,8.6,32,9.1zM31,9.1c0-0.3-0.1-0.5-0.3-0.7l-6.1-6.1C24.4,2.1,24.1,2,23.9,2H4.3C4.1,2,4,2.1,4,2.2v30.5C4,32.9,4.1,33,4.3,33h26.5c0.1,0,0.2-0.1,0.2-0.2V9.1zM23.6,15c-0.3-0.1-0.5,0.1-0.6,0.3c-0.1,0.4-0.5,0.6-1,0.6s-0.9-0.3-1-0.6c-0.1-0.3-0.4-0.4-0.6-0.3c-0.3,0.1-0.4,0.4-0.3,0.6c0.2,0.8,1.1,1.4,2,1.4s1.7-0.6,2-1.4C24.1,15.4,23.9,15.1,23.6,15zM14.6,15c-0.3-0.1-0.5,0.1-0.6,0.3c-0.1,0.4-0.5,0.6-1,0.6s-0.9-0.3-1-0.6c-0.1-0.3-0.4-0.4-0.6-0.3c-0.3,0.1-0.4,0.4-0.3,0.6c0.2,0.8,1.1,1.4,2,1.4s1.7-0.6,2-1.4C15.1,15.4,14.9,15.1,14.6,15zM17.5,20c-1.2,0-2.2,0.5-2.5,1.3c-0.1,0.3,0,0.5,0.3,0.6c0.3,0.1,0.5,0,0.6-0.3c0.1-0.3,0.7-0.7,1.5-0.7s1.4,0.4,1.5,0.7c0.1,0.2,0.3,0.3,0.5,0.3c0.1,0,0.1,0,0.2,0c0.3-0.1,0.4-0.4,0.3-0.6C19.7,20.5,18.7,20,17.5,20z"
    (:icon/file-search) "M18,5.5c0,0.3-0.2,0.5-0.5,0.5S17,5.8,17,5.5C17,5.2,17.2,5,17.5,5S18,5.2,18,5.5zM17.5,7C17.2,7,17,7.2,17,7.5s0.2,0.5,0.5,0.5S18,7.8,18,7.5S17.8,7,17.5,7zM17.5,13c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,13,17.5,13zM17.5,9C17.2,9,17,9.2,17,9.5c0,0.3,0.2,0.5,0.5,0.5S18,9.8,18,9.5C18,9.2,17.8,9,17.5,9zM17.5,11c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,11,17.5,11zM17.5,3C17.2,3,17,3.2,17,3.5s0.2,0.5,0.5,0.5S18,3.8,18,3.5S17.8,3,17.5,3zM16.5,13.1c0.3,0,0.5-0.2,0.5-0.5S16.8,12,16.5,12s-0.5,0.2-0.5,0.5S16.2,13.1,16.5,13.1zM16.5,11.1c0.3,0,0.5-0.2,0.5-0.5S16.8,10,16.5,10s-0.5,0.2-0.5,0.5S16.2,11.1,16.5,11.1zM24.1,10l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9C23,9.5,23.5,10,24.1,10zM16.5,4c-0.3,0-0.5,0.2-0.5,0.5c0,0.3,0.2,0.5,0.5,0.5S17,4.9,17,4.6C17,4.2,16.8,4,16.5,4zM16.5,7.1c0.3,0,0.5-0.2,0.5-0.5S16.8,6,16.5,6s-0.5,0.2-0.5,0.5S16.2,7.1,16.5,7.1zM16.5,9.1c0.3,0,0.5-0.2,0.5-0.5C17,8.2,16.8,8,16.5,8s-0.5,0.2-0.5,0.5C15.9,8.9,16.2,9.1,16.5,9.1zM31.4,7.7l-6.1-6.1C24.9,1.2,24.4,1,23.9,1H4.2C3.6,1,3,1.6,3,2.2v26.2C3,28.8,3.2,29,3.5,29S4,28.8,4,28.5V2.2C4,2.1,4.1,2,4.2,2h19.6c0.3,0,0.5,0.1,0.7,0.3l6.1,6.1C30.9,8.6,31,8.9,31,9.1v23.6c0,0.1-0.1,0.2-0.2,0.2H8.5C8.2,33,8,33.2,8,33.5S8.2,34,8.5,34h22.2c0.7,0,1.2-0.6,1.2-1.2V9.1C32,8.6,31.8,8.1,31.4,7.7zM9.6,28.1l-5.7,5.7C3.8,34,3.6,34,3.5,34s-0.3,0-0.4-0.1c-0.2-0.2-0.2-0.5,0-0.7l5.7-5.7c-1.2-1.3-1.9-3-1.9-4.9c0-4.1,3.4-7.5,7.5-7.5s7.5,3.4,7.5,7.5S18.6,30,14.5,30C12.6,30,10.9,29.3,9.6,28.1zM8,22.5c0,3.6,2.9,6.5,6.5,6.5s6.5-2.9,6.5-6.5S18.1,16,14.5,16S8,18.9,8,22.5zM10.5,23c0.3,0,0.5-0.2,0.5-0.5c0-1.9,1.6-3.5,3.5-3.5c0.3,0,0.5-0.2,0.5-0.5S14.8,18,14.5,18C12,18,10,20,10,22.5C10,22.8,10.2,23,10.5,23z"
    (:icon/funnel) "M30.4,3.5C30.2,3.2,29.9,3,29.5,3H5.5C5.1,3,4.8,3.2,4.6,3.5c-0.2,0.3-0.1,0.7,0.1,1L15,18.7v12.8c0,0.2,0.1,0.4,0.3,0.5c0.1,0,0.1,0,0.2,0c0.1,0,0.2,0,0.3-0.1l4-3.5c0.1-0.1,0.2-0.2,0.2-0.4v-9.3L30.3,4.6C30.6,4.3,30.6,3.9,30.4,3.5zM19.1,18.2C19,18.3,19,18.4,19,18.5v9.3l-3,2.6V18.5c0-0.1,0-0.2-0.1-0.3L5.5,4l24.1,0L19.1,18.2z"
    (:icon/git) "M33.9,17.3c0-0.5-0.3-0.9-0.6-1.3c-0.1-0.1-0.2-0.2-0.3-0.3c-4.6-4.6-9.2-9.2-13.8-13.8c-0.1-0.1-0.3-0.3-0.4-0.4C18.4,1.2,17.9,1,17.4,1c-0.5,0-1,0.2-1.3,0.5c-0.2,0.2-0.4,0.4-0.6,0.5c-0.8,0.8-1.7,1.7-2.5,2.5c0.1,0.1,0.2,0.2,0.2,0.3c1.1,1.1,2.2,2.1,3.2,3.2c0.1,0.1,0.3,0.2,0.5,0.2c0.1,0,0.1,0,0.2,0c0.2,0,0.3,0,0.5,0c1.8,0,2.8,1.7,2.5,3.1c-0.1,0.2,0,0.4,0.2,0.6c1.1,1,2.1,2.1,3.1,3.1c0.1,0.1,0.2,0.2,0.4,0.2c0,0,0.1,0,0.2,0c0.2,0,0.4-0.1,0.6-0.1c1.1,0,2.2,0.8,2.5,2.1c0.2,1.3-0.5,2.6-2,3c-0.2,0-0.4,0.1-0.6,0.1c-1.2,0-2.2-0.8-2.4-1.9c-0.1-0.4-0.1-0.9,0-1.3c0-0.2,0.1-0.3-0.1-0.4c-1-1-2.1-2-3.1-3.1c0,0,0,0-0.1,0c0,2.9,0,5.8,0,8.8c0.7,0.4,1.2,1,1.3,1.8c0.1,0.5,0,1-0.1,1.5c-0.4,0.9-1.4,1.6-2.3,1.6c0,0-0.1,0-0.1,0c-1.4-0.1-2.2-1-2.4-2c-0.3-1.1,0.2-2.3,1.4-3c0-0.1,0-0.2,0-0.4c0-2.7,0-5.5,0-8.2c0-0.3-0.1-0.5-0.4-0.6c-0.8-0.5-1.1-1.2-1.2-2.1c0-0.2,0.1-0.5,0.1-0.7c0-0.2,0-0.3-0.1-0.4c-1.2-1.2-2.3-2.3-3.5-3.5c-0.1,0.1-0.2,0.2-0.3,0.3c-3.1,3.1-6.3,6.3-9.4,9.4c-0.3,0.3-0.6,0.7-0.7,1.2c-0.2,0.7,0,1.3,0.5,1.9c0.1,0.1,0.2,0.2,0.3,0.3c4.6,4.6,9.3,9.3,13.9,13.9c0.4,0.4,0.8,0.7,1.3,0.8c0,0,0,0,0,0.1c0.2,0,0.5,0,0.7,0c0,0,0-0.1,0.1-0.1c0.6-0.1,1-0.5,1.4-0.9c4.6-4.6,9.2-9.2,13.8-13.8c0.5-0.5,0.8-0.9,0.8-1.6c0,0,0.1-0.1,0.1-0.1c0,0,0-0.1,0-0.1C34,17.4,33.9,17.3,33.9,17.3zM32.9,17.6c0,0.3-0.1,0.5-0.5,0.9c-4.6,4.6-9.2,9.2-13.8,13.8c-0.3,0.4-0.6,0.5-0.9,0.6c-0.1,0-0.1,0-0.2,0h-0.1c-0.1,0-0.1,0-0.2,0c-0.3-0.1-0.5-0.2-0.8-0.6c-3.7-3.7-7.3-7.3-11-11l-2.9-2.9l-0.1-0.1c-0.1-0.1-0.1-0.1-0.2-0.2c-0.3-0.3-0.4-0.6-0.3-1c0.1-0.3,0.2-0.5,0.5-0.7l6.4-6.4l2.6-2.6l0.1,0.1c0.8,0.8,1.7,1.7,2.5,2.5C14,10.3,14,10.6,14,10.8c0.1,1.2,0.6,2.2,1.6,2.9c0,2,0,3.9,0,5.9l0,2c-1.2,0.9-1.8,2.3-1.4,3.8c0.4,1.6,1.6,2.6,3.3,2.7c0.1,0,0.2,0,0.2,0c1.3,0,2.7-1,3.2-2.2c0.3-0.7,0.3-1.4,0.2-2.1c-0.2-0.8-0.6-1.5-1.3-2.1v-5.9c0.4,0.4,0.8,0.8,1.2,1.2c-0.1,0.5-0.1,1,0,1.5c0.4,1.6,1.8,2.7,3.4,2.7c0.3,0,0.5,0,0.8-0.1c1.9-0.4,3.1-2.2,2.8-4.1c-0.3-1.7-1.8-2.9-3.5-2.9c-0.2,0-0.4,0-0.5,0c-0.9-1-1.9-1.9-2.8-2.8c0.2-0.9-0.1-1.9-0.7-2.7c-0.7-0.9-1.7-1.3-2.8-1.3c-0.2,0-0.3,0-0.5,0c-0.7-0.7-1.5-1.5-2.2-2.2l-0.5-0.5C15,4,15.6,3.4,16.2,2.7c0.2-0.2,0.4-0.3,0.5-0.5C16.9,2.1,17.2,2,17.4,2c0.3,0,0.5,0.1,0.7,0.2l0.1,0.1c0.1,0.1,0.2,0.2,0.3,0.3l13.2,13.2l0.6,0.6l0.1,0.1c0.1,0.1,0.1,0.1,0.2,0.2c0.3,0.3,0.3,0.5,0.3,0.7c0,0.1,0,0.1,0,0.2C32.9,17.5,32.9,17.6,32.9,17.6z"
    (:icon/github) "M33.5,13.3c-2.2-8.4-10.6-13.6-19.1-12C6.9,2.8,1.4,9,1,16.5c-0.3,6,2.2,10.8,7.2,14.4c1.2,0.8,2.5,1.5,3.9,1.9c0.5,0.2,1,0.1,1.3-0.1c0.3-0.2,0.5-0.5,0.5-0.9c0-0.7,0-1.4,0-2.1l0-0.9c0-0.1-0.1-0.3-0.2-0.4c-0.1-0.1-0.2-0.2-0.4-0.1c-0.2,0-0.5,0-0.7,0c-0.5,0-1,0.1-1.4,0c-1.4-0.1-2.4-0.7-2.9-1.9c-0.4-1.1-1-1.8-1.9-2.3c0,0,0,0,0.1,0c0.8,0.2,1.3,0.6,1.9,1.5c1.1,1.8,2.9,2.3,5,1.5c0.2-0.1,0.5-0.3,0.5-0.6c0.1-0.7,0.4-1.2,0.8-1.7c0.1-0.1,0.2-0.3,0.1-0.5c-0.1-0.2-0.2-0.3-0.4-0.3l-0.7-0.1c-0.4-0.1-0.9-0.2-1.3-0.3c-2.3-0.6-3.7-1.8-4.4-3.8c-0.2-0.5-0.3-1.1-0.4-1.7c-0.3-2.2,0.1-3.9,1.3-5.3c0.2-0.2,0.2-0.6,0.2-0.8c-0.3-1-0.3-2,0-3.1c0-0.1,0.1-0.2,0.1-0.3c0.1,0,0.3,0,0.4,0C11,8.8,12,9.4,13,10c0.3,0.2,0.6,0.2,0.9,0.1c2.4-0.6,4.8-0.6,7.2,0c0.4,0.1,0.8-0.1,0.9-0.1c0.3-0.1,0.5-0.3,0.8-0.4c0.3-0.2,0.6-0.3,0.9-0.5c0.7-0.3,1.3-0.5,1.9-0.5c0.4,1.2,0.4,2.3,0.1,3.3c-0.1,0.5,0.1,0.8,0.2,1c0.6,0.7,1,1.4,1.1,2.2c0.4,1.9,0.2,3.8-0.6,5.5c-0.7,1.5-2.1,2.5-4.1,3c-0.4,0.1-0.8,0.2-1.3,0.3l-0.7,0.1c-0.2,0-0.3,0.2-0.4,0.3c-0.1,0.2,0,0.4,0.1,0.5c0.8,0.9,0.9,1.9,0.9,2.9c0,1.1,0,2.2,0,3.3l0,0.6c0,0.7,0.3,1.1,0.5,1.2c0.2,0.1,0.4,0.2,0.7,0.2c0.2,0,0.4,0,0.6-0.1C30.9,30.2,35.6,21.4,33.5,13.3zM22.6,31.9c-0.3,0.1-0.4,0.1-0.5,0c-0.1,0-0.1-0.2-0.1-0.4l0-0.6c0-1.1,0-2.2,0-3.3c0-0.9-0.1-1.9-0.6-2.9c0.4-0.1,0.8-0.2,1.2-0.3c2.3-0.6,3.9-1.7,4.7-3.5c0.9-1.9,1.2-4,0.7-6.2c-0.2-0.9-0.7-1.8-1.4-2.6c0.4-1.3,0.3-2.6-0.2-4c-0.1-0.3-0.3-0.6-0.9-0.6c-0.8,0-1.5,0.2-2.4,0.6c-0.3,0.2-0.6,0.3-0.9,0.5C22,8.8,21.8,9,21.5,9.1c-0.1,0-0.2,0.1-0.2,0.1c-2.5-0.6-5.1-0.6-7.7,0c0,0-0.1,0-0.1,0c-1.1-0.6-2.2-1.3-3.5-1.5c-1-0.2-1.3,0-1.6,1C8,9.8,8,11,8.3,12.2c-1.3,1.6-1.8,3.5-1.5,6C7,18.8,7.1,19.5,7.3,20c0.8,2.3,2.5,3.8,5.1,4.5c0.4,0.1,0.8,0.2,1.2,0.3c-0.2,0.4-0.4,0.9-0.5,1.4c-1.1,0.4-2.7,0.6-3.7-1.1c-0.7-1.1-1.5-1.7-2.5-1.9c-0.4-0.1-0.7,0-1,0c-0.4,0.1-0.6,0.3-0.6,0.5c0,0.1-0.1,0.4,0.2,0.8c0.2,0.2,0.3,0.3,0.5,0.5c0.7,0.4,1.2,1,1.6,1.9c0.6,1.6,1.9,2.5,3.7,2.6c0.5,0,1,0,1.6,0c0.1,0,0.1,0,0.2,0l0,0.3c0,0.7,0,1.4,0,2.1c0,0.1,0,0.1-0.1,0.1c-0.1,0-0.2,0.1-0.4,0c-1.4-0.4-2.6-1.1-3.7-1.8C4,26.8,1.8,22.2,2,16.6c0.3-7,5.5-12.9,12.5-14.3c8-1.5,15.9,3.4,17.9,11.3C34.5,21.2,30.1,29.4,22.6,31.9z"
    (:icon/globe) "M21.9,1.6c-0.1,0-0.1,0-0.2,0c-1.2-0.3-2.5-0.5-3.8-0.5c0,0-0.1,0-0.1,0c-0.1,0-0.2,0-0.3,0C11.8,1,6.7,3.9,3.8,8.4c0,0,0,0,0,0.1c0,0,0,0,0,0c0,0,0-0.1,0-0.1C3.5,8.7,3.3,8.9,3.3,9.2c-1.1,1.9-1.9,4.1-2.2,6.4c0,0,0,0,0,0.1c0,0,0,0,0,0C1,16.2,1,16.9,1,17.5c0,4.4,1.7,8.4,4.5,11.3c0,0,0,0.1,0.1,0.1c3,3.1,7.2,5.1,11.9,5.1C26.6,34,34,26.6,34,17.5C34,9.9,28.9,3.6,21.9,1.6zM32.9,16.2c-0.1-0.2-0.2-0.4-0.3-0.6c-0.8-1.5-1.3-2.5-1.9-2.7c-0.5-0.2-3.4-0.5-3.8,0.4c-0.3,0.7,0.7,1.2,1.1,1.4c0.4,0.2,0.8,0.1,1.1,0.1c0.4,0,0.5,0,0.6,0.1c0,0.4-1,2-1.3,2.2c-0.4,0.3-0.5,0.3-0.5,0.3c-0.1,0-0.2-0.3-0.3-0.5c-0.1-0.3-0.3-0.6-0.6-0.9c-0.7-0.9-2-2.3-2.8-1.9c-0.1,0.1-0.4,0.3-0.3,0.8c0.2,1,2.9,4.5,3.9,4.6c0.4,0,0.8-0.2,1-0.3c0.1,0,0.1-0.1,0.2-0.1c0,0.2-0.2,0.6-0.9,1.6L28,20.6c-0.2,0.2-0.4,0.5-0.5,0.7c-0.5,0.5-0.9,1.1-1.1,1.9c-0.1,0.5-0.1,0.9,0,1.4c0,0.4,0.1,0.9,0,1.2c-0.1,0.2-0.3,0.3-0.6,0.5c-0.3,0.2-0.8,0.5-1,1c-0.2,0.4-0.3,0.7-0.3,1c-0.1,0.3-0.1,0.5-0.4,0.8c-0.7,0.7-3.1,2-3.5,1.7c-0.3-0.3-1.3-3-1.3-3.4c0-0.1,0.1-0.3,0.2-0.4c0.2-0.3,0.4-0.6,0.4-1c0-0.4-0.2-0.7-0.4-1c-0.1-0.1-0.1-0.2-0.2-0.3c-0.1-0.4-0.3-0.7-0.5-1c-0.2-0.3-0.4-0.6-0.5-0.9C18,22.6,18,22.5,18,22.5c0.2-0.4,0-0.7-0.6-1.2c-0.5-0.5-1.2-0.7-2-0.8c-0.6-0.1-1.1,0-1.6,0c-1.4,0.1-2.1,0.2-2.6-1.6c-0.6-1.8-0.1-3.3,1.5-4.6c0.1-0.1,0.3-0.2,0.5-0.3c0.8-0.5,1.7-1.2,1.7-2.1c0-0.6-0.5-0.8-0.7-0.9c0,0,0,0,0,0c0,0,0-0.1,0.1-0.1c0.1-0.1,0.1-0.2,0.4-0.2c0.3,0,0.6,0,0.9-0.3c0,0,0,0,0,0h0c0,0,0,0,0,0c0.1-0.1,0.1-0.2,0.1-0.3c0.1-0.2,0.3-0.8,0.4-1c0.1-0.1,0.1-0.3,0.1-0.4l0-0.2c0-0.2-0.1-0.3-0.2-0.5c-0.2-0.3-0.5-0.4-0.8-0.4c-0.1,0-0.1,0-0.2,0c0.1-0.2,0.4-0.5,0.5-0.6c0,0,0,0.1,0,0.1c0.1,0.3,0.1,0.6,0.4,0.8c0.6,0.5,0.8,0.7,1.4,0.5C17.3,8.1,17.5,8,18,8c0.1,0,0.3,0,0.5,0.1c0.4,0.1,1,0.3,1.5-0.2c0.5-0.5,0.7-2.4,0.2-3.1c-0.2-0.3-0.7-0.5-1.2-0.1c-0.1,0.1-0.2,0.2-0.2,0.3c-0.3,0.9-0.3,1-1,0.9c-0.1,0-0.1,0-0.1,0h0c-0.1-0.2,0.2-0.7,0.7-1.1c0.2-0.1,0.3-0.2,0.4-0.4C19,4.2,19.2,4,19.4,4c0,0,0,0,0,0c0.4,0,0.7,0.3,1,0.6c0.4,0.4,0.9,1,1.7,0.5c0.4-0.3,0.7-0.6,0.8-1.1c0.1-0.4,0-0.7-0.1-1.1C28.3,5,32.4,10.1,32.9,16.2zM28.3,18.2c-0.1,0.1-0.3,0.2-0.4,0.2c0,0-0.1,0-0.2-0.1C27.9,18.3,28.1,18.3,28.3,18.2zM26.6,17.1c-0.4-0.5-0.9-1.1-1.2-1.6c0.3,0.3,0.6,0.6,0.8,0.9C26.4,16.7,26.5,16.9,26.6,17.1zM11.4,3.7c-0.2-0.1-0.3-0.2-0.5-0.2c2-1,4.2-1.5,6.6-1.5c0.1,0,0.2,0,0.3,0c0.1,0,0.1,0,0.2,0.1c-0.1,0.2-0.6,0.5-1.8,1.1c-0.1,0-0.2,0.1-0.2,0.1c-0.5,0.3-0.8,0.7-1,1.1c-0.2,0.4-0.4,0.6-0.7,0.7c-0.1-0.2-0.3-0.6-0.8-0.6c-0.4,0-0.8,0.2-1.1,0.3C12.3,4.9,12.1,5,11.9,5c-0.1,0-0.2,0-0.3,0C11.8,4.7,12,4.1,11.4,3.7zM21.4,2.5c0.3,0.3,0.6,0.9,0.5,1.4c0,0.2-0.1,0.3-0.3,0.4c-0.1,0-0.3-0.2-0.4-0.4c-0.4-0.4-0.9-0.9-1.7-1c-0.6,0-1,0.4-1.3,0.7C18,3.8,17.9,3.9,17.7,4c-0.6,0.4-1.3,1.4-1.1,2.1c0.1,0.2,0.2,0.7,1,0.8c1.1,0.2,1.6-0.3,1.8-0.9c0,0.4-0.1,1-0.2,1.1c-0.1,0.1-0.2,0.1-0.6,0C18.5,7,18.2,7,17.9,7C17.3,7,17,7.2,16.8,7.3c-0.1-0.1-0.2-0.2-0.3-0.3c0,0-0.1-0.2-0.1-0.3c-0.1-0.3-0.2-0.9-0.9-1c-0.1,0-0.2,0-0.4,0.1c0.4-0.3,0.6-0.6,0.8-0.9c0.2-0.3,0.4-0.6,0.6-0.8L16.6,4c1.7-0.8,2.4-1.3,2.4-2C19.9,2.2,20.7,2.3,21.4,2.5zM10.2,3.8c-0.2,0.3-0.4,0.6-0.5,1C9.6,5,9.5,5.1,9.5,5.2C9.4,5.4,9.2,5.5,9.1,5.6C8.8,5.8,8.5,6,8.3,6.5C8.1,6.8,8.1,7.1,8.1,7.3c0,0.1,0,0.3,0,0.4c-1.9,0-2,0-2.1,0.1C5.7,7.8,5.5,8,5.2,8.2C6.5,6.4,8.2,4.9,10.2,3.8zM2,16.8c0.2,0.5,0.3,1.2,0.4,1.5c0.1,0.4,0.1,0.7,0.2,0.9c0.5,1.4,1.5,2.7,2.2,3.5c0.3,0.3,0.6,0.7,0.6,0.8c0,0,0,0.1,0,0.1c-0.1,0.3-0.2,0.7-0.2,1.5c0,0.4,0.1,0.8,0.2,1.1c0.1,0.2,0.1,0.4,0.1,0.6c0,0.2,0,0.3-0.1,0.5C3.3,24.6,2,21.2,2,17.5C2,17.3,2,17,2,16.8zM17.5,33c-4.4,0-8.3-1.8-11.2-4.8c0-0.2,0-0.4,0.1-0.6c0.1-0.2,0.2-0.5,0.2-1c0-0.3-0.1-0.6-0.2-0.8c-0.1-0.3-0.2-0.5-0.2-0.8c0-0.7,0.1-1,0.2-1.2c0.2-0.7,0-0.9-0.8-1.9c-0.7-0.8-1.6-2-2-3.2c-0.1-0.2-0.1-0.4-0.2-0.7c-0.2-1-0.5-2.3-1.3-2.7c0.3-2,0.9-3.8,1.9-5.5c0.4-0.1,0.8-0.3,1.5-0.7C5.8,9,6.1,8.7,6.2,8.7c0,0,0.3,0,2,0c0,0,0,0,0,0c0.1,0,0.3,0,0.4-0.1C9,8.3,9,7.8,9.1,7.4c0-0.2,0-0.3,0.1-0.4c0.2-0.3,0.3-0.4,0.5-0.6c0.2-0.2,0.4-0.3,0.6-0.7c0-0.1,0.1-0.2,0.1-0.3c0,0.1,0,0.1,0.1,0.2C10.8,6,11.2,6.1,12,6c0.3,0,0.6-0.2,0.9-0.4c0.2-0.1,0.4-0.2,0.5-0.2c0,0,0.1,0.1,0.1,0.2c0.1,0.2,0.3,0.5,0.7,0.5c0.3,0,0.5-0.1,0.7-0.2c-0.1,0.1-0.3,0.2-0.5,0.4c-0.5,0.5-0.7,0.9-0.6,1.3c0.1,0.6,0.7,0.7,1,0.8c0.1,0,0.2,0,0.2,0C15,8.6,15,8.6,15,8.6c-0.1,0.2-0.3,0.5-0.4,1c0,0-0.1,0-0.1,0c-0.3,0-0.9,0-1.3,0.7c-0.1,0.2-0.3,0.6-0.1,1c0.1,0.3,0.4,0.5,0.6,0.5c0,0,0.1,0,0.1,0c0,0.4-0.8,0.9-1.2,1.2c-0.2,0.1-0.4,0.3-0.5,0.4c-1.9,1.5-2.5,3.5-1.8,5.7c0.8,2.5,2.2,2.4,3.6,2.3c0.5,0,1-0.1,1.5,0c0.6,0.1,1,0.2,1.4,0.6c0.1,0.1,0.2,0.2,0.3,0.3c0,0.2,0,0.5,0.1,0.8c0.1,0.4,0.4,0.8,0.6,1.1c0.2,0.3,0.3,0.6,0.5,0.8c0.1,0.2,0.2,0.3,0.3,0.5c0.1,0.1,0.2,0.3,0.2,0.4c0,0.1-0.1,0.3-0.2,0.5c-0.2,0.3-0.4,0.6-0.4,1.1c0,0.4,1.1,3.8,1.8,4.2c0.2,0.1,0.4,0.1,0.6,0.1c1.4,0,3.8-1.6,4.2-2c0.5-0.5,0.6-0.9,0.7-1.3c0-0.2,0.1-0.4,0.2-0.7c0.1-0.3,0.4-0.4,0.7-0.6c0.2-0.1,0.5-0.3,0.7-0.5c-0.1,0.4-0.2,0.9-0.1,1.2c0.1,0.4,0.5,0.6,0.9,0.6c0.8,0,1.7-1.5,1.9-2.3c0.2-0.8-0.3-1.1-0.5-1.2c-0.3-0.1-0.8-0.2-1.4,0.4c-0.1,0.1-0.3,0.3-0.4,0.5c0.1-0.4,0-0.8,0-1.2c0-0.4-0.1-0.8,0-1.1c0.2-0.6,0.5-1,0.9-1.5c0.2-0.2,0.4-0.5,0.6-0.8l0.1-0.1c0.8-1.2,1.3-2.1,0.9-2.7c-0.3-0.5-0.8-0.5-1.1-0.4c0.1,0,0.1-0.1,0.2-0.1c0.4-0.3,2.1-2.5,1.7-3.4c-0.4-0.9-1.2-0.8-1.6-0.8c-0.2,0-0.4,0.1-0.6,0c0,0-0.1,0-0.1-0.1c0.7-0.1,1.7,0,2.1,0.1c0.3,0.1,1,1.5,1.3,2.2c0.5,1,0.9,1.8,1.3,2.1C32.7,26.3,25.9,33,17.5,33zM27.8,27.3c0-0.2,0.1-0.6,0.4-1.1c0.2-0.3,0.3-0.4,0.4-0.4C28.6,26.2,28.1,27,27.8,27.3zM21.1,9.8c-0.2,0.2-0.3,0.5-0.5,0.7c0,0-0.1,0.1-0.1,0.1c-0.1-0.1-0.2-0.2-0.5-0.2c-0.3,0-0.5,0.1-0.7,0.5c-0.4-0.5-1-1-1-1l-0.2-0.1c-0.6-0.3-0.8-0.3-1.3,0c-0.1,0.1-0.2,0.1-0.4,0.2c-0.5,0.3-1.4,1.1-1.6,1.9c-0.1,0.3,0,0.5,0.1,0.7c0.6,0.8,1.6,0.4,2.2,0.1c0.1,0,0.3-0.1,0.4-0.2c0,0.3,0.1,0.6,0.4,0.9c0.2,0.2,2,0.9,2.4,0.9c0,0,0,0,0,0c0.8-0.1,0.9-0.7,1-0.9c0,0,0,0,0,0c0.1,0,0.2,0,0.4,0c0.2,0.1,0.5,0.1,0.8,0c1-0.2,1.3-0.4,1.2-1.3c0-0.1,0-0.2,0-0.4c0-0.2-0.1-0.3-0.2-0.4c-0.1-0.1-0.2-0.2-0.4-0.3c0,0,0-0.1,0.1-0.1c0,0,0.1-0.1,0.1-0.1c0.1,0,0.1-0.1,0.2-0.1c0.3-0.1,0.8-0.3,0.9-0.8c0-0.5-0.4-0.7-0.6-0.8C22.2,8.2,21.6,9.1,21.1,9.8zM22.3,11.6c0.1,0.2,0.3,0.3,0.5,0.4c0,0.1,0,0.1,0,0.2c0,0.1,0,0.1,0,0.2c-0.1,0-0.3,0.1-0.4,0.1c-0.1,0-0.2,0-0.3,0c-0.3-0.1-0.6-0.2-1,0c-0.4,0.2-0.5,0.6-0.6,0.8c0,0,0,0.1,0,0.1c0,0,0,0,0,0c0,0,0,0,0,0c-0.3,0-1.6-0.5-1.7-0.6c0-0.1-0.1-0.3-0.1-0.4c0-0.3-0.1-0.6-0.4-0.7c-0.1-0.1-0.2-0.1-0.4-0.1c-0.3,0-0.7,0.1-1,0.3c-0.3,0.1-0.8,0.3-1,0.2c0.1-0.3,0.7-0.9,1.1-1.1c0.2-0.1,0.4-0.2,0.5-0.3c0,0,0,0,0,0c0.1,0,0.2,0.1,0.3,0.1l0.1,0c0.1,0.1,0.6,0.7,0.8,0.9c0.1,0.1,0.2,0.2,0.3,0.3c0.4,0.1,0.7,0.1,0.9-0.1c0.1,0.1,0.1,0.2,0.2,0.2c0.1,0.1,0.3,0.1,0.6,0c0.6-0.2,0.6-0.6,0.6-0.8c0.3-0.3,0.5-0.6,0.7-0.9c0.4-0.6,0.5-0.8,1.2-0.5c-0.2,0.1-0.4,0.2-0.6,0.4c-0.3,0.3-0.4,0.6-0.4,1C22.2,11.4,22.2,11.5,22.3,11.6z"
    (:icon/google-play) "M32.2,14.9L6.5,0.8c-0.7-0.4-1.6-0.4-2.4,0C3.4,1.3,3,2,3,2.9v29.3c0,0.9,0.4,1.6,1.2,2.1c0.4,0.2,0.8,0.3,1.2,0.3c0.4,0,0.8-0.1,1.2-0.3l25.6-14.7c0.9-0.4,1.4-1.3,1.4-2.3S33.1,15.4,32.2,14.9zM5.4,1.5c0.2,0,0.5,0.1,0.7,0.2l19,10.4l-4.8,4.8L4.8,1.7C5,1.6,5.2,1.5,5.4,1.5zM4.2,32.8C4.1,32.6,4,32.4,4,32.2V2.9c0-0.2,0-0.3,0.1-0.5l15.4,15.2L4.2,32.8zM6.1,33.4c-0.4,0.2-0.8,0.2-1.1,0.1l15.3-15.2l4.5,4.4L6.1,33.4zM31.7,18.7l-6.1,3.5l-4.7-4.6l5-5l5.8,3.2c0.5,0.3,0.9,0.8,0.9,1.4C32.6,17.8,32.3,18.4,31.7,18.7z"
    (:icon/group) "M17,17c2.8,0,5-2.2,5-5s-2.2-5-5-5s-5,2.2-5,5S14.2,17,17,17zM17,8c2.2,0,4,1.8,4,4s-1.8,4-4,4s-4-1.8-4-4S14.8,8,17,8zM27,11c2.8,0,5-2.2,5-5s-2.2-5-5-5s-5,2.2-5,5S24.2,11,27,11zM27,2c2.2,0,4,1.8,4,4s-1.8,4-4,4s-4-1.8-4-4S24.8,2,27,2zM27,12c-3,0-5.7,3-6.6,7.3c-1-0.8-2.1-1.3-3.4-1.3c-1,0-1.9,0.3-2.8,0.9C13,15.2,10.7,13,8,13c-3.9,0-7,4.8-7,11c0,3.1,2.6,5,7,5c0.7,0,1.4-0.1,2-0.2c0,0.1,0,0.1,0,0.2c0,3.1,2.6,5,7,5s7-1.9,7-5c0-0.5,0-0.9-0.1-1.4c0.9,0.2,1.9,0.4,3.1,0.4c4.4,0,7-1.9,7-5C34,16.8,30.9,12,27,12zM8,28c-3.8,0-6-1.5-6-4c0-5.6,2.6-10,6-10c2.3,0,4.4,2.1,5.4,5.5c-1.8,1.7-3.1,4.7-3.3,8.3C9.4,27.9,8.7,28,8,28zM17,33c-3.8,0-6-1.5-6-4c0-5.6,2.6-10,6-10s6,4.4,6,10C23,31.5,20.8,33,17,33zM27,27c-1.2,0-2.3-0.2-3.2-0.5c-0.4-2.6-1.3-4.8-2.6-6.3C22,15.9,24.3,13,27,13c3.4,0,6,4.4,6,10C33,25.5,30.8,27,27,27zM8,12c2.8,0,5-2.2,5-5s-2.2-5-5-5S3,4.2,3,7S5.2,12,8,12zM8,3c2.2,0,4,1.8,4,4s-1.8,4-4,4S4,9.2,4,7S5.8,3,8,3z"
    (:icon/heart) "M35,10.5c-0.1-2.2-0.9-4.3-2.4-6C30.5,2.2,27.6,1,24.8,1c-2.6,0-5.3,1-7.3,3h0c-2-2-4.6-3-7.3-3C7.4,1,4.5,2.2,2.5,4.5c-1.5,1.7-2.3,3.8-2.4,6c-0.1,1.7,0.2,3.5,0.9,5.1c0.4,1,1,2.3,1.9,3.5c0.8,1.1,6,8.4,13.8,13.3c0.3,0.2,0.6,0.3,0.9,0.3c0.3,0,0.6-0.1,0.9-0.3c7.8-4.9,12.9-12.2,13.8-13.3c0.9-1.2,1.5-2.5,1.9-3.5C34.8,14,35.1,12.2,35,10.5zM33.1,15.2c-0.4,0.9-1,2.2-1.8,3.3l-0.2,0.2c-5,6.8-10.1,10.8-13.4,12.9c-0.1,0.1-0.2,0.1-0.3,0.1c-0.1,0-0.2,0-0.3-0.1c-3.3-2.1-8.3-6-13.4-12.9l-0.2-0.2c-0.8-1.1-1.4-2.4-1.8-3.3c-0.7-1.4-0.9-3-0.8-4.6c0.1-2,0.9-3.9,2.2-5.4C5,3.2,7.5,2,10.2,2c2.5,0,4.8,1,6.6,2.7C17,4.9,17.2,5,17.5,5c0.3,0,0.5-0.1,0.7-0.3C20,3,22.3,2,24.8,2c2.7,0,5.2,1.2,7,3.2c1.3,1.5,2.1,3.3,2.2,5.4C34.1,12.2,33.8,13.8,33.1,15.2z"
    (:icon/heart-filled) "M35,10.5c-0.1-2.2-0.9-4.3-2.4-6c-4-4.5-10.9-4.7-15-0.5c-2-2-4.7-3-7.3-3C7.4,1,4.5,2.2,2.5,4.5C1,6.2,0.2,8.4,0,10.5C-0.1,12.2,0.2,14,1,15.6c0.4,1,1,2.3,1.9,3.5c0.8,1.1,6,8.4,13.8,13.3c0.5,0.3,1.2,0.3,1.7,0c7.8-4.9,12.9-12.2,13.8-13.3c0.9-1.2,1.5-2.5,1.9-3.5C34.8,14,35.1,12.2,35,10.5zM13.6,13.5c-0.3,0.1-0.5-0.1-0.6-0.4c-0.2-0.7-0.8-1.1-1.5-1.1s-1.3,0.5-1.5,1.1c0,0.2-0.3,0.4-0.5,0.4c0,0-0.1,0-0.1,0c-0.3-0.1-0.4-0.3-0.4-0.6c0.3-1.1,1.3-1.9,2.4-1.9s2.1,0.8,2.4,1.9C14,13.1,13.9,13.4,13.6,13.5zM20.4,17.1C20.1,18.2,19.1,19,18,19s-2.1-0.8-2.4-1.9c-0.1-0.3,0.1-0.5,0.4-0.6c0.3-0.1,0.5,0.1,0.6,0.4c0.2,0.7,0.8,1.1,1.5,1.1s1.3-0.5,1.5-1.1c0.1-0.3,0.3-0.4,0.6-0.4C20.3,16.6,20.5,16.9,20.4,17.1zM26,13.5c0,0-0.1,0-0.1,0c-0.2,0-0.4-0.2-0.5-0.4c-0.2-0.7-0.8-1.1-1.5-1.1s-1.3,0.5-1.5,1.1c-0.1,0.3-0.3,0.4-0.6,0.4c-0.3-0.1-0.4-0.3-0.4-0.6c0.3-1.1,1.3-1.9,2.4-1.9s2.1,0.8,2.4,1.9C26.4,13.1,26.2,13.4,26,13.5z"
    (:icon/html5) "M6.2,7l2.2,25l10.1,2.8L28.7,32l2.2-25H6.2zM27.7,31.2l-9.2,2.6l-9.2-2.6L7.3,8h22.5L27.7,31.2zM29.5,6h-4V1h1.7v3.3h2.4V6zM14.9,2.6h-1.5V1H18v1.7h-1.5V6h-1.7V2.6zM20.6,6h-1.6V1h1.7l1.1,1.8L22.8,1h1.7v5h-1.7V3.5l-1.1,1.8h0l-1.2-1.8V6zM9.5,6H7.8V1h1.7v1.7H11V1h1.7v5H11V4.3H9.5V6zM11.1,12.5H26l-0.3,3H14.4l0.3,3h10.8l-0.8,9.1l-6.1,1.7l0,0l-6.1-1.7l-0.4-4.1h3l0.2,1.8l3.3,0.9l0,0v0l3.3-0.9l0.3-3.8H11.9L11.1,12.5z"
    (:icon/john-doe) "M17.5,16C11.7,16,7,20.7,7,26.5V35h21v-8.5C28,20.7,23.3,16,17.5,16zM14.7,25.5c-0.1,0-0.1,0-0.2,0c-0.2,0-0.4-0.1-0.5-0.3c-0.2-0.4-0.6-0.7-1-0.7s-0.9,0.3-1,0.7c-0.1,0.3-0.4,0.4-0.6,0.3c-0.3-0.1-0.4-0.4-0.3-0.6c0.3-0.8,1.1-1.3,2-1.3s1.7,0.5,2,1.3C15.1,25.1,14.9,25.4,14.7,25.5zM19,28.1c-0.2,0.8-0.8,1.4-1.5,1.4s-1.3-0.6-1.5-1.4c0-0.1,0-0.3,0.1-0.4c0.1-0.1,0.2-0.2,0.4-0.2h2c0.2,0,0.3,0.1,0.4,0.2C19,27.8,19,28,19,28.1zM23.7,25.5c-0.1,0-0.1,0-0.2,0c-0.2,0-0.4-0.1-0.5-0.3c-0.2-0.4-0.6-0.7-1-0.7s-0.9,0.3-1,0.7c-0.1,0.3-0.4,0.4-0.6,0.3c-0.3-0.1-0.4-0.4-0.3-0.6c0.3-0.8,1.1-1.3,2-1.3s1.7,0.5,2,1.3C24.1,25.1,23.9,25.4,23.7,25.5z"
    (:icon/king) "M35,16.5c0-0.8-0.4-1.6-1-2.1c-0.5-0.4-1.1-0.6-1.7-0.6c-0.7,0-1.8,0.3-2.7,1.7c-0.5-0.3-1.1-0.6-1.8-0.6c-0.7,0-1.5,0.3-2.1,0.9c-0.4,0.4-0.8,0.9-1.1,1.5c-0.2-0.6-0.5-1.1-0.8-1.5c-0.5-0.5-1.1-0.8-1.7-0.8c0,0,0,0,0,0c-0.5,0-1.4,0.2-2.2,1.2c-0.3-0.2-0.6-0.2-0.8-0.2c-0.1,0-0.1,0-0.2,0c1.5-1.9,1.9-3.7,1.9-4.9c0-0.1,0-0.1,0-0.2c0-0.4,0-0.8-0.1-1.3c-0.5-2-1.9-3.4-3.6-3.4h0c-0.1,0-0.3,0-0.4,0c-1.6,0.2-2.8,1.6-2.9,3.2c0,0.1,0,0.4,0,0.8c0.2,1.4,1.3,2.6,2.7,2.9C15,15,11.1,17,6.8,17.9l0,0c-0.2-0.7-0.5-1.4-0.8-1.9c-1.1-1.7-2.3-2-3.1-2c-0.4,0-0.8,0.1-1.2,0.3c-1,0.5-1.6,1.4-1.6,2.5l0,0l0,0.1l0,0L0,17l0,0.1c0,1.8,1.3,3.1,2.9,3.1c0,0,0.1,0,0.1,0c0.3,0.9,0.4,1.8,0.5,2.7c0,0.3,0,0.5,0.1,0.8c0.1,0.8,0.1,1.5,0.2,2.2c0.2,1.4,0.6,4.6,4.3,4.6c0.4,0,0.9,0,1.4-0.1c0.2,0,0.7-0.2,0.8-0.9c0.1-0.5,0-1-0.4-1.2l0,0l-0.1,0c-0.4-0.2-0.8-0.8-1.1-1.5c0.9,1.3,1.8,2,2.9,2c0,0,0.1,0,0.1,0c0,0.2,0.1,0.4,0.1,0.5l0.4,0.9l0.9-0.3c0,0,1.5-0.6,4.4-0.6c2.3,0,4.8,0.4,7.5,1c0.9,0.2,1.7,0.4,2.4,0.4c3.7,0,4-3.2,4.1-4.4c0.1-0.8,0.1-1.8,0.2-2.8c0-0.6,0-1.2,0.1-1.8c0.1-0.7,0.2-1.3,0.3-1.9C33.9,19.6,35,18.3,35,16.5L35,16.5L35,16.5zM9.4,29c0.1,0,0,0.3,0,0.3c-0.5,0.1-0.9,0.1-1.3,0.1c-2.4,0-3-1.6-3.3-3.8c-0.1-0.9-0.2-1.9-0.3-3c-0.1-1.3-0.3-2.6-0.9-3.7c-0.2,0.1-0.5,0.2-0.8,0.2c-1.1,0-1.9-0.9-1.9-2.1C1,17,1,17,1,17c0,0,0,0,0,0c0,0,0,0,0,0c0,0,0,0,0,0c0,0,0,0,0,0c0-0.7,0.4-1.4,1-1.7c0.3-0.1,0.5-0.2,0.8-0.2c0.8,0,1.6,0.5,2.3,1.6c0.3,0.4,0.5,0.9,0.7,1.6l0,0l0.3,1c0.2,0.6,0.5,2.1,0.7,3.3l0,0.1l0.1,0.1c0,0,0,0,0,0C7.3,25.5,7.9,28.2,9.4,29zM34,16.6c0,1.1-0.6,2.1-1.8,2.1c-0.2,0-0.4,0-0.6-0.1c-0.3,0.9-0.5,1.9-0.6,2.9c-0.1,1.6-0.1,3.2-0.3,4.6c-0.2,2-0.9,3.5-3.1,3.5c-0.6,0-1.3-0.1-2.2-0.3c-3.2-0.8-5.8-1.1-7.8-1.1c-3.2,0-4.8,0.6-4.8,0.6s-0.1-0.2,0-0.3c0.6-0.9,3.5-1.9,7.4-1.9c0.2,0,0.4,0,0.7,0c2.2,0.1,4,0.6,5.3,0.6c1.4,0,2.2-0.6,2.6-2.9c0,0,0-0.1,0-0.1c-0.5,0.8-1.4,1.3-2.1,1.3c-0.5,0-1-0.2-1.4-0.8c-0.2-0.3-0.3-0.8-0.4-1.3c-0.5,1-1.2,2.1-2.4,2.1c0,0-0.1,0-0.1,0c-0.8,0-1-0.6-1-1.7c0-0.1,0-0.2,0-0.3c0-0.8,0.1-2.4,0.1-3.2c0,0,0,0,0-0.1c0-0.8-0.3-1.1-0.5-1.1c-0.4,0-0.8,0.6-0.9,1.4c0,0.1,0,0.4,0,0.7c0,1.2,0,3.1,0,3.9c0,0.2,0,0.3,0,0.4c-0.4,0.1-0.7,0.1-0.9,0.1c-1.3,0-1.6-0.6-1.6-1.7c-0.6,1.7-1.5,2.4-2.2,2.4c-0.6,0-1.2-0.5-1.4-1.5c-0.3,1.4-1.2,2.8-2.1,2.8c-1.2,0-2.3-1.4-3.9-5.2c0-0.2-0.1-0.4-0.1-0.5c-0.2-1.1-0.4-2.1-0.6-3c5.6-1.3,10.8-4.2,11.3-7c-0.2,0.1-0.5,0.2-0.8,0.3c-0.1,0-0.2,0-0.3,0c-1.2,0-2.2-0.9-2.3-2.1c0-0.4,0-0.7,0-0.7l0,0c0-1.1,0.9-2.1,2-2.3c0.1,0,0.2,0,0.3,0c1.2,0,2.2,1,2.6,2.6c0.1,0.4,0.1,0.7,0.1,1.1c0,0.1,0,0.1,0,0.2c0,0,0,0,0,0c-0.1,3-2.5,6.8-9.8,9.7c1.2,2.2,2.1,3.8,2.8,3.8c0.1,0,0.1,0,0.2,0c0.5-0.2,0.5-1.1,0.3-4.4c0,0,1.2-0.8,2.6-1.4c0,3.4,0.2,4.9,0.7,4.9c0.1,0,0.1,0,0.2-0.1c0.5-0.4,0.5-1.5,0.5-3.3c0-1.4-0.1-2.2-0.1-2.2c0.7-0.7,1.3-1.1,1.7-1.1c0.5,0,0.8,0.5,0.8,1.5c0.5-1.7,1.4-2.5,2.1-2.5c1,0,1.8,1.2,1.7,3.2c-0.2,3.6-0.1,4.2,0.2,4.2c0.4,0,0.8-0.7,0.7-1.5h0c-0.1-2,0.4-4.3,1.6-5.3c0.5-0.5,1-0.6,1.5-0.6c1,0,1.7,0.8,2.1,1.3c0-0.1,0-0.1,0.1-0.2c0.7-1.6,1.6-2.2,2.3-2.2c0.4,0,0.8,0.2,1.1,0.4C33.8,15.5,34,16,34,16.6C34,16.5,34,16.5,34,16.6C34,16.6,34,16.6,34,16.6zM24.2,25.9c0.2-0.1,0.3-0.3,0.5-0.4c0.2,0.2,0.4,0.4,0.7,0.6C25,26,24.7,26,24.2,25.9C24.3,25.9,24.2,25.9,24.2,25.9zM12.5,22.8c-0.3-0.4-0.7-1-1-1.6c0.3-0.1,0.6-0.3,1-0.4C12.5,21.5,12.5,22.3,12.5,22.8zM28.4,17.9c-0.2,0-0.4,0.1-0.7,0.3c-0.6,0.6-0.8,1.8-0.8,2.9c0,0.5,0.1,1,0.2,1.3c0.1,0.4,0.5,0.5,0.8,0.5c0.4,0,0.9-0.3,1.1-0.8c0.1-1.1,0.2-2.4,0.4-3.5C29.3,18.3,28.9,17.9,28.4,17.9zM28.1,21.7l0,0.2c0,0-0.1,0.1-0.1,0.1c0-0.1-0.1-0.4-0.1-0.8c0-1,0.2-1.8,0.5-2.1C28.3,19.9,28.2,20.8,28.1,21.7z"
    (:icon/license-apache) "M9.3,34c0.1-0.3,0.2-0.6,0.3-1c0.7-2.2,1.4-4.5,2.2-6.7c0,0,0-0.1,0-0.1c-0.8-0.1-1.5,0.1-2.1,0.4c0.5-0.4,1.1-0.8,1.7-0.9c-0.6-0.3-1-0.5-1.2-0.8c0.1,0,0.2,0.1,0.2,0.1c0.4,0.1,0.8,0.2,1.2,0.2c0.1,0,0.1,0,0.1-0.1c-0.1-0.7-0.4-1.4-0.7-2.1c-0.2-0.3-0.4-0.6-0.6-1c0.5,0.3,1,0.7,1.4,1.2c0-0.2,0-0.4,0.1-0.6c0.1-0.9,0.3-1.9,0.5-2.8c0.5-2,1.2-3.9,2.1-5.8c1.5-3.2,3.4-6.2,5.5-9.1c0.7-1,1.5-2,2.4-2.8c0.3-0.3,0.6-0.5,0.9-0.8c0.1-0.1,0.3-0.2,0.5-0.2c0.1,0,0.2,0,0.3,0c0.3,0.1,0.5,0.2,0.7,0.4c0.5,0.5,0.8,1,0.9,1.7c0,0.2,0,0.3,0.1,0.5c0,0.2,0,0.4,0,0.5c0,0.2,0,0.3-0.1,0.5c-0.1,0.8-0.3,1.5-0.6,2.2c-0.5,1.1-1,2.1-1.7,3c-0.4,0.6-1,1.1-1.6,1.4c0,0-0.1,0-0.1,0.1c0.5-0.1,1.1-0.2,1.6-0.5c-0.1,0.3-0.2,0.6-0.3,0.8c-0.2,0.4-0.4,0.9-0.6,1.3c-0.4,0.7-1,1.2-1.7,1.5c0,0-0.1,0-0.1,0.1c0.2,0,0.7-0.2,1.5-0.6c-0.5,1-1.2,1.8-2.2,2.2c0.4,0,0.8-0.2,1.2-0.3c-0.1,0.3-0.2,0.6-0.3,0.9c-0.4,1.1-0.9,2.2-1.5,3.2c-0.9,1.4-2.1,2.5-3.7,3.1c-0.3,0.1-0.6,0.2-1,0.3c1.4,0.2,2.6-0.2,3.6-1.2c-0.6,1.3-1.5,2.1-2.7,2.6c0.4,0.2,1.1-0.1,1.6-0.6c-0.1,0.3-0.3,0.6-0.5,0.8c-0.5,0.6-1.2,0.9-1.9,1.1c-0.6,0.1-1.2,0.2-1.7,0.1c0,0,0,0-0.1,0c0.4,0.4,0.6,0.8,0.6,1.3c-0.3-0.4-0.5-0.8-0.9-1.1c0,0,0-0.1,0-0.1c1.5-4.4,3.2-8.7,5.1-13c1.1-2.4,2.4-4.8,3.8-7.1c0.5-0.8,1.1-1.6,1.7-2.5c0,0,0-0.1,0-0.1c0,0-0.1,0.1-0.1,0.1c-1,1.3-1.9,2.6-2.7,4c-1.7,2.8-3,5.7-4.3,8.7c-1.7,3.9-3.2,7.8-4.5,11.8c-0.6,1.7-1.1,3.5-1.7,5.2C9.7,33.7,9.6,33.9,9.3,34C9.3,34,9.3,34,9.3,34z"
    (:icon/license-cc-universal) "M16.7,1c0.5,0,1,0,1.5,0c0.4,0,0.7,0.1,1.1,0.1c1.6,0.2,3.1,0.5,4.6,1.2c2.4,1,4.4,2.5,6,4.4c2.3,2.7,3.6,5.8,3.9,9.3c0.1,1.4,0.1,2.8-0.1,4.2c-0.3,1.7-0.8,3.4-1.5,4.9c-1.4,2.8-3.6,5-6.3,6.6c-3.2,1.9-6.6,2.6-10.2,2.3c-1.6-0.2-3.1-0.5-4.6-1.2c-3.7-1.6-6.5-4.2-8.4-7.8c-0.9-1.8-1.5-3.7-1.7-5.7c0-0.3-0.1-0.7-0.1-1c0-0.5,0-1,0-1.5c0-0.2,0-0.4,0.1-0.7c0.1-1.6,0.5-3.1,1.1-4.6c1.1-2.9,3-5.3,5.4-7.2c2.5-2,5.3-3,8.4-3.2C16.2,1,16.5,1,16.7,1zM31,17.4c0-0.8-0.1-1.7-0.3-2.7c-1-4.4-3.5-7.5-7.5-9.5c-1.6-0.8-3.3-1.1-5-1.2c-1.4-0.1-2.7,0.1-4,0.4C11.8,5,9.7,6.2,8,7.9c-2.3,2.4-3.7,5.2-4,8.5c-0.2,1.8,0,3.6,0.6,5.3c0.9,2.7,2.5,4.9,4.8,6.6c3,2.2,6.3,3,9.9,2.6c1.9-0.2,3.7-0.9,5.3-1.9c2.1-1.3,3.7-3,4.9-5.2C30.6,21.8,31,19.7,31,17.4zM10.7,17.1c0-1.1,0.1-2.5,0.6-4c0.3-1.1,0.8-2.2,1.5-3c0.8-1,1.9-1.6,3.2-1.9c1.3-0.3,2.5-0.2,3.8,0.2c1.4,0.5,2.5,1.5,3.2,2.8c0.6,1,0.9,2.2,1.1,3.3c0.4,2.1,0.3,4.3-0.1,6.4c-0.2,1.3-0.7,2.5-1.4,3.6c-1,1.5-2.4,2.3-4.2,2.5c-1.1,0.1-2.3,0-3.3-0.4c-1.4-0.5-2.4-1.6-3.1-2.9c-0.5-1-0.8-2.2-1-3.3C10.7,19.4,10.7,18.4,10.7,17.1zM20.2,14.7C20.2,14.7,20.2,14.7,20.2,14.7c-0.1,0-0.1,0.1-0.1,0.1c-1.4,2.3-2.7,4.7-4.1,7C16,21.9,16,22,15.9,22.1c-0.1,0.4,0,0.7,0.3,0.9c0.2,0.2,0.5,0.3,0.8,0.3c1.1,0.2,2-0.2,2.6-1.1c0.5-0.8,0.7-1.7,0.8-2.6c0.1-1.2,0.1-2.5,0.1-3.7C20.4,15.5,20.3,15.1,20.2,14.7zM14.7,19.7C14.7,19.7,14.7,19.7,14.7,19.7c0.1,0,0.1-0.1,0.1-0.1c1.1-2,2.1-3.9,3.2-5.9c0.1-0.3,0.3-0.5,0.4-0.8c0.2-0.4,0.1-0.8-0.2-1.2c-0.1-0.1-0.2-0.1-0.2-0.1c-1.1-0.2-2,0.2-2.5,1.2c-0.5,0.8-0.7,1.7-0.8,2.6c-0.1,1.1-0.1,2.3-0.1,3.4C14.6,19.2,14.7,19.4,14.7,19.7z"
    (:icon/license-gnu-gpl) "M31.8,13.5c0.6,0.3,0.8,0.8,0.6,1.4c-0.1,0.6-0.4,1-0.8,1.5c-0.6,0.8-1.3,1.4-2,2.1c-1.5,1.2-3.1,2.2-4.9,2.9c-0.8,0.3-1.7,0.6-2.5,0.7c-0.8,0.1-1.5,0.1-2.3-0.2c-0.2-0.1-0.4-0.1-0.6-0.1c-5.7,0-11.4,0-17.1,0c-0.1,0-0.1,0-0.2,0c0.1-0.5,0.2-0.9,0.3-1.3c0.8-3.5,1.6-6.9,2.4-10.4c0-0.1,0.1-0.1,0.2-0.1c4.6,0,9.2,0,13.9,0c3.7,0,7.3,0,11,0c0.1,0,0.2,0,0.2,0c0.6-0.2,1.1-0.4,1.7-0.4c0.4,0,0.7-0.1,1.1,0c0.7,0.2,1.1,0.8,1,1.5c-0.1,0.6-0.4,1.1-0.8,1.5c-0.3,0.3-0.6,0.7-1,1C31.9,13.5,31.9,13.5,31.8,13.5zM25.9,13.6c0.3-0.2,0.6-0.4,0.9-0.6c0.7-0.4,1.4-0.8,2.2-1c0.3-0.1,0.6-0.1,0.8-0.1c0.2,0,0.3,0.2,0.3,0.4c-0.1,0.2-0.1,0.4-0.3,0.6c-0.5,0.8-1.2,1.4-2,1.9c-0.4,0.3-0.8,0.6-1.2,0.9c-0.2,0.2-0.4,0.3-0.6,0.5c0,0,0,0,0,0c0.1,0,0.1-0.1,0.2-0.1c0.7-0.3,1.4-0.6,2.1-0.7c0.3-0.1,0.7-0.2,1-0.1c0.3,0,0.4,0.2,0.2,0.5c-0.2,0.2-0.3,0.5-0.6,0.6c-1.6,1.3-3.4,2.2-5.4,2.6c-0.6,0.1-1.2,0.2-1.9,0c-0.7-0.2-1.1-0.7-1.1-1.4c0-0.3,0.1-0.6,0.2-0.9c0.3-0.8,0.8-1.5,1.4-2.1c1.6-1.8,3.4-3.1,5.6-4.1c0.3-0.2,0.7-0.3,1-0.4c0,0-0.1,0-0.1,0c-0.4,0.2-0.9,0.3-1.3,0.5c-2.2,1-4.2,2.4-5.9,4.1c-0.8,0.9-1.6,1.8-2.1,2.9c-0.3,0.6-0.5,1.3-0.5,2c0,0.8,0.4,1.4,1.2,1.7c0.6,0.3,1.2,0.3,1.8,0.2c0.9-0.1,1.7-0.3,2.5-0.6c1.8-0.7,3.4-1.6,4.8-2.8c0.8-0.6,1.5-1.3,2.1-2.1c0.3-0.4,0.6-0.9,0.7-1.4c0.1-0.5-0.1-0.9-0.7-0.9c0,0-0.1,0-0.1,0c-0.1,0-0.3,0-0.4,0c0.1-0.1,0.2-0.1,0.2-0.2c0.6-0.4,1.1-0.9,1.5-1.4c0.3-0.4,0.6-0.8,0.7-1.3c0.1-0.6-0.1-1-0.7-1.1c-0.1,0-0.2,0-0.3,0c-0.4,0-0.8,0-1.2,0.1c-0.2,0.1-0.4,0.1-0.6,0.2c-1.3,0.4-2.4,1.1-3.4,2C26.6,12.4,26.2,13,25.9,13.6zM9.2,13.4c0.1-0.5,0.2-1,0.3-1.5c0-0.2,0-0.3-0.2-0.4c-0.2-0.1-0.4-0.1-0.5-0.1c-1,0-1.9,0-2.9,0c-0.2,0-0.4,0-0.6,0.1C5.1,11.6,5,11.7,5,11.9c-0.4,1.9-0.8,3.7-1.2,5.6c-0.1,0.3,0,0.5,0.3,0.6c0.1,0,0.1,0,0.2,0c1.1,0,2.1,0,3.2,0c0,0,0,0,0.1,0C8,18,8.3,17.8,8.4,17.4c0.1-0.6,0.2-1.1,0.4-1.7c0.1-0.3,0.1-0.7,0.2-1c0,0,0,0-0.1,0c-0.7,0-1.4,0-2.1,0c0,0-0.1,0-0.1,0c0,0.2-0.1,0.3-0.1,0.5c0.4,0,0.8,0,1.2,0c0,0.1,0,0.1,0,0.1c-0.2,0.7-0.3,1.4-0.5,2c0,0.1-0.1,0.1-0.2,0.1c-0.8,0-1.5,0-2.3,0c0,0-0.1,0-0.1,0c0,0,0-0.1,0-0.1C5.2,15.6,5.6,13.8,6,12c0-0.1,0.1-0.1,0.2-0.1c0.8,0,1.5,0,2.3,0c0,0,0.1,0,0.1,0c-0.1,0.5-0.2,1-0.3,1.5C8.6,13.4,8.9,13.4,9.2,13.4zM10.5,15.4c0.1,0,0.1,0,0.2,0c0.8,0,1.6,0,2.4,0c0.1,0,0.2,0,0.4,0c0.3-0.1,0.6-0.2,0.7-0.6c0.2-1,0.4-2,0.6-3c0-0.2,0-0.3-0.2-0.4c-0.2-0.1-0.4-0.1-0.5-0.1c-1.2,0-2.3,0-3.5,0c-0.1,0-0.1,0-0.2,0.1c-0.4,2-0.9,4-1.3,5.9c-0.1,0.2-0.1,0.5-0.2,0.7c0.3,0,0.6,0,0.9,0c0.1,0,0.1,0,0.1-0.1c0.1-0.4,0.2-0.8,0.3-1.2C10.3,16.4,10.4,15.9,10.5,15.4zM18.7,19.1C18.7,19.1,18.7,19.1,18.7,19.1c0-0.1,0.1-0.3,0.1-0.4c0.2-0.9,0.6-1.6,1.1-2.3c0-0.1,0.1-0.1,0-0.2c-0.4-1.2-0.7-2.5-1-3.8c-0.1-0.8-0.2-1.5-0.2-2.3c0-0.1,0-0.1,0-0.2c0,0,0,0,0,0c0,0,0,0.1,0,0.1c-0.4,1.1-0.6,2.2-0.7,3.3c-0.1,1.8,0.1,3.6,0.5,5.3C18.6,18.8,18.6,19,18.7,19.1zM15.1,17.6c0.5-2.1,0.9-4.1,1.4-6.2c-0.3,0-0.7,0-1,0c-0.5,2.3-1,4.5-1.5,6.7c1.2,0,2.4,0,3.6,0c0-0.1-0.1-0.3-0.1-0.4c0-0.1-0.1-0.1-0.1-0.1c-0.7,0-1.4,0-2.1,0C15.2,17.6,15.2,17.6,15.1,17.6zM8.4,19.6c-0.1,0.2,0,0.4,0.2,0.5c0.3,0.2,0.8,0.1,1-0.2c0.2-0.3,0.1-0.5-0.2-0.6c-0.1,0-0.3-0.1-0.4-0.1c-0.1,0-0.2-0.1,0-0.2c0.1-0.1,0.3-0.1,0.4-0.1c0.1,0,0.1,0.1,0.2,0.2c0.1,0,0.1,0,0.2,0c0-0.2,0-0.3-0.1-0.4c-0.3-0.2-0.8-0.1-1,0.2c-0.1,0.2,0,0.5,0.2,0.5c0.1,0,0.3,0.1,0.4,0.1c0.1,0,0.1,0.1,0.1,0.1c0,0.1,0,0.1-0.1,0.2C9,20,8.7,19.9,8.7,19.6C8.6,19.6,8.5,19.6,8.4,19.6zM13,19.6C13,19.6,13,19.6,13,19.6c0-0.2-0.1-0.4-0.1-0.6c-0.1,0-0.2,0-0.3,0c0,0.4,0.1,0.8,0.1,1.2c0.3,0,0.3,0,0.4-0.2c0.1-0.1,0.1-0.3,0.2-0.4c0,0,0,0,0,0c0,0.2,0,0.4,0,0.6c0.3,0,0.3,0,0.4-0.2c0.1-0.2,0.2-0.4,0.3-0.6c0.1-0.1,0.1-0.2,0.2-0.4c-0.3,0-0.3,0-0.4,0.2c-0.1,0.2-0.2,0.3-0.2,0.5c0,0,0,0,0,0c0-0.2,0-0.4,0-0.6c-0.3,0-0.3,0-0.4,0.2C13.1,19.3,13.1,19.5,13,19.6zM14.9,20.1c0.1,0.1,0.2,0,0.3,0c0-0.2,0-0.3,0.1-0.5c0-0.1,0.1-0.3,0.1-0.4c0-0.2,0-0.3-0.2-0.3c-0.2,0-0.4,0-0.5,0.1c-0.1,0.1-0.2,0.2-0.3,0.4c0.1,0,0.3,0,0.3-0.1c0.1-0.1,0.2-0.1,0.3-0.1c0,0,0.1,0.1,0.1,0.1c0,0-0.1,0.1-0.1,0.1c-0.1,0-0.3,0-0.4,0.1c-0.2,0-0.3,0.1-0.3,0.3c-0.1,0.2,0,0.4,0.2,0.4C14.5,20.2,14.7,20.2,14.9,20.1zM3.6,19.2c0-0.1,0-0.1,0-0.2c0-0.1,0.1-0.2,0.2-0.1c0.2,0,0.4,0,0.6,0c0.1,0,0.1,0,0.1-0.1c0-0.1,0-0.1,0-0.2c-0.4,0-0.7,0-1,0c0,0-0.1,0.1-0.1,0.1c0,0.2-0.1,0.3-0.1,0.5c-0.1,0.3-0.1,0.6-0.2,1c0.1,0,0.1,0,0.2,0c0.1,0,0.2,0,0.2-0.1c0-0.1,0.1-0.3,0.1-0.4c0-0.1,0-0.1,0.1-0.1c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0-0.1,0-0.1,0-0.2C4.1,19.2,3.9,19.2,3.6,19.2zM6.2,19.8c-0.1,0-0.3,0-0.4,0.1c-0.1,0.1-0.2,0.1-0.3,0c-0.1,0-0.1-0.1-0.1-0.2C5.7,19.7,5.9,19.7,6.2,19.8c0-0.1,0-0.1,0-0.1c0-0.2,0.1-0.3-0.1-0.5C6.1,19,5.9,19,5.8,19C5.3,19,5,19.5,5.2,19.9c0,0.1,0.1,0.2,0.2,0.2C5.6,20.3,6.1,20.1,6.2,19.8zM7.5,19.7c0.1-0.2,0.1-0.4-0.1-0.6C7.3,18.9,7.1,19,6.9,19c-0.3,0.1-0.5,0.6-0.4,0.9c0,0.1,0.1,0.2,0.2,0.2C6.9,20.3,7.4,20.1,7.5,19.7c-0.2,0.1-0.3,0.1-0.4,0.2C7,20,6.9,20,6.8,19.9c-0.1-0.1-0.1-0.1-0.1-0.2C7,19.7,7.2,19.7,7.5,19.7zM16.5,19.7C16.6,19.7,16.6,19.7,16.5,19.7c0.3,0,0.5,0,0.7,0c0,0,0.1,0,0.1,0c0.2-0.3,0-0.6-0.3-0.7c-0.2,0-0.4,0.1-0.6,0.3c-0.2,0.2-0.2,0.5-0.1,0.7c0,0,0,0.1,0.1,0.1c0.2,0.2,0.4,0.2,0.6,0.1c0.2-0.1,0.3-0.2,0.4-0.4c-0.2,0-0.2,0-0.4,0.1c-0.1,0-0.2,0.1-0.3,0C16.6,19.9,16.6,19.8,16.5,19.7zM11,19.4c0-0.3-0.2-0.5-0.5-0.4c-0.3,0-0.6,0.3-0.6,0.7c-0.1,0.4,0.2,0.6,0.5,0.5C10.8,20.1,11,19.8,11,19.4zM11.7,19.3c0.1,0,0.1,0,0.2,0c0-0.1,0-0.2,0.1-0.2c-0.1,0-0.1,0-0.2,0c0-0.1,0-0.2,0.2-0.1c0.1,0,0.1,0,0.1-0.1c0,0,0-0.1,0.1-0.2c-0.2,0-0.3,0-0.4,0c-0.2,0-0.2,0.2-0.3,0.4c-0.1,0-0.1,0-0.2,0c0,0.1,0,0.2-0.1,0.2c0.1,0,0.1,0,0.2,0c-0.1,0.3-0.1,0.6-0.2,0.9c0.1,0,0.2,0,0.3,0C11.5,19.9,11.6,19.6,11.7,19.3zM12.5,18.6c-0.2,0.1-0.4,0.2-0.4,0.4c-0.1,0-0.2,0.2-0.2,0.3c0,0,0.1,0,0.1,0c0,0.2-0.1,0.4-0.1,0.6c-0.1,0.3,0,0.4,0.3,0.3c0,0,0.1,0,0.1,0c0-0.1,0-0.2,0-0.2c-0.1,0-0.1,0-0.2,0c0-0.2,0.1-0.4,0.1-0.7c0.1,0,0.1,0,0.2,0c0-0.1,0-0.2,0.1-0.2c-0.1,0-0.1,0-0.2,0C12.4,18.9,12.4,18.7,12.5,18.6zM16.4,19.1c-0.1,0-0.2-0.1-0.3-0.1c-0.1,0-0.2,0-0.3,0c-0.1,0-0.1,0-0.1,0.1c-0.1,0.3-0.1,0.7-0.2,1c0,0,0,0.1,0,0.1c0.1,0,0.2,0,0.3,0c0.1-0.2,0.1-0.5,0.2-0.7c0.1-0.2,0.1-0.3,0.4-0.2C16.2,19.2,16.3,19.2,16.4,19.1zM4.6,20.2c0.1-0.2,0.1-0.4,0.2-0.7c0.1-0.2,0.1-0.3,0.4-0.2c0-0.1,0.1-0.2,0.1-0.3C5.1,19,5.1,19,5,19c-0.1,0-0.3,0-0.5,0c-0.1,0.4-0.2,0.8-0.3,1.2C4.4,20.2,4.5,20.2,4.6,20.2zM30.8,25.7c0.2,0,0.3,0,0.4,0c0.1,0,0.1,0,0.1-0.1c0.1-0.3,0.1-0.6,0.2-0.9c0.1-0.2,0.1-0.4,0.3-0.5c0.1,0,0.2-0.1,0.3,0c0.1,0,0.1,0.1,0.1,0.2c0,0.1,0,0.3-0.1,0.4c-0.1,0.3-0.1,0.6-0.2,0.9c0.1,0,0.1,0,0.2,0c0.4,0,0.4,0,0.4-0.3c0.1-0.3,0.1-0.6,0.3-0.9c0-0.1,0.1-0.2,0.2-0.3c0.1,0,0.2,0,0.2,0c0.1,0,0.1,0.1,0.1,0.2c0,0.1,0,0.1,0,0.2c-0.1,0.4-0.2,0.7-0.3,1.1c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0.1-0.4,0.2-0.7,0.2-1.1c0-0.1,0-0.3,0-0.4c0-0.3-0.2-0.4-0.4-0.4c-0.2,0-0.4,0.1-0.6,0.2c0,0-0.1,0.1-0.1,0.1c-0.2-0.5-0.6-0.5-1.2,0c0-0.1,0-0.2,0-0.3c-0.2,0-0.3,0-0.5,0C31.1,24.4,31,25,30.8,25.7zM27.8,23.7c0.1-0.3,0.1-0.6,0.2-0.9c0.2,0,0.4,0,0.6,0c-0.2,1-0.4,1.9-0.7,2.9c-0.1,0-0.3,0-0.5,0c0-0.1,0-0.2,0-0.3c0,0,0,0,0,0c0,0,0,0.1-0.1,0.1c-0.2,0.2-0.4,0.3-0.6,0.2c-0.3,0-0.5-0.2-0.5-0.5c-0.1-0.7,0.5-1.6,1.5-1.5C27.8,23.7,27.8,23.7,27.8,23.7zM26.8,24.9c0.1,0.1,0.1,0.2,0.2,0.3c0.1,0.1,0.2,0.1,0.3,0c0.1-0.1,0.2-0.2,0.2-0.3c0.1-0.2,0.1-0.4,0.2-0.6c0,0,0-0.1-0.1-0.1c-0.2,0-0.4,0-0.5,0.1C27,24.5,26.9,24.7,26.8,24.9zM11.7,23.7c-0.1,0.7-0.3,1.3-0.4,2c-0.1,0-0.3,0-0.5,0c0-0.1,0-0.3,0-0.4c-0.1,0.1-0.1,0.1-0.2,0.2c-0.1,0.1-0.3,0.2-0.5,0.3c-0.4,0-0.6-0.2-0.6-0.6c0-0.8,0.6-1.4,1.4-1.4C11.2,23.7,11.4,23.7,11.7,23.7zM11,24.1c-0.5,0-0.9,0.4-0.9,0.9c0,0.1,0.1,0.2,0.2,0.2c0.2,0,0.3-0.1,0.4-0.3C10.9,24.7,10.9,24.4,11,24.1zM18.5,25.7c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0.1-0.3,0.1-0.6,0.2-0.9c0-0.1,0.1-0.1,0.2-0.1c0.2,0,0.5,0,0.7,0c0,0,0.1,0,0.1-0.1c0-0.1,0.1-0.3,0.1-0.4c-0.3,0-0.6,0-0.9,0c0.1-0.2,0.1-0.5,0.2-0.7c0.3,0,0.7,0,1,0c0-0.2,0.1-0.4,0.1-0.5c-0.5,0-1.1,0-1.6,0C18.9,23.8,18.7,24.8,18.5,25.7zM1.5,25.7c0.1,0,0.1,0,0.1-0.1c0.1-0.3,0.1-0.6,0.2-0.9c0-0.1,0.1-0.1,0.1-0.1c0.2,0,0.5,0,0.7,0c0,0,0.1,0,0.1-0.1c0-0.1,0.1-0.2,0.1-0.4c-0.3,0-0.6,0-0.9,0c0.1-0.2,0.1-0.5,0.2-0.7c0.3,0,0.7,0,1,0c0-0.2,0.1-0.4,0.1-0.5c-0.5,0-0.9,0-1.3,0c-0.3,0-0.3,0-0.3,0.2C1.4,24,1.2,24.8,1,25.7C1.2,25.7,1.3,25.7,1.5,25.7zM29.4,25.7c-0.4,0-0.7-0.2-0.8-0.5c-0.1-0.6,0.3-1.5,1.2-1.5c0.6,0,0.9,0.4,0.8,1C30.5,25.3,30,25.7,29.4,25.7zM29.2,24.9c0,0.2,0.1,0.3,0.3,0.3c0.1,0,0.2,0,0.3-0.1c0.2-0.2,0.3-0.4,0.3-0.7c0-0.2-0.2-0.4-0.4-0.3c-0.1,0-0.1,0.1-0.2,0.2C29.3,24.5,29.2,24.7,29.2,24.9zM15.9,23.7c-0.1,0-0.1,0-0.1,0.1c-0.1,0.4-0.2,0.8-0.3,1.2c0,0.2-0.1,0.4-0.1,0.6c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0.1-0.2,0.1-0.5,0.2-0.7c0-0.1,0.1-0.3,0.2-0.4c0.1-0.1,0.2-0.2,0.4-0.2c0.2,0,0.2,0.1,0.2,0.2c0,0.1,0,0.2-0.1,0.3c-0.1,0.3-0.2,0.6-0.2,1c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0.1-0.3,0.2-0.7,0.2-1c0-0.1,0.1-0.3,0.1-0.4c0-0.2-0.1-0.4-0.4-0.4c-0.3,0-0.5,0.1-0.7,0.3c0,0-0.1,0.1-0.1,0.1c0-0.1,0-0.2,0-0.3C16.2,23.8,16,23.8,15.9,23.7zM7.3,24.9c0,0.2,0,0.3,0.3,0.3c0.2,0,0.5,0,0.7,0c0,0.1,0,0.2,0,0.4c-0.4,0.1-0.7,0.1-1.1,0c-0.3-0.1-0.4-0.3-0.5-0.5c-0.1-0.6,0.3-1.3,1-1.4c0.1,0,0.3,0,0.4,0c0.2,0,0.4,0.2,0.4,0.4c0.1,0.3,0,0.5-0.2,0.6c-0.2,0.2-0.5,0.2-0.8,0.2C7.5,24.9,7.4,24.9,7.3,24.9zM7.4,24.5c0.1,0,0.2,0,0.3,0c0.1,0,0.2,0,0.3-0.1c0,0,0.1-0.1,0.1-0.1c0,0,0-0.1-0.1-0.1C7.8,24.1,7.5,24.2,7.4,24.5zM22.7,24.9c0,0.2,0,0.3,0.2,0.3c0.2,0,0.5,0,0.7,0c0,0.1,0,0.2,0,0.4c-0.4,0.1-0.7,0.1-1.1,0c-0.2-0.1-0.4-0.2-0.4-0.5c-0.1-0.6,0.3-1.3,1-1.5c0.1,0,0.3,0,0.4,0c0.3,0,0.4,0.2,0.4,0.4c0,0.2,0,0.5-0.3,0.6c-0.2,0.2-0.5,0.2-0.8,0.2C22.9,24.9,22.8,24.9,22.7,24.9zM22.8,24.5c0.1,0,0.2,0,0.3,0c0.1,0,0.2,0,0.3-0.1c0,0,0.1-0.1,0.1-0.1c0,0,0-0.1-0.1-0.1C23.1,24.1,22.9,24.2,22.8,24.5zM24.8,24.9c0,0.2,0.1,0.3,0.3,0.3c0.2,0,0.5,0,0.7,0c0,0.1,0,0.2,0,0.3c0,0,0,0.1-0.1,0.1c-0.3,0-0.6,0.1-0.9,0c-0.4,0-0.6-0.3-0.6-0.7c0-0.6,0.4-1.2,1-1.3c0.1,0,0.3,0,0.4,0c0.3,0,0.4,0.2,0.5,0.4c0,0.2-0.1,0.5-0.3,0.6c-0.2,0.1-0.5,0.2-0.8,0.2C24.9,24.9,24.8,24.9,24.8,24.9zM24.8,24.5c0.2,0,0.4,0,0.6-0.1c0,0,0.1-0.1,0.1-0.1c0,0,0-0.1-0.1-0.1C25.2,24.1,24.9,24.2,24.8,24.5zM6.2,25.2c0,0,0,0.1,0,0.2c0,0.2,0,0.2-0.2,0.3c-0.3,0-0.5,0-0.8,0c-0.3,0-0.5-0.2-0.5-0.5c-0.1-0.7,0.4-1.6,1.3-1.5c0.3,0,0.5,0.2,0.5,0.4c0.1,0.3,0,0.5-0.3,0.7c-0.2,0.1-0.5,0.2-0.8,0.2c-0.1,0-0.2,0-0.2,0c0,0.2,0,0.3,0.2,0.3C5.7,25.2,6,25.2,6.2,25.2zM5.3,24.5c0.1,0,0.2,0,0.3,0c0.1,0,0.2,0,0.3-0.1c0,0,0.1-0.1,0.1-0.1c0,0,0-0.1-0.1-0.1C5.7,24.1,5.4,24.2,5.3,24.5zM12.9,25.6c0.2-0.1,0.4-0.3,0.4-0.5c0-0.2-0.1-0.4-0.3-0.5c-0.1-0.1-0.2-0.1-0.3-0.2c0,0-0.1-0.1-0.1-0.2c0,0,0.1-0.1,0.1-0.1c0.2,0,0.3,0,0.5,0c0-0.1,0.1-0.3,0.2-0.4c-0.4-0.1-0.8-0.1-1.1,0.1c-0.4,0.3-0.4,0.7,0,1c0.1,0,0.2,0.1,0.2,0.1c0,0,0.1,0.1,0.1,0.2c-0.1,0-0.1,0.1-0.2,0.1c-0.2,0-0.4,0-0.6,0c0,0.1-0.1,0.3-0.2,0.4C12.1,25.7,12.5,25.8,12.9,25.6zM3.9,24.7c0.1-0.3,0.3-0.6,0.7-0.5c0-0.2,0.1-0.4,0.1-0.5c-0.4,0-0.6,0.2-0.8,0.5c0-0.2,0-0.3,0-0.4c-0.2,0-0.3,0-0.5,0C3.3,24.4,3.2,25,3,25.7c0.2,0,0.4,0,0.6,0C3.7,25.4,3.8,25,3.9,24.7zM21,23.7c-0.1,0-0.1,0-0.1,0.1c-0.1,0.3-0.1,0.6-0.2,0.9c-0.1,0.3-0.1,0.6-0.2,0.9c0,0,0,0,0,0c0.1,0,0.2,0,0.3,0c0.2,0,0.2,0,0.3-0.2c0.1-0.3,0.1-0.6,0.2-0.8c0.1-0.3,0.3-0.5,0.7-0.5c0-0.2,0.1-0.3,0.1-0.5c-0.4,0-0.6,0.2-0.8,0.4c0-0.1,0-0.2,0-0.4C21.3,23.8,21.1,23.8,21,23.7zM14.8,23.7c-0.1,0-0.1,0-0.1,0.1c-0.1,0.4-0.2,0.8-0.3,1.2c0,0.2-0.1,0.4-0.1,0.6c0.2,0,0.3,0,0.5,0c0.1,0,0.1,0,0.1-0.1c0.1-0.6,0.3-1.1,0.4-1.7c0,0,0-0.1,0-0.2C15.1,23.8,15,23.8,14.8,23.7zM15.2,22.8c-0.2,0-0.4,0.1-0.4,0.3c0,0.2,0.1,0.4,0.3,0.4c0.2,0,0.4-0.2,0.4-0.4C15.5,22.9,15.4,22.8,15.2,22.8zM13.7,11.9c-0.8,0-1.5,0-2.3,0c-0.1,0-0.1,0-0.1,0.1c-0.2,0.7-0.3,1.4-0.5,2.1c-0.1,0.3-0.1,0.5-0.2,0.8c0.8,0,1.7,0,2.5,0C13.4,13.9,13.6,12.9,13.7,11.9C13.8,11.9,13.8,11.9,13.7,11.9zM14.5,19.8c0,0-0.1,0.1-0.1,0.1c0,0,0,0.1,0.1,0.1c0.2,0.1,0.4-0.1,0.4-0.3C14.8,19.7,14.7,19.7,14.5,19.8zM6,19.4c0-0.1,0-0.2-0.1-0.2c-0.1,0-0.2,0-0.3,0.2C5.7,19.4,5.8,19.4,6,19.4zM7.2,19.4c0-0.1,0-0.2-0.1-0.2c-0.1,0-0.2,0-0.3,0.2C7,19.4,7.1,19.4,7.2,19.4zM17.1,19.4c0-0.1,0-0.2-0.1-0.2c-0.1,0-0.2,0-0.3,0.2C16.8,19.4,16.9,19.4,17.1,19.4zM10.3,19.9c0.1,0,0.2,0,0.2,0c0.2-0.1,0.2-0.2,0.2-0.4c0-0.1,0-0.2-0.1-0.2c-0.1,0-0.2,0-0.3,0c-0.1,0.1-0.2,0.3-0.2,0.5C10.2,19.8,10.2,19.9,10.3,19.9z"
    (:icon/license-mit) "M13.2,11.8c0.9,0,1.8,0,2.7,0c0,4.1,0,8.2,0,12.3c-0.6,0-1.1,0-1.7,0c0-3.2,0-6.4,0-9.7c-0.8,3.3-1.6,6.5-2.5,9.7c-0.5,0-1,0-1.5,0c-0.8-3.2-1.6-6.4-2.4-9.7c0,3.3,0,6.5,0,9.7c-0.6,0-1.1,0-1.8,0c0-4.1,0-8.2,0-12.3c0.9,0,1.8,0,2.7,0c0.7,2.9,1.5,5.9,2.2,9C11.7,17.7,12.4,14.8,13.2,11.8zM20.9,11.9c0,0.7,0,1.3,0,2c1.1,0,2.1,0,3.1,0c0,3.5,0,6.9,0,10.3c0.7,0,1.4,0,2.1,0c0-3.5,0-6.9,0-10.4c1.1,0,2.1,0,3.1,0c0-0.7,0-1.3,0-1.9C26.4,11.9,23.7,11.9,20.9,11.9zM17.7,24.1c0.7,0,1.3,0,1.9,0c0-4.1,0-8.2,0-12.3c-0.7,0-1.3,0-1.9,0C17.7,16,17.7,20,17.7,24.1zM34,17.5C34,26.6,26.6,34,17.5,34C8.4,34,1,26.6,1,17.5C1,8.4,8.4,1,17.5,1C26.6,1,34,8.4,34,17.5zM31.9,17.5c0-7.9-6.4-14.4-14.4-14.4C9.6,3.1,3.1,9.6,3.1,17.5c0,7.9,6.4,14.4,14.4,14.4C25.4,31.9,31.9,25.4,31.9,17.5z"
    (:icon/link) "M31.7,20.7l-3.1-3.1c-1.2-1.2-3.1-1.2-4.2,0c-0.6,0.6-0.9,1.3-0.9,2.1c0,0.8,0.3,1.5,0.9,2.1l3.1,3.1c0.3,0.3,0.5,0.8,0.5,1.3c0,0.5-0.2,1-0.5,1.3c-0.7,0.7-1.9,0.7-2.6,0l-5.4-5.4c0.8,0,1.5-0.3,2-0.9c1.5-1.5,2.3-3.4,2.3-5.5s-0.8-4-2.3-5.5l-7-6.9C12.9,1.8,11,1,8.9,1C6.8,1,4.8,1.8,3.3,3.3C1.8,4.8,1,6.7,1,8.8s0.8,4,2.3,5.5l3.4,3.3c1.2,1.2,3.1,1.2,4.2,0c0.6-0.6,0.9-1.3,0.9-2.1c0-0.8-0.3-1.5-0.9-2.1l-3.4-3.3C7.2,9.8,7,9.3,7,8.8s0.2-1,0.5-1.3c0.7-0.7,1.9-0.7,2.6,0l5.4,5.4c-0.7,0-1.5,0.3-2,0.9c-1.5,1.5-2.3,3.4-2.3,5.5s0.8,4,2.3,5.5l7,6.9c1.5,1.5,3.5,2.3,5.6,2.3c2.1,0,4.1-0.8,5.6-2.3c1.5-1.5,2.3-3.4,2.3-5.5C34,24.1,33.2,22.1,31.7,20.7zM8.9,6c-0.8,0-1.5,0.3-2,0.8C6.3,7.3,6,8,6,8.8c0,0.8,0.3,1.5,0.8,2l3.4,3.3c0.4,0.4,0.6,0.9,0.6,1.4c0,0.5-0.2,1-0.6,1.4c-0.8,0.8-2.1,0.8-2.8,0L4,13.6c-1.3-1.3-2-3-2-4.8S2.7,5.3,4,4c1.3-1.3,3-2,4.9-2c1.8,0,3.6,0.7,4.9,2l7,6.9c1.3,1.3,2,3,2,4.8c0,1.8-0.7,3.5-2,4.8c-0.8,0.8-2.1,0.8-2.8,0c-0.4-0.4-0.6-0.8-0.6-1.4c0-0.5,0.2-0.9,0.5-1.2c0.6-0.6,0.9-1.3,0.9-2.1c0,0,0,0,0,0c0,0,0-0.1,0-0.1c0-0.8-0.3-1.5-0.8-2l-7-6.9C10.4,6.3,9.6,6,8.9,6zM31,31c-1.3,1.3-3,2-4.9,2c-1.8,0-3.6-0.7-4.9-2l-7-6.9c-1.3-1.3-2-3-2-4.8s0.7-3.5,2-4.8c0.4-0.4,0.9-0.6,1.4-0.6s1,0.2,1.4,0.6c0.4,0.4,0.6,0.8,0.6,1.4c0,0.5-0.2,0.9-0.5,1.2c-0.6,0.6-0.9,1.3-0.9,2.1c0,0,0,0,0,0c0,0,0,0.1,0,0.1c0,0.8,0.3,1.5,0.8,2l7,6.9c1.1,1.1,3,1.1,4,0c0.5-0.5,0.8-1.3,0.8-2c0-0.8-0.3-1.5-0.8-2l-3.1-3.1c-0.4-0.4-0.6-0.9-0.6-1.4c0-0.5,0.2-1,0.6-1.4c0.8-0.8,2.1-0.8,2.8,0l3.1,3.1c1.3,1.3,2,3,2,4.8C33,28,32.3,29.7,31,31z"
    (:icon/lock) "M28.5,14H27v-3.5C27,5.2,22.7,1,17.5,1h-0.1C12.3,1,8,5.2,8,10.5V14H6.5C4.6,14,3,15.6,3,17.5v13C3,32.4,4.6,34,6.5,34h22c1.9,0,3.5-1.6,3.5-3.5v-13C32,15.6,30.4,14,28.5,14zM9,10.5C9,5.8,12.8,2,17.5,2h0.1c4.7,0,8.5,3.8,8.5,8.5V14h-3v-3.5c0-3-2.5-5.5-5.5-5.5S12,7.5,12,10.5V14H9V10.5zM22,14h-9v-3.5C13,8,15,6,17.5,6S22,8,22,10.5V14zM31,30.5c0,1.4-1.1,2.5-2.5,2.5h-22C5.1,33,4,31.9,4,30.5v-13C4,16.1,5.1,15,6.5,15h22c1.4,0,2.5,1.1,2.5,2.5V30.5zM20.4,21.9c0-0.9-0.4-1.7-1.1-2.2c-0.7-0.6-1.6-0.8-2.5-0.6c-1.1,0.2-2,1.1-2.3,2.3c-0.2,1.1,0.3,2.3,1.2,2.9l-0.6,3.4c-0.1,0.3,0,0.7,0.3,1c0.2,0.3,0.6,0.4,0.9,0.4h2.1c0.4,0,0.7-0.2,0.9-0.4c0.2-0.3,0.3-0.6,0.3-1l-0.6-3.4C20,23.7,20.4,22.8,20.4,21.9zM18.6,23.4c-0.3,0.2-0.5,0.5-0.4,0.9l0.6,3.5c0,0.1,0,0.1,0,0.1c0,0-0.1,0.1-0.2,0.1h-2.1c-0.1,0-0.1,0-0.2-0.1c0,0-0.1-0.1,0-0.1l0.6-3.5c0.1-0.3-0.1-0.7-0.4-0.9c-0.7-0.4-1-1.2-0.9-1.9c0.1-0.7,0.7-1.3,1.5-1.5c0.1,0,0.3,0,0.4,0c0.5,0,0.9,0.2,1.3,0.4c0.4,0.4,0.7,0.9,0.7,1.4C19.4,22.5,19.1,23.1,18.6,23.4z"
    (:icon/logo-dark) "M29.3,10.1V3.5l-6-3.5l-5.7,3.3L11.8,0l-6,3.5v6.6L0,13.4v7l5.7,3.3v6.6l6,3.5l5.7-3.3l5.7,3.3l6-3.5v-6.6l5.7-3.3v-7L29.3,10.1zM22.9,0.9v5.6l-4.8-2.8L22.9,0.9zM17.2,17.1V23l-5.1-3v-5.9L17.2,17.1zM22.9,20l-5.1,3v-5.9l5.1-3V20L22.9,20zM16.9,3.7l-4.8,2.8V0.9L16.9,3.7zM0.6,19.7v-5.9l5.7-3.3V3.8l5.1-3v6.6l5.7-3.3v5.9l-5.7,3.3V20l-5.1,3v-6.6L0.6,19.7zM6.3,24l4.8,2.8l-4.8,2.8V24L6.3,24zM28.7,29.6l-4.8-2.8l4.8-2.8V29.6L28.7,29.6zM34.4,19.7l-5.7-3.3V23l-5.1-3v-6.6l-5.7-3.3V4.2l5.7,3.3V0.9l5.1,3v6.6l5.7,3.3L34.4,19.7L34.4,19.7z"
    (:icon/logo-light) "M29.3,10.1V3.5l-6-3.5l-5.7,3.3L11.8,0l-6,3.5v6.6L0,13.4v7l5.7,3.3v6.6l6,3.5l5.7-3.3l5.7,3.3l6-3.5v-6.6l5.7-3.3v-7L29.3,10.1zM22.6,13.6l-5.1,3l-5.1-3l5.1-3L22.6,13.6zM12.1,14.1l5.1,3V23l-5.1-3V14.1zM16.9,3.7l-4.8,2.8V0.9L16.9,3.7zM0.9,20.2l4.8-2.8V23L0.9,20.2zM23.2,33.1l-5.7-3.3l-5.7,3.3l-5.1-3l5.7-3.3l-5.7-3.3l5.1-3l5.7,3.3l5.7-3.3l5.1,3l-5.7,3.3l5.7,3.3L23.2,33.1zM28.7,29.6l-4.8-2.8l4.8-2.8V29.6L28.7,29.6zM29.3,23v-5.6l4.8,2.8L29.3,23zM34.4,19.7l-5.7-3.3V23l-5.1-3v-6.6l-5.7-3.3V4.2l5.7,3.3V0.9l5.1,3v6.6l5.7,3.3L34.4,19.7L34.4,19.7z"
    (:icon/mag-glass) "M30.9,30.1L23,22.3c1.9-2,3-4.8,3-7.8C26,8.2,20.8,3,14.5,3S3,8.2,3,14.5S8.2,26,14.5,26c3,0,5.7-1.2,7.8-3l7.9,7.9c0.1,0.1,0.2,0.1,0.4,0.1s0.3,0,0.4-0.1C31,30.7,31,30.3,30.9,30.1zM14.5,25C8.7,25,4,20.3,4,14.5S8.7,4,14.5,4S25,8.7,25,14.5S20.3,25,14.5,25z"
    (:icon/open-in-editor) "M35,10.5v21c0,1.9-1.6,3.5-3.5,3.5h-28C1.6,35,0,33.4,0,31.5v-28C0,1.6,1.6,0,3.5,0h21C24.8,0,25,0.2,25,0.5S24.8,1,24.5,1h-21C2.1,1,1,2.1,1,3.5v28C1,32.9,2.1,34,3.5,34h28c1.4,0,2.5-1.1,2.5-2.5v-21c0-0.3,0.2-0.5,0.5-0.5S35,10.2,35,10.5zM3,4c0,0.6,0.4,1,1,1s1-0.4,1-1c0-0.6-0.4-1-1-1S3,3.4,3,4zM9,4c0-0.6-0.4-1-1-1S7,3.4,7,4c0,0.6,0.4,1,1,1S9,4.6,9,4zM12,3c-0.6,0-1,0.4-1,1c0,0.6,0.4,1,1,1s1-0.4,1-1C13,3.4,12.6,3,12,3zM18.5,14.4l-2.8,10.3c-0.1,0.3,0.1,0.5,0.4,0.6c0,0,0.1,0,0.1,0c0.2,0,0.4-0.1,0.5-0.4l2.8-10.3c0.1-0.3-0.1-0.5-0.4-0.6C18.8,13.9,18.6,14.1,18.5,14.4zM22.4,23.5c0.1,0.2,0.3,0.3,0.4,0.3c0.1,0,0.2,0,0.2-0.1l6.4-3.2c0.4-0.2,0.6-0.5,0.6-0.9c0-0.4-0.2-0.7-0.6-0.9L23,15.6c-0.2-0.1-0.5,0-0.7,0.2c-0.1,0.2,0,0.5,0.2,0.7l6.4,3.2l-6.4,3.2C22.3,23,22.2,23.3,22.4,23.5zM12.8,15.8c-0.1-0.2-0.4-0.3-0.7-0.2l-6.4,3.2c-0.4,0.2-0.6,0.5-0.6,0.9c0,0.4,0.2,0.7,0.6,0.9l6.4,3.2c0.1,0,0.1,0.1,0.2,0.1c0.2,0,0.4-0.1,0.4-0.3c0.1-0.2,0-0.5-0.2-0.7l-6.4-3.2l6.4-3.2C12.8,16.3,12.9,16,12.8,15.8zM35,0.3c-0.1-0.1-0.1-0.2-0.3-0.3c-0.1,0-0.1,0-0.2,0h-6C28.2,0,28,0.2,28,0.5S28.2,1,28.5,1h4.8l-5.1,5.1c-0.2,0.2-0.2,0.5,0,0.7C28.2,7,28.4,7,28.5,7s0.3,0,0.4-0.1L34,1.7v4.8C34,6.8,34.2,7,34.5,7S35,6.8,35,6.5v-6C35,0.4,35,0.4,35,0.3z"
    (:icon/pen-edit) "M3 17.25V21h3.75L17.81 9.94l-3.75-3.75L3 17.25zM20.71 7.04c.39-.39.39-1.02 0-1.41l-2.34-2.34c-.39-.39-1.02-.39-1.41 0l-1.83 1.83 3.75 3.75 1.83-1.83z"
    (:icon/plus-sign) "M30,3H5C3.9,3,3,3.9,3,5v25c0,1.1,0.9,2,2,2h25c1.1,0,2-0.9,2-2V5C32,3.9,31.1,3,30,3zM31,30c0,0.6-0.4,1-1,1H5c-0.6,0-1-0.4-1-1V5c0-0.6,0.4-1,1-1h25c0.6,0,1,0.4,1,1V30zM25,17.5c0,0.3-0.2,0.5-0.5,0.5H18v6.5c0,0.3-0.2,0.5-0.5,0.5S17,24.8,17,24.5V18h-6.5c-0.3,0-0.5-0.2-0.5-0.5s0.2-0.5,0.5-0.5H17v-6.5c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5V17h6.5C24.8,17,25,17.2,25,17.5z"
    (:icon/pull-up-override) "M14,25L10,25L16,19L22,25L18,25L18,31L14,31L14,25ZM16,1C20.415,1 24,4.585 24,9C24,13.415 20.415,17 16,17C11.585,17 8,13.415 8,9C8,4.585 11.585,1 16,1ZM16,3C12.689,3 10,5.689 10,9C10,12.311 12.689,15 16,15C19.311,15 22,12.311 22,9C22,5.689 19.311,3 16,3Z"
    (:icon/push-down-override) "M14,25L14,19L18,19L18,25L22,25L16,31L10,25L14,25ZM26.5,21.5L22,17L25,14L29.5,18.5L32,16L32,24L24,24L26.5,21.5ZM5.5,21.5L8,24L0,24L0,16L2.5,18.5L7,14L10,17L5.5,21.5ZM16,1C20.415,1 24,4.585 24,9C24,13.415 20.415,17 16,17C11.585,17 8,13.415 8,9C8,4.585 11.585,1 16,1ZM16,3C12.689,3 10,5.689 10,9C10,12.311 12.689,15 16,15C19.311,15 22,12.311 22,9C22,5.689 19.311,3 16,3ZM16,5C18.208,5 20,6.792 20,9C20,11.208 18.208,13 16,13C13.792,13 12,11.208 12,9C12,6.792 13.792,5 16,5Z"
    (:icon/rar) "M32,9.2c0-0.6-0.2-1.2-0.7-1.6l-5.9-5.9C25,1.2,24.4,1,23.8,1L4.3,1C3.6,1,3,1.6,3,2.3l0,30.4C3,33.4,3.6,34,4.3,34h26.4c0.7,0,1.3-0.6,1.3-1.3L32,9.2zM30.7,33H4.3C4.1,33,4,32.9,4,32.7L4,2.3C4,2.1,4.1,2,4.3,2l19.5,0c0.3,0,0.7,0.1,0.9,0.4l5.9,5.9C30.8,8.5,31,8.9,31,9.2l0,23.5C31,32.9,30.9,33,30.7,33zM29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM18,13.5c0,0.3-0.2,0.5-0.5,0.5S17,13.8,17,13.5s0.2-0.5,0.5-0.5S18,13.2,18,13.5zM18,11.5c0,0.3-0.2,0.5-0.5,0.5S17,11.8,17,11.5s0.2-0.5,0.5-0.5S18,11.2,18,11.5zM18,9.5c0,0.3-0.2,0.5-0.5,0.5S17,9.8,17,9.5C17,9.2,17.2,9,17.5,9S18,9.2,18,9.5zM18,7.5c0,0.3-0.2,0.5-0.5,0.5S17,7.8,17,7.5S17.2,7,17.5,7S18,7.2,18,7.5zM18,5.5c0,0.3-0.2,0.5-0.5,0.5S17,5.8,17,5.5C17,5.2,17.2,5,17.5,5S18,5.2,18,5.5zM17,3.5C17,3.2,17.2,3,17.5,3S18,3.2,18,3.5s-0.2,0.5-0.5,0.5S17,3.8,17,3.5zM15.9,12.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,12.9,15.9,12.6zM15.9,10.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,10.9,15.9,10.6zM15.9,8.6c0-0.3,0.2-0.5,0.5-0.5S17,8.2,17,8.6c0,0.3-0.2,0.5-0.5,0.5S15.9,8.9,15.9,8.6zM15.9,6.6c0-0.3,0.2-0.5,0.5-0.5S17,6.2,17,6.6s-0.2,0.5-0.5,0.5S15.9,6.9,15.9,6.6zM15.9,4.6c0-0.3,0.2-0.5,0.5-0.5S17,4.2,17,4.6c0,0.3-0.2,0.5-0.5,0.5S15.9,4.9,15.9,4.6zM18,15.5v2.9c0,0.3-0.2,0.5-0.5,0.5h-0.9c-0.3,0-0.5-0.2-0.5-0.5v-2.9c0-0.3,0.2-0.5,0.5-0.5h0.9C17.8,15,18,15.2,18,15.5zM10,27.5c0,0.3-0.2,0.5-0.5,0.5S9,27.8,9,27.5C9,27.2,9.2,27,9.5,27S10,27.2,10,27.5zM15,24.5c0-0.8-0.7-1.5-1.5-1.5h-2c-0.3,0-0.5,0.2-0.5,0.5v4c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V26h0.7l1.3,1.8c0.1,0.1,0.2,0.2,0.4,0.2c0.1,0,0.2,0,0.3-0.1c0.2-0.2,0.3-0.5,0.1-0.7l-1-1.3C14.6,25.7,15,25.2,15,24.5zM13.5,25H12v-1h1.5c0.3,0,0.5,0.2,0.5,0.5S13.8,25,13.5,25zM25,24.5c0-0.8-0.7-1.5-1.5-1.5h-2c-0.3,0-0.5,0.2-0.5,0.5v4c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V26h0.7l1.3,1.8c0.1,0.1,0.2,0.2,0.4,0.2c0.1,0,0.2,0,0.3-0.1c0.2-0.2,0.3-0.5,0.1-0.7l-1-1.3C24.6,25.7,25,25.2,25,24.5zM23.5,25H22v-1h1.5c0.3,0,0.5,0.2,0.5,0.5S23.8,25,23.5,25zM18,23c-1.1,0-2,0.9-2,2v2.5c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V26h2v1.5c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V25C20,23.9,19.1,23,18,23zM17,25c0-0.6,0.4-1,1-1s1,0.4,1,1H17z"
    (:icon/rar-hover) "M32,27.5c0,0.3-0.2,0.5-0.5,0.5S31,27.8,31,27.5l0-18.3c0-0.3-0.1-0.7-0.4-0.9l-5.9-5.9C24.5,2.1,24.1,2,23.8,2L4.3,2C4.1,2,4,2.1,4,2.3l0,30.4C4,32.9,4.1,33,4.3,33h19.2c0.3,0,0.5,0.2,0.5,0.5c0,0.3-0.2,0.5-0.5,0.5H4.3C3.6,34,3,33.4,3,32.7L3,2.3C3,1.6,3.6,1,4.3,1l19.5,0c0.6,0,1.2,0.2,1.6,0.7l5.9,5.9C31.7,8,32,8.6,32,9.2L32,27.5zM24.1,10l4.9,0c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9C23,9.5,23.5,10,24.1,10zM17.5,13c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,13,17.5,13zM17.5,11c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,11,17.5,11zM17.5,9C17.2,9,17,9.2,17,9.5c0,0.3,0.2,0.5,0.5,0.5S18,9.8,18,9.5C18,9.2,17.8,9,17.5,9zM17.5,7C17.2,7,17,7.2,17,7.5s0.2,0.5,0.5,0.5S18,7.8,18,7.5S17.8,7,17.5,7zM17.5,5C17.2,5,17,5.2,17,5.5c0,0.3,0.2,0.5,0.5,0.5S18,5.8,18,5.5C18,5.2,17.8,5,17.5,5zM17.5,3C17.2,3,17,3.2,17,3.5s0.2,0.5,0.5,0.5S18,3.8,18,3.5S17.8,3,17.5,3zM16.5,13.1c0.3,0,0.5-0.2,0.5-0.5S16.8,12,16.5,12s-0.5,0.2-0.5,0.5S16.2,13.1,16.5,13.1zM16.5,11.1c0.3,0,0.5-0.2,0.5-0.5S16.8,10,16.5,10s-0.5,0.2-0.5,0.5S16.2,11.1,16.5,11.1zM16.5,9.1c0.3,0,0.5-0.2,0.5-0.5C17,8.2,16.8,8,16.5,8s-0.5,0.2-0.5,0.5C15.9,8.9,16.2,9.1,16.5,9.1zM16.5,7.1c0.3,0,0.5-0.2,0.5-0.5S16.8,6,16.5,6s-0.5,0.2-0.5,0.5S16.2,7.1,16.5,7.1zM16.5,4c-0.3,0-0.5,0.2-0.5,0.5c0,0.3,0.2,0.5,0.5,0.5S17,4.9,17,4.6C17,4.2,16.8,4,16.5,4zM17.5,15h-0.9c-0.3,0-0.5,0.2-0.5,0.5v2.9c0,0.3,0.2,0.5,0.5,0.5h0.9c0.3,0,0.5-0.2,0.5-0.5v-2.9C18,15.2,17.8,15,17.5,15zM9,27.5C9,27.8,9.2,28,9.5,28s0.5-0.2,0.5-0.5c0-0.3-0.2-0.5-0.5-0.5S9,27.2,9,27.5zM13.9,25.9l1,1.3c0.2,0.2,0.1,0.5-0.1,0.7C14.7,28,14.6,28,14.5,28c-0.2,0-0.3-0.1-0.4-0.2L12.7,26H12v1.5c0,0.3-0.2,0.5-0.5,0.5S11,27.8,11,27.5v-4c0-0.3,0.2-0.5,0.5-0.5h2c0.8,0,1.5,0.7,1.5,1.5C15,25.2,14.6,25.7,13.9,25.9zM14,24.5c0-0.3-0.2-0.5-0.5-0.5H12v1h1.5C13.8,25,14,24.8,14,24.5zM21.5,23h2c0.8,0,1.5,0.7,1.5,1.5c0,0.7-0.4,1.2-1.1,1.4l1,1.3c0.2,0.2,0.1,0.5-0.1,0.7C24.7,28,24.6,28,24.5,28c-0.2,0-0.3-0.1-0.4-0.2L22.7,26H22v1.5c0,0.3-0.2,0.5-0.5,0.5S21,27.8,21,27.5v-4C21,23.2,21.2,23,21.5,23zM23.5,24H22v1h1.5c0.3,0,0.5-0.2,0.5-0.5S23.8,24,23.5,24zM19,27.5V26h-2v1.5c0,0.3-0.2,0.5-0.5,0.5S16,27.8,16,27.5V25c0-1.1,0.9-2,2-2s2,0.9,2,2v2.5c0,0.3-0.2,0.5-0.5,0.5S19,27.8,19,27.5zM19,25c0-0.6-0.4-1-1-1s-1,0.4-1,1H19zM30.7,29.6L28,32.3v-6.8c0-0.3-0.2-0.5-0.5-0.5S27,25.2,27,25.5v6.8l-2.7-2.7c-0.2-0.2-0.5-0.2-0.7,0s-0.2,0.5,0,0.7l3.5,3.5c0,0,0.1,0.1,0.2,0.1c0.1,0,0.1,0,0.2,0s0.1,0,0.2,0c0.1,0,0.1-0.1,0.2-0.1l3.5-3.5c0.2-0.2,0.2-0.5,0-0.7S30.9,29.4,30.7,29.6z"
    (:icon/refresh) "M28,16C28,22.623 22.623,28 16,28C13.974,28 12.065,27.497 10.391,26.609L13.424,23.576C14.233,23.851 15.099,24 16,24C20.415,24 24,20.415 24,16L20,16L26,10L32,16L28,16ZM4,16C4,9.377 9.377,4 16,4C18.026,4 19.935,4.503 21.609,5.391L18.576,8.424C17.767,8.149 16.901,8 16,8C11.585,8 8,11.585 8,16L12,16L6,22L0,16L4,16Z"
    (:icon/server) "M33.5,16.5c0-0.1-0.1-0.2-0.2-0.3c-0.1-0.1-0.3-0.1-0.4,0c-2.6,0.7-5.1-0.1-7-2c-0.2-0.2-0.5-0.2-0.7,0c-1.9,1.9-4.4,2.7-7,2c-0.1,0-0.3,0-0.4,0c-0.1,0.1-0.2,0.2-0.2,0.3c-0.3,1.3-0.5,2.5-0.5,3.8c0,6,3.4,11.2,8.3,12.7c0,0,0.1,0,0.1,0s0.1,0,0.1,0c4.9-1.5,8.3-6.7,8.3-12.7C34,19,33.8,17.7,33.5,16.5zM25.5,32c-4.4-1.4-7.5-6.2-7.5-11.7c0-1,0.1-2.1,0.3-3.1c2.6,0.5,5.1-0.2,7.1-2c2,1.8,4.5,2.6,7.1,2c0.2,1,0.3,2.1,0.3,3.1C33,25.8,29.9,30.5,25.5,32zM30.1,20.4c0.2,0.2,0.2,0.5,0,0.7l-5.5,5.5c-0.1,0.1-0.2,0.1-0.4,0.1s-0.3,0-0.4-0.1l-2.8-2.8c-0.2-0.2-0.2-0.5,0-0.7s0.5-0.2,0.7,0l2.4,2.4l5.1-5.1C29.6,20.2,29.9,20.2,30.1,20.4zM5.5,5C4.7,5,4,5.7,4,6.5S4.7,8,5.5,8S7,7.3,7,6.5S6.3,5,5.5,5zM5.5,7C5.2,7,5,6.8,5,6.5S5.2,6,5.5,6S6,6.2,6,6.5S5.8,7,5.5,7zM9.5,5C8.7,5,8,5.7,8,6.5S8.7,8,9.5,8S11,7.3,11,6.5S10.3,5,9.5,5zM9.5,7C9.2,7,9,6.8,9,6.5S9.2,6,9.5,6S10,6.2,10,6.5S9.8,7,9.5,7zM24.5,5h-5C18.7,5,18,5.7,18,6.5S18.7,8,19.5,8h5C25.3,8,26,7.3,26,6.5S25.3,5,24.5,5zM24.5,7h-5C19.2,7,19,6.8,19,6.5S19.2,6,19.5,6h5C24.8,6,25,6.2,25,6.5S24.8,7,24.5,7zM4,16.5C4,17.3,4.7,18,5.5,18S7,17.3,7,16.5S6.3,15,5.5,15S4,15.7,4,16.5zM6,16.5C6,16.8,5.8,17,5.5,17S5,16.8,5,16.5S5.2,16,5.5,16S6,16.2,6,16.5zM8,16.5C8,17.3,8.7,18,9.5,18s1.5-0.7,1.5-1.5S10.3,15,9.5,15S8,15.7,8,16.5zM10,16.5c0,0.3-0.2,0.5-0.5,0.5S9,16.8,9,16.5S9.2,16,9.5,16S10,16.2,10,16.5zM18.5,31H3c-0.6,0-1-0.4-1-1v-7c0-0.6,0.4-1,1-1h11.5H15c0.3,0,0.5-0.2,0.5-0.5S15.3,21,15,21h-0.5H3c-0.6,0-1-0.4-1-1v-7c0-0.6,0.4-1,1-1h24c0.6,0,1,0.4,1,1v0.5c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V13c0-0.6-0.3-1.1-0.7-1.5c0.4-0.4,0.7-0.9,0.7-1.5V3c0-1.1-0.9-2-2-2H3C1.9,1,1,1.9,1,3v7c0,0.6,0.3,1.1,0.7,1.5C1.3,11.9,1,12.4,1,13v7c0,0.6,0.3,1.1,0.7,1.5C1.3,21.9,1,22.4,1,23v7c0,1.1,0.9,2,2,2h1c0,0.6,0.4,1,1,1h3c0.6,0,1-0.4,1-1h9.5c0.3,0,0.5-0.2,0.5-0.5S18.8,31,18.5,31zM2,10V3c0-0.6,0.4-1,1-1h24c0.6,0,1,0.4,1,1v7c0,0.6-0.4,1-1,1H3C2.4,11,2,10.6,2,10zM4,26.5C4,27.3,4.7,28,5.5,28S7,27.3,7,26.5S6.3,25,5.5,25S4,25.7,4,26.5zM6,26.5C6,26.8,5.8,27,5.5,27S5,26.8,5,26.5S5.2,26,5.5,26S6,26.2,6,26.5zM8,26.5C8,27.3,8.7,28,9.5,28s1.5-0.7,1.5-1.5S10.3,25,9.5,25S8,25.7,8,26.5zM10,26.5c0,0.3-0.2,0.5-0.5,0.5S9,26.8,9,26.5S9.2,26,9.5,26S10,26.2,10,26.5z"
    (:icon/share) "M30,25c-1.8,0-3.3,0.9-4.2,2.3l-15.1-7.6c0.2-0.6,0.3-1.1,0.3-1.8s-0.1-1.2-0.3-1.8l15.1-7.6c0.9,1.4,2.4,2.3,4.2,2.3c2.8,0,5-2.2,5-5s-2.2-5-5-5s-5,2.2-5,5c0,0.6,0.1,1.2,0.3,1.8l-15.1,7.6C9.3,13.9,7.8,13,6,13c-2.8,0-5,2.2-5,5s2.2,5,5,5c1.8,0,3.3-0.9,4.2-2.3l15.1,7.6C25.1,28.8,25,29.4,25,30c0,2.8,2.2,5,5,5s5-2.2,5-5S32.8,25,30,25zM30,2c2.2,0,4,1.8,4,4s-1.8,4-4,4c-1.5,0-2.9-0.9-3.5-2.2c0,0,0,0,0,0c0,0,0,0,0-0.1C26.2,7.2,26,6.6,26,6C26,3.8,27.8,2,30,2zM6,22c-2.2,0-4-1.8-4-4s1.8-4,4-4c1.5,0,2.9,0.9,3.5,2.2c0,0,0,0,0,0c0,0,0,0,0,0C9.8,16.8,10,17.4,10,18c0,0.6-0.2,1.2-0.4,1.7c0,0,0,0,0,0.1c0,0,0,0,0,0C8.9,21.1,7.5,22,6,22zM30,34c-2.2,0-4-1.8-4-4c0-0.6,0.2-1.2,0.4-1.7c0,0,0,0,0,0c0,0,0,0,0,0c0.7-1.3,2-2.2,3.5-2.2c2.2,0,4,1.8,4,4S32.2,34,30,34z"
    (:icon/slack) "M15,16.6l1.5,4.4l4.5-1.5l-1.5-4.4L15,16.6zM17.1,19.7l-0.8-2.5l2.6-0.9l0.8,2.5L17.1,19.7zM27.1,16.5c-0.3,0-0.6,0-0.9,0.1L25,17l-0.8-2.5l1.2-0.4c0.7-0.2,1.3-0.7,1.6-1.4c0.3-0.7,0.4-1.4,0.2-2.1c-0.4-1.1-1.4-1.9-2.6-1.9c-0.3,0-0.6,0-0.9,0.1l-1.3,0.4L22,8c-0.4-1.1-1.4-1.9-2.6-1.9c-0.3,0-0.6,0-0.9,0.1c-0.7,0.2-1.3,0.7-1.6,1.4c-0.3,0.7-0.4,1.4-0.2,2.1l0.4,1.3l-2.6,0.9l-0.4-1.3c-0.4-1.1-1.4-1.9-2.6-1.9c-0.3,0-0.6,0-0.9,0.1C9.9,9.1,9.3,9.6,9,10.3c-0.3,0.7-0.4,1.4-0.2,2.1l0.4,1.3L8,14.1c-0.7,0.2-1.3,0.7-1.6,1.4c-0.3,0.7-0.4,1.4-0.1,2.1c0.4,1.1,1.4,1.8,2.5,1.9c0.1,0,0.1,0,0.2,0c0.3,0,0.5-0.1,0.8-0.1l1.3-0.4l0.8,2.5l-1.2,0.4c-0.7,0.2-1.3,0.7-1.6,1.4c-0.3,0.7-0.4,1.4-0.1,2.1c0.4,1.1,1.4,1.8,2.5,1.9c0.1,0,0.1,0,0.2,0c0.3,0,0.5-0.1,0.8-0.1l1.3-0.4l0.4,1.3c0.4,1.1,1.4,1.8,2.5,1.9c0.1,0,0.1,0,0.2,0c0.3,0,0.5-0.1,0.8-0.1c0.7-0.2,1.3-0.7,1.6-1.4c0.3-0.7,0.4-1.4,0.2-2.1l-0.4-1.3l2.6-0.9l0.4,1.3c0.4,1.1,1.4,1.8,2.5,1.9c0.1,0,0.1,0,0.2,0c0.3,0,0.5-0.1,0.8-0.1c0.7-0.2,1.3-0.7,1.6-1.4c0.3-0.7,0.4-1.4,0.2-2.1l-0.4-1.3l1.2-0.4c0.7-0.2,1.3-0.7,1.6-1.4c0.3-0.7,0.4-1.4,0.2-2.1C29.4,17.2,28.3,16.5,27.1,16.5zM27.7,20.9l-2.2,0.7l0.8,2.3c0.3,0.9-0.2,1.9-1.1,2.2c-0.2,0-0.3,0.1-0.5,0.1c0,0-0.1,0-0.1,0c-0.7,0-1.4-0.5-1.6-1.2l-0.8-2.3l-4.5,1.5l0.8,2.3c0.3,0.9-0.2,1.9-1.1,2.2c-0.2,0-0.3,0.1-0.5,0.1c0,0-0.1,0-0.1,0c-0.7,0-1.4-0.5-1.6-1.2l-0.8-2.3L12,26.1c-0.2,0-0.3,0.1-0.5,0.1c0,0-0.1,0-0.1,0c-0.7,0-1.4-0.5-1.6-1.2c-0.3-0.9,0.2-1.9,1.1-2.2l2.2-0.7l-1.5-4.4l-2.2,0.7c-0.2,0-0.3,0.1-0.5,0.1c0,0-0.1,0-0.1,0c-0.7,0-1.4-0.5-1.6-1.2c-0.3-0.9,0.2-1.9,1.1-2.2l2.2-0.7L9.8,12c-0.3-0.9,0.2-1.9,1.1-2.2c0.2-0.1,0.4-0.1,0.6-0.1c0.7,0,1.4,0.5,1.7,1.2l0.8,2.3l4.5-1.5l-0.8-2.3c-0.3-0.9,0.2-1.9,1.1-2.2c0.2-0.1,0.4-0.1,0.6-0.1c0.7,0,1.4,0.5,1.7,1.2l0.8,2.3L24,9.8c0.2-0.1,0.4-0.1,0.6-0.1c0.7,0,1.4,0.5,1.7,1.2c0.3,0.9-0.2,1.9-1.1,2.2l-2.2,0.7l1.5,4.4l2.2-0.7c0.2-0.1,0.4-0.1,0.6-0.1c0.7,0,1.4,0.5,1.7,1.2C29.1,19.6,28.6,20.6,27.7,20.9zM33.6,13.3C31,4.7,27.6,1,21.3,1c-2.3,0-4.9,0.5-8,1.4C1.6,5.9-1.1,11,2.4,22.7C5,31.3,8.4,35,14.7,35c2.3,0,4.9-0.5,8-1.4C34.4,30.1,37.1,25,33.6,13.3zM22.4,32.6c-3.1,0.9-5.6,1.4-7.7,1.4c-5.6,0-8.8-3.3-11.3-11.6C1.6,16.6,1.5,12.8,3.1,10c1.5-2.8,4.8-4.8,10.6-6.6C16.7,2.5,19.2,2,21.3,2c5.6,0,8.8,3.3,11.3,11.6c1.7,5.8,1.8,9.6,0.3,12.4C31.4,28.9,28.2,30.9,22.4,32.6z"
    (:icon/star-filled) "M31.2,15l-4.9,6.3c-0.3,0.4-0.5,0.9-0.5,1.4l0.2,7.9c0,0.2-0.2,0.3-0.4,0.3l-7.5-2.7c-0.2-0.1-0.5-0.1-0.8-0.1s-0.5,0-0.8,0.1l-7.5,2.7c-0.2,0.1-0.4-0.1-0.4-0.3l0.2-7.9c0-0.5-0.2-1-0.5-1.4L3.8,15c-0.1-0.2,0-0.4,0.1-0.5l7.6-2.3c0.5-0.2,0.9-0.5,1.2-0.9l4.5-6.6c0.1-0.2,0.4-0.2,0.5,0l4.5,6.6c0.3,0.4,0.7,0.7,1.2,0.9l7.6,2.3C31.3,14.6,31.3,14.8,31.2,15zM28,22.5c0,0-0.1,0.1-0.1,0.2l0.3,9.5c0,0.4-0.2,0.8-0.5,1c-0.2,0.2-0.5,0.2-0.7,0.2c-0.1,0-0.3,0-0.4-0.1l-8.9-3.2c-0.1,0-0.1,0-0.2,0l-8.9,3.2c-0.4,0.1-0.8,0.1-1.2-0.2c-0.3-0.2-0.5-0.6-0.5-1l0.3-9.5c0-0.1,0-0.1-0.1-0.2L1.3,15c-0.3-0.3-0.3-0.8-0.2-1.2c0.1-0.4,0.4-0.7,0.8-0.8l9.1-2.7c0.1,0,0.1-0.1,0.1-0.1l5.3-7.8c0.5-0.7,1.6-0.7,2.1,0l5.3,7.8c0,0,0.1,0.1,0.1,0.1l9.1,2.7c0.4,0.1,0.7,0.4,0.8,0.8c0.1,0.4,0.1,0.8-0.2,1.2L28,22.5zM32.9,14.4c0.1-0.1,0.1-0.2,0-0.2c0,0-0.1-0.1-0.2-0.2l-9.1-2.7c-0.3-0.1-0.5-0.3-0.7-0.5L17.7,3c-0.1-0.2-0.3-0.2-0.4,0l-5.3,7.8c-0.2,0.2-0.4,0.4-0.7,0.5L2.2,14C2.1,14,2,14.1,2,14.1c0,0,0,0.1,0,0.2l5.8,7.5c0.2,0.2,0.3,0.5,0.3,0.8l-0.3,9.5c0,0.1,0.1,0.2,0.1,0.2c0,0,0.1,0.1,0.2,0l8.9-3.2c0.1,0,0.3-0.1,0.4-0.1c0.1,0,0.3,0,0.4,0.1l8.9,3.2c0.1,0,0.2,0,0.2,0c0,0,0.1-0.1,0.1-0.2l-0.3-9.5c0-0.3,0.1-0.6,0.3-0.8L32.9,14.4z"
    (:icon/star-outline) "M26.9,33.4c-0.1,0-0.3,0-0.4-0.1l-8.9-3.2c-0.1,0-0.1,0-0.2,0l-8.9,3.2c-0.4,0.1-0.8,0.1-1.2-0.2c-0.3-0.2-0.5-0.6-0.5-1l0.3-9.5c0-0.1,0-0.1-0.1-0.2L1.3,15c-0.3-0.3-0.3-0.8-0.2-1.2c0.1-0.4,0.4-0.7,0.8-0.8l9.1-2.7c0.1,0,0.1-0.1,0.1-0.1l5.3-7.8c0.5-0.7,1.6-0.7,2.1,0l5.3,7.8c0,0,0.1,0.1,0.1,0.1l9.1,2.7c0.4,0.1,0.7,0.4,0.8,0.8c0.1,0.4,0.1,0.8-0.2,1.2L28,22.5c0,0-0.1,0.1-0.1,0.2l0.3,9.5c0,0.4-0.2,0.8-0.5,1C27.4,33.3,27.2,33.4,26.9,33.4zM17.5,29.1c0.1,0,0.3,0,0.4,0.1l8.9,3.2c0.1,0,0.2,0,0.2,0c0,0,0.1-0.1,0.1-0.2l-0.3-9.5c0-0.3,0.1-0.6,0.3-0.8l5.8-7.5c0.1-0.1,0.1-0.2,0-0.2c0,0-0.1-0.1-0.2-0.2l-9.1-2.7c-0.3-0.1-0.5-0.3-0.7-0.5L17.7,3l0,0c-0.1-0.2-0.3-0.2-0.4,0l-5.3,7.8c-0.2,0.2-0.4,0.4-0.7,0.5L2.2,14C2.1,14,2,14.1,2,14.1c0,0,0,0.1,0,0.2l5.8,7.5c0.2,0.2,0.3,0.5,0.3,0.8l-0.3,9.5c0,0.1,0.1,0.2,0.1,0.2c0,0,0.1,0.1,0.2,0l8.9-3.2C17.2,29.1,17.4,29.1,17.5,29.1z"
    (:icon/triangle-error :icon/triangle-warning) "M33.6,27.4L20.1,3.9c-0.6-1-1.6-1.5-2.6-1.5s-2,0.5-2.6,1.5L1.4,27.4C0.2,29.4,1.7,32,4.1,32h26.8C33.3,32,34.8,29.4,33.6,27.4zM32.7,30c-0.4,0.7-1.1,1.1-1.8,1.1H4.1c-0.8,0-1.4-0.4-1.8-1.1c-0.4-0.7-0.4-1.4,0-2.1L15.8,4.4c0.4-0.6,1-1,1.7-1s1.3,0.4,1.7,1l13.5,23.4C33.1,28.5,33.1,29.3,32.7,30zM18.1,25.5c0,0.4-0.3,0.7-0.7,0.7s-0.7-0.3-0.7-0.7c0-0.4,0.3-0.7,0.7-0.7S18.1,25.1,18.1,25.5zM17,22.6v-9.1c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5v9.1c0,0.3-0.2,0.5-0.5,0.5S17,22.9,17,22.6z"
    (:icon/triangle-sad) "M33.6,27.4L20.1,3.9c-0.6-1-1.6-1.5-2.6-1.5s-2,0.5-2.6,1.5L1.4,27.4C0.2,29.4,1.7,32,4.1,32h26.8C33.3,32,34.8,29.4,33.6,27.4zM32.7,30c-0.4,0.7-1.1,1.1-1.8,1.1H4.1c-0.8,0-1.4-0.4-1.8-1.1c-0.4-0.7-0.4-1.4,0-2.1L15.8,4.4c0.4-0.6,1-1,1.7-1s1.3,0.4,1.7,1l13.5,23.4C33.1,28.5,33.1,29.3,32.7,30zM24,19.6c-0.2,0.8-1.1,1.4-2,1.4s-1.7-0.6-2-1.4c-0.1-0.3,0.1-0.5,0.3-0.6c0.3-0.1,0.5,0.1,0.6,0.3c0.1,0.4,0.5,0.6,1,0.6s0.9-0.3,1-0.6c0.1-0.3,0.4-0.4,0.6-0.3C23.9,19.1,24.1,19.4,24,19.6zM15,19.6c-0.2,0.8-1.1,1.4-2,1.4s-1.7-0.6-2-1.4c-0.1-0.3,0.1-0.5,0.3-0.6c0.3-0.1,0.5,0.1,0.6,0.3c0.1,0.4,0.5,0.6,1,0.6s0.9-0.3,1-0.6c0.1-0.3,0.4-0.4,0.6-0.3C14.9,19.1,15.1,19.4,15,19.6zM20,25.3c0.1,0.3,0,0.5-0.3,0.6c-0.1,0-0.1,0-0.2,0c-0.2,0-0.4-0.1-0.5-0.3c-0.1-0.3-0.7-0.7-1.5-0.7s-1.4,0.4-1.5,0.7c-0.1,0.3-0.4,0.4-0.6,0.3c-0.3-0.1-0.4-0.4-0.3-0.6c0.3-0.8,1.3-1.3,2.5-1.3S19.7,24.5,20,25.3z"
    (:icon/twitter) "M33.1,7.3C33.1,7.3,33.1,7.3,33.1,7.3c0,0-0.1,0-0.1,0c-0.1,0-0.2,0-0.3,0.1c0,0,0,0-0.1,0C32.9,7,33,6.5,33.2,6.1c0.1-0.4,0-0.8-0.3-1.1c-0.2-0.1-0.4-0.2-0.6-0.2c-0.2,0-0.4,0-0.5,0.1c-1,0.6-2.1,1-3.2,1.3c-1.3-1.2-3.1-1.9-5-1.9c-4.1,0-7.4,3.3-7.4,7.4c0,0.1,0,0.2,0,0.3C11.9,11.5,7.8,9.3,5,5.8C4.8,5.6,4.6,5.5,4.3,5.5c0,0-0.1,0-0.1,0C3.8,5.5,3.6,5.7,3.4,6c-0.7,1.1-1,2.4-1,3.7c0,1.2,0.3,2.4,0.9,3.5c-0.1,0-0.3,0.1-0.4,0.1c-0.3,0.2-0.5,0.5-0.5,0.8l0,0.1c0,2.2,1,4.2,2.6,5.6c0,0-0.1,0.1-0.1,0.1c-0.2,0.3-0.3,0.6-0.2,1c0.7,2.1,2.3,3.8,4.3,4.6c-1.6,0.8-3.4,1.2-5.3,1.2c-0.5,0-0.9,0-1.4-0.1c0,0-0.1,0-0.1,0c-0.4,0-0.8,0.3-0.9,0.7c-0.2,0.4,0,0.9,0.4,1.2c3.1,2,6.6,3,10.3,3c7.2,0,11.7-3.4,14.2-6.2c3.1-3.5,4.9-8.2,4.9-12.9c0-0.1,0-0.2,0-0.3c1.1-0.9,2.1-2,3-3.2c0.1-0.2,0.2-0.4,0.2-0.6C34.1,7.7,33.7,7.3,33.1,7.3zM29.9,11.6c0,0.3,0,0.5,0,0.8c0,8.4-6.4,18.1-18.1,18.1c-3.6,0-6.9-1.1-9.7-2.9c0.5,0.1,1,0.1,1.5,0.1c3,0,5.7-1,7.9-2.7c-2.8-0.1-5.1-1.9-5.9-4.4c0.4,0.1,0.8,0.1,1.2,0.1c0.6,0,1.1-0.1,1.7-0.2c-2.9-0.6-5.1-3.2-5.1-6.2c0,0,0-0.1,0-0.1c0.9,0.5,1.8,0.8,2.9,0.8c-1.7-1.1-2.8-3.1-2.8-5.3c0-1.2,0.3-2.3,0.9-3.2c3.1,3.8,7.8,6.4,13.1,6.6c-0.1-0.5-0.2-1-0.2-1.5c0-3.5,2.8-6.4,6.4-6.4c1.8,0,3.5,0.8,4.6,2c1.4-0.3,2.8-0.8,4-1.5c-0.5,1.5-1.5,2.7-2.8,3.5c1.3-0.2,2.5-0.5,3.7-1C32.2,9.6,31.2,10.7,29.9,11.6z"
    (:icon/upload) "M34,25v8.5c0,0.3-0.2,0.5-0.5,0.5h-32C1.2,34,1,33.8,1,33.5V25c0-0.3,0.2-0.5,0.5-0.5S2,24.7,2,25v8h31v-8c0-0.3,0.2-0.5,0.5-0.5S34,24.7,34,25zM8,12.3l9-9V28c0,0.3,0.2,0.5,0.5,0.5S18,28.3,18,28V3.2l9,9c0.1,0.1,0.2,0.1,0.4,0.1s0.3,0,0.4-0.1c0.2-0.2,0.2-0.5,0-0.7l-9.9-9.9c0,0-0.1-0.1-0.2-0.1c-0.1-0.1-0.3-0.1-0.4,0c-0.1,0-0.1,0.1-0.2,0.1l-9.9,9.9c-0.2,0.2-0.2,0.5,0,0.7S7.8,12.4,8,12.3z"
    (:icon/vk) "M30.6,15.9l0.4-0.5c0.9-1.1,1.7-2.3,2.4-3.6c0.2-0.4,0.4-0.9,0.6-1.5c0.2-0.7-0.1-1.2-0.8-1.4c-0.3-0.1-0.6-0.1-1-0.1c0,0,0,0,0,0c-0.9,0-1.7,0-2.6,0c-0.9,0-1.7,0-2.6,0c-0.9,0-1.3,0.2-1.7,1.1l0,0.1c-0.7,1.7-1.6,3.4-2.7,5.1c-0.5,0.7-0.9,1.2-1.4,1.6c-0.1,0.1-0.2,0.1-0.2,0.1c0,0,0,0-0.1-0.1c-0.1-0.2-0.2-0.4-0.2-0.6c0-0.8,0-1.5,0-2.3l0-1.8c0-0.2,0-0.4,0-0.6c0-0.5,0-1,0-1.5c-0.1-1.1-0.5-1.5-1.5-1.8C19.1,8.1,18.9,8,18.7,8c-1.9-0.2-3.6-0.2-5.2,0.1c-0.6,0.1-1.1,0.4-1.5,0.8c-0.1,0.1-0.2,0.3-0.2,0.4l-0.4,0.6l0.7,0.3c0.1,0,0.2,0.1,0.3,0.1c0.6,0.1,0.9,0.4,1,0.8c0.1,0.4,0.2,0.7,0.2,1.1c0.1,1.1,0.1,2.2-0.1,3.4c-0.1,0.4-0.1,0.9-0.4,1.2c-0.1,0-0.2,0-0.5-0.2c-0.6-0.4-1-1-1.5-1.9c-0.8-1.6-1.6-3.2-2.4-4.9c-0.4-0.8-1-1.2-1.9-1.2L6,8.7c-1.1,0-2.1,0-3.2,0c-0.3,0-0.5,0-0.7,0.1C1.5,8.9,1.3,9.1,1.2,9.3c-0.1,0.2-0.2,0.5-0.1,1c0.1,0.2,0.2,0.5,0.3,0.7c2,4.5,4.2,8.2,6.7,11.3c1.2,1.5,2.8,2.8,4.8,3.8c2,1,4.1,1,6.4,0.9c0.8,0,1.4-0.6,1.4-1.5l0-0.4c0-0.3,0-0.6,0.1-0.9c0.1-0.5,0.3-0.9,0.6-1.2c0.2-0.2,0.2-0.2,0.5-0.1c0.1,0,0.2,0.1,0.3,0.2c0.3,0.3,0.6,0.6,0.9,0.9c0.2,0.2,0.5,0.5,0.7,0.7c0.5,0.5,1,1,1.5,1.5c0.6,0.6,1.5,0.9,2.3,0.9c1.3,0,2.5,0,3.8-0.1l0.6,0c0.4,0,0.7-0.1,1-0.1c0.7-0.2,1.1-0.8,1-1.4c-0.1-0.4-0.1-0.8-0.4-1.2c-0.5-0.7-1.1-1.5-1.8-2.3c-0.5-0.5-1-1.1-1.6-1.6c-0.3-0.3-0.7-0.7-1-1c-0.5-0.5-0.5-0.8-0.1-1.3C29.5,17.3,30,16.6,30.6,15.9zM28.4,20.1c0.3,0.4,0.7,0.7,1,1c0.5,0.5,1,1,1.5,1.5c0.6,0.7,1.2,1.5,1.7,2.2c0.1,0.2,0.2,0.6,0.2,0.8c0,0.2-0.2,0.3-0.3,0.3C32.4,26,32.2,26,31.9,26l-0.6,0c-1.3,0-2.5,0.1-3.8,0.1c-0.6,0-1.2-0.2-1.7-0.7c-0.5-0.4-1-0.9-1.4-1.4c-0.2-0.2-0.5-0.5-0.7-0.7c-0.3-0.3-0.6-0.6-1-0.9c-0.2-0.2-0.3-0.3-0.5-0.3c-0.2-0.1-0.5-0.2-0.7-0.2c-0.3,0-0.6,0.1-0.9,0.4c-0.5,0.4-0.8,1-0.9,1.8c-0.1,0.3-0.1,0.7-0.1,1l0,0.4c0,0.5-0.3,0.5-0.5,0.6c-2.3,0.1-4.1,0.1-5.9-0.8c-1.9-1-3.4-2.2-4.5-3.5c-2.4-3-4.6-6.6-6.6-11.1C2.2,10.4,2.1,10.2,2,10c0-0.1,0-0.2,0-0.2c0,0,0.1-0.1,0.2-0.1c0.2,0,0.4,0,0.6,0c1.1,0,2.1,0,3.2,0l0.9,0c0,0,0,0,0,0c0.5,0,0.7,0.2,1,0.7c0.8,1.6,1.6,3.3,2.4,4.9c0.5,0.9,1.1,1.7,1.7,2.2c0.2,0.1,0.7,0.6,1.4,0.3c0.2-0.1,0.4-0.2,0.6-0.4c0.3-0.5,0.4-1.1,0.5-1.6c0.2-1.3,0.2-2.5,0.1-3.7c0-0.4-0.1-0.9-0.2-1.2c-0.2-0.7-0.6-1.2-1.4-1.5c0.2-0.1,0.4-0.2,0.7-0.3c1.5-0.2,3.1-0.3,4.9-0.1c0.1,0,0.3,0,0.4,0.1c0.5,0.1,0.6,0.2,0.7,0.9c0.1,0.4,0,0.9,0,1.3c0,0.2,0,0.4,0,0.7l0,1.8c0,0.8,0,1.5,0,2.3c0,0.5,0.2,0.9,0.4,1.1c0.2,0.4,0.6,0.5,0.8,0.6c0.2,0,0.6,0,1-0.3c0.6-0.5,1-1,1.6-1.8c1.1-1.7,2.1-3.5,2.8-5.3l0.1-0.1c0.2-0.5,0.2-0.5,0.7-0.5c0.9,0,1.7,0,2.6,0c0.9,0,1.7,0,2.6,0c0.2,0,0.5,0,0.7,0.1C33,9.9,33,9.9,33,10c-0.1,0.5-0.3,1-0.5,1.3c-0.6,1.2-1.5,2.4-2.3,3.5l-0.4,0.6c-0.5,0.7-1.1,1.4-1.5,2.1C27.6,18.4,27.6,19.3,28.4,20.1z"
    (:icon/zip) "M32,9.2c0-0.6-0.2-1.2-0.7-1.6l-5.9-5.9C25,1.2,24.4,1,23.8,1L4.3,1C3.6,1,3,1.6,3,2.3l0,30.4C3,33.4,3.6,34,4.3,34l26.4,0c0.7,0,1.3-0.6,1.3-1.3L32,9.2zM30.7,33L4.3,33C4.1,33,4,32.9,4,32.7L4,2.3C4,2.1,4.1,2,4.3,2l19.5,0c0.3,0,0.7,0.1,0.9,0.4l5.9,5.9C30.8,8.5,31,8.9,31,9.2l0,23.5C31,32.9,30.9,33,30.7,33zM29.5,9.5c0,0.3-0.2,0.5-0.5,0.5l-4.9,0C23.5,10,23,9.5,23,8.9L23,4c0-0.3,0.2-0.5,0.5-0.5S24,3.7,24,4l0,4.9C24,9,24,9,24.1,9L29,9C29.3,9,29.5,9.2,29.5,9.5zM18,13.5c0,0.3-0.2,0.5-0.5,0.5S17,13.8,17,13.5s0.2-0.5,0.5-0.5S18,13.2,18,13.5zM18,11.5c0,0.3-0.2,0.5-0.5,0.5S17,11.8,17,11.5s0.2-0.5,0.5-0.5S18,11.2,18,11.5zM18,9.5c0,0.3-0.2,0.5-0.5,0.5S17,9.8,17,9.5C17,9.2,17.2,9,17.5,9S18,9.2,18,9.5zM18,7.5c0,0.3-0.2,0.5-0.5,0.5S17,7.8,17,7.5S17.2,7,17.5,7S18,7.2,18,7.5zM18,5.5c0,0.3-0.2,0.5-0.5,0.5S17,5.8,17,5.5C17,5.2,17.2,5,17.5,5S18,5.2,18,5.5zM18,3.5c0,0.3-0.2,0.5-0.5,0.5S17,3.8,17,3.5S17.2,3,17.5,3S18,3.2,18,3.5zM15.9,12.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,12.9,15.9,12.6zM15.9,10.6c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5s-0.2,0.5-0.5,0.5S15.9,10.9,15.9,10.6zM15.9,8.6c0-0.3,0.2-0.5,0.5-0.5S17,8.2,17,8.6c0,0.3-0.2,0.5-0.5,0.5S15.9,8.9,15.9,8.6zM15.9,6.6c0-0.3,0.2-0.5,0.5-0.5S17,6.2,17,6.6s-0.2,0.5-0.5,0.5S15.9,6.9,15.9,6.6zM15.9,4.6c0-0.3,0.2-0.5,0.5-0.5S17,4.2,17,4.6c0,0.3-0.2,0.5-0.5,0.5S15.9,4.9,15.9,4.6zM16,27.5c0,0.3-0.2,0.5-0.5,0.5h-3c-0.2,0-0.4-0.1-0.4-0.3s-0.1-0.4,0-0.5l2.4-3.2h-2c-0.3,0-0.5-0.2-0.5-0.5s0.2-0.5,0.5-0.5h3c0.2,0,0.4,0.1,0.4,0.3s0.1,0.4,0,0.5L13.5,27h2C15.8,27,16,27.2,16,27.5zM18,23.5v4c0,0.3-0.2,0.5-0.5,0.5S17,27.8,17,27.5v-4c0-0.3,0.2-0.5,0.5-0.5S18,23.2,18,23.5zM21.5,23h-2c-0.3,0-0.5,0.2-0.5,0.5v4c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5V26h1.5c0.8,0,1.5-0.7,1.5-1.5S22.3,23,21.5,23zM21.5,25H20v-1h1.5c0.3,0,0.5,0.2,0.5,0.5S21.8,25,21.5,25zM11,27.5c0,0.3-0.2,0.5-0.5,0.5S10,27.8,10,27.5c0-0.3,0.2-0.5,0.5-0.5S11,27.2,11,27.5zM18,15.5v2.9c0,0.3-0.2,0.5-0.5,0.5h-0.9c-0.3,0-0.5-0.2-0.5-0.5v-2.9c0-0.3,0.2-0.5,0.5-0.5h0.9C17.8,15,18,15.2,18,15.5z"
    (:icon/zip-hover) "M31.4,29.6c0.2,0.2,0.2,0.5,0,0.7l-3.5,3.5c0,0-0.1,0.1-0.2,0.1c-0.1,0-0.1,0-0.2,0s-0.1,0-0.2,0c-0.1,0-0.1-0.1-0.2-0.1l-3.5-3.5c-0.2-0.2-0.2-0.5,0-0.7s0.5-0.2,0.7,0l2.7,2.7v-6.8c0-0.3,0.2-0.5,0.5-0.5s0.5,0.2,0.5,0.5v6.8l2.7-2.7C30.9,29.4,31.2,29.4,31.4,29.6zM32,9.2c0-0.6-0.2-1.2-0.7-1.6l-5.9-5.9C25,1.2,24.4,1,23.8,1L4.3,1C3.6,1,3,1.6,3,2.3l0,30.4C3,33.4,3.6,34,4.3,34h19.2c0.3,0,0.5-0.2,0.5-0.5c0-0.3-0.2-0.5-0.5-0.5H4.3C4.1,33,4,32.9,4,32.7L4,2.3C4,2.1,4.1,2,4.3,2l19.5,0c0.3,0,0.7,0.1,0.9,0.4l5.9,5.9C30.8,8.5,31,8.9,31,9.2l0,18.3c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5L32,9.2zM29,10c0.3,0,0.5-0.2,0.5-0.5C29.5,9.2,29.3,9,29,9l-4.9,0C24,9,24,9,24,8.9L24,4c0-0.3-0.2-0.5-0.5-0.5S23,3.7,23,4l0,4.9c0,0.6,0.5,1.1,1.1,1.1L29,10zM17.5,13c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,13,17.5,13zM17.5,11c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5S17.8,11,17.5,11zM17.5,9C17.2,9,17,9.2,17,9.5c0,0.3,0.2,0.5,0.5,0.5S18,9.8,18,9.5C18,9.2,17.8,9,17.5,9zM17.5,7C17.2,7,17,7.2,17,7.5s0.2,0.5,0.5,0.5S18,7.8,18,7.5S17.8,7,17.5,7zM17.5,5C17.2,5,17,5.2,17,5.5c0,0.3,0.2,0.5,0.5,0.5S18,5.8,18,5.5C18,5.2,17.8,5,17.5,5zM17.5,3C17.2,3,17,3.2,17,3.5s0.2,0.5,0.5,0.5S18,3.8,18,3.5S17.8,3,17.5,3zM16.5,13.1c0.3,0,0.5-0.2,0.5-0.5S16.8,12,16.5,12s-0.5,0.2-0.5,0.5S16.2,13.1,16.5,13.1zM16.5,11.1c0.3,0,0.5-0.2,0.5-0.5S16.8,10,16.5,10s-0.5,0.2-0.5,0.5S16.2,11.1,16.5,11.1zM16.5,9.1c0.3,0,0.5-0.2,0.5-0.5C17,8.2,16.8,8,16.5,8s-0.5,0.2-0.5,0.5C15.9,8.9,16.2,9.1,16.5,9.1zM16.5,7.1c0.3,0,0.5-0.2,0.5-0.5S16.8,6,16.5,6s-0.5,0.2-0.5,0.5S16.2,7.1,16.5,7.1zM16.5,5.1c0.3,0,0.5-0.2,0.5-0.5C17,4.2,16.8,4,16.5,4s-0.5,0.2-0.5,0.5C15.9,4.9,16.2,5.1,16.5,5.1zM12.1,27.7c0.1,0.2,0.3,0.3,0.4,0.3h3c0.3,0,0.5-0.2,0.5-0.5S15.8,27,15.5,27h-2l2.4-3.2c0.1-0.2,0.1-0.4,0-0.5S15.7,23,15.5,23h-3c-0.3,0-0.5,0.2-0.5,0.5s0.2,0.5,0.5,0.5h2l-2.4,3.2C12,27.4,12,27.6,12.1,27.7zM17,23.5v4c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5v-4c0-0.3-0.2-0.5-0.5-0.5S17,23.2,17,23.5zM21.5,23c0.8,0,1.5,0.7,1.5,1.5S22.3,26,21.5,26H20v1.5c0,0.3-0.2,0.5-0.5,0.5S19,27.8,19,27.5v-4c0-0.3,0.2-0.5,0.5-0.5H21.5zM21.5,24H20v1h1.5c0.3,0,0.5-0.2,0.5-0.5S21.8,24,21.5,24zM10,27.5c0,0.3,0.2,0.5,0.5,0.5s0.5-0.2,0.5-0.5c0-0.3-0.2-0.5-0.5-0.5S10,27.2,10,27.5zM18,15.5c0-0.3-0.2-0.5-0.5-0.5h-0.9c-0.3,0-0.5,0.2-0.5,0.5v2.9c0,0.3,0.2,0.5,0.5,0.5h0.9c0.3,0,0.5-0.2,0.5-0.5V15.5z"))

(defn- icon-svg-path-bounds-raw
  ^Bounds [type]
  (-> (doto (SVGPath.)
        (.setContent (icon-svg-path-data type)))
      (.getLayoutBounds)))

(def ^Bounds icon-svg-path-bounds (fn/memoize icon-svg-path-bounds-raw))

(defn icon
  "An `:svg-path` with content being managed by `:type` key

  Additional keys:
  - `:type` (required) - icon type, see `:icon/*` keywords"
  [{:keys [type] :as props}]
  (-> props
      (dissoc :type)
      (assoc :fx/type fx.svg-path/lifecycle
             :content (icon-svg-path-data type))
      (util/provide-defaults :fill (case type
                                     :icon/circle-check "#65c647"
                                     (:icon/triangle-error :icon/triangle-sad) "#e32f44"
                                     :icon/triangle-warning "#e6b711"
                                     "#9fb0be"))))

(defn prominent-header
  "A prominent header with an optional icon.

  Supports HBox props, plus:
    `:header` - required string, MessagePattern, or cljfx description
    `:icon` - optional icon keyword or cljfx description
    `:localization` - formats text; required for MessagePattern headers
    `:wrap-text` - whether generated header text wraps, defaults to true

  Custom header descriptions retain their own styling and wrapping."
  [{:keys [header icon localization wrap-text]
    :or {localization identity wrap-text true}
    :as props}]
  {:pre [header]}
  (let [header-desc
        (if-not (or (string? header) (localization/message-pattern? header))
          header
          {:fx/type fx.label/lifecycle
           :style-class ["label" "prominent-header-title"]
           :wrap-text wrap-text
           :text (localization header)})

        icon-desc
        (if (keyword? icon)
          {:fx/type editor.fxui/icon :type icon}
          icon)]

    (-> props
        (dissoc :header :icon :localization :wrap-text)
        (assoc :fx/type fx.h-box/lifecycle
               :children (if icon-desc
                           [icon-desc header-desc]
                           [header-desc]))
        (util/provide-defaults :alignment :center-left)
        (add-style-classes "prominent-header"))))

(defn icon-graphic
  "Returns a `:region` in the shape of the specified icon `:type` uniformly
  scaled to a pixel `:size`. You can affect the color of the shaped region by
  setting its background.

  Additional keys:
  - `:type` (required) - icon type, see `:icon/*` keywords
  - `:size` (required) - pixel dimensions to fit the requested icon path into"
  [props]
  (let [type (:type props)
        size (double (:size props))
        bounds (icon-svg-path-bounds type)
        max-dim (max (.getWidth bounds) (.getHeight bounds))
        width (* (.getWidth bounds) (/ size max-dim))
        height (* (.getHeight bounds) (/ size max-dim))]
    (-> props
        (dissoc :size :type)
        (add-style-classes "icon-graphic")
        (assoc :fx/type fx.region/lifecycle
               :min-width width
               :max-width width
               :pref-width width
               :min-height height
               :max-height height
               :pref-height height
               :shape {:fx/type icon
                       :type type}))))

(def ^:private ^{:arglists '([props])} resolve-grid-spacing
  (let [spacing->style-class (coll/pair-map-by identity #(str "ext-grid-spacing-" (name %)) (:spacing ui-docs/enums))]
    (fn resolve-grid-spacing [props]
      (let [spacing (get props :spacing ::not-found)]
        (if (identical? spacing ::not-found)
          props
          (if-let [style-class (spacing->style-class spacing)]
            (-> props
                (dissoc :spacing)
                (add-style-classes style-class))
            (if (number? spacing)
              (-> props
                  (dissoc :spacing)
                  (assoc :hgap spacing :vgap spacing))
              (throw (AssertionError. (str "Invalid spacing: " spacing))))))))))

(def ^:private ^{:arglists '([props])} resolve-spacing
  (let [spacing->style-class (coll/pair-map-by identity #(str "ext-spacing-" (name %)) (:spacing ui-docs/enums))]
    (fn resolve-spacing [props]
      (let [spacing (get props :spacing ::not-found)]
        (if (identical? spacing ::not-found)
          props
          (if-let [style-class (spacing->style-class spacing)]
            (-> props
                (dissoc :spacing)
                (add-style-classes style-class))
            (if (number? spacing)
              props
              (throw (AssertionError. (str "Invalid spacing: " spacing))))))))))

(def ^:private ^{:arglists '([props])} resolve-padding
  (let [padding->style-class (coll/pair-map-by identity #(str "ext-padding-" (name %)) (:padding ui-docs/enums))]
    (fn resolve-padding [props]
      (let [padding (get props :padding ::not-found)]
        (if (identical? padding ::not-found)
          props
          (if-let [style-class (padding->style-class padding)]
            (-> props (dissoc :padding) (add-style-classes style-class))
            props))))))

(defn grid
  "Grid pane

  Supports all :grid-pane props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :padding      additionally supports :none, :small, :medium and :large
    :spacing      either :none, :small, :medium, :large or number"
  [props]
  (-> props
      (assoc :fx/type fx.grid-pane/lifecycle)
      resolve-grid-spacing
      resolve-padding
      resolve-alignment))

(defn horizontal
  "Horizontal Box

  Supports all :h-box props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :padding      additionally supports :none, :small, :medium and :large
    :spacing      either :none, :small, :medium, :large or number"
  [props]
  (-> props
      (assoc :fx/type fx.h-box/lifecycle)
      resolve-spacing
      resolve-padding
      resolve-alignment))

(defn vertical
  "Vertical Box

  Supports all :v-box props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :padding      additionally supports :none, :small, :medium and :large
    :spacing      either :none, :small, :medium, :large or number"
  [props]
  (-> props
      (assoc :fx/type fx.v-box/lifecycle)
      resolve-spacing
      resolve-padding
      resolve-alignment))

(def ^:private ^{:arglists '([props])} resolve-label-color
  (let [color->style-class (fn/make-case-fn (coll/pair-map-by identity #(str "ext-label-color-" (name %)) (:color ui-docs/enums)))]
    (fn resolve-label-color [props]
      (let [color (get props :color ::not-found)]
        (if (identical? color ::not-found)
          props
          (-> props (dissoc :color) (add-style-classes (color->style-class color))))))))

(defn label
  "Unresizable label, intended to be used as a form input label

  Supports all :label props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :color        either :text, :hint, :override, :warning or :error
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string"
  [props]
  (-> props
      (assoc :fx/type fx.label/lifecycle)
      (prepend-style-classes "label" "ext-label")
      (util/provide-defaults
        :alignment :top-left
        :min-width :use-pref-size
        :min-height :use-pref-size
        :max-width Double/MAX_VALUE
        :max-height Double/MAX_VALUE)
      resolve-alignment
      resolve-label-color
      resolve-tooltip))

(defn titled-pane
  "Fake titled pane as a simple vbox with a title label and growing content."
  [{:keys [title content] :as props}]
  (-> props
      (dissoc :title :content)
      (assoc :fx/type vertical
             :children [{:fx/type label
                         :style-class "fake-titled-pane-label"
                         :text title}
                        (assoc content :v-box/vgrow :always)])
      (add-style-classes "fake-titled-pane")))

(defn resolve-input-color [props]
  (let [color (:color props ::not-found)]
    (case color
      ::not-found props
      (:warning :error) (-> props (dissoc :color) (update :pseudo-classes coll/conj-set color)))))

(defn check-box
  "Check box

  Supports all :check-box props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string
    :color        either :warning or :error"
  [props]
  (-> props
      (assoc :fx/type fx.check-box/lifecycle)
      (prepend-style-classes "check-box" "ext-check-box")
      (util/provide-defaults
        :mnemonic-parsing false
        :min-width :use-pref-size
        :min-height :use-pref-size
        :max-width Double/MAX_VALUE
        :max-height Double/MAX_VALUE)
      resolve-alignment
      resolve-input-color
      resolve-tooltip))

(defn text-field
  "Text field

  Supports all :text-field props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string
    :color        either :warning or :error"
  [props]
  (-> props
      (assoc :fx/type fx.text-field/lifecycle)
      (prepend-style-classes "text-input" "text-field" "ext-text-field")
      resolve-alignment
      resolve-input-color
      resolve-tooltip))

(defn password-field
  "Password field

  Supports all :password-field props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string
    :color        either :warning or :error"
  [props]
  (-> props
      (assoc :fx/type fx.password-field/lifecycle)
      (prepend-style-classes "text-input" "text-field" "ext-text-field" "password-field")
      resolve-alignment
      resolve-input-color
      resolve-tooltip))

(defn text-area
  "Text field

  Supports all :text-area props, plus:
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string
    :color        either :warning or :error"
  [props]
  (-> props
      (assoc :fx/type fx.text-area/lifecycle)
      (prepend-style-classes "text-input" "text-area" "ext-text-area")
      resolve-input-color
      resolve-tooltip))

(defn hover-overlay
  "Overlay that should be used as :hover-overlay component of a value field

  Supports all :v-box props, plus:
    :content      a single child description
    :alignment    additionally supports :top, :left, :right and :bottom"
  [props]
  {:pre [(:content props)]}
  (-> props
      (add-style-classes "ext-hover-overlay")
      (assoc :fx/type fx.v-box/lifecycle
             :children [(:content props)])
      (dissoc :content)
      (util/provide-defaults :fill-width false)
      resolve-alignment
      resolve-padding))

(def ^:private prop-hover-overlay
  (fx/make-binding-prop
    (fn bind-hover-overlay [^Control instance ^Region overlay]
      (let [children (ControlHelper/getChildren instance)
            instance-insets (.insetsProperty instance)
            instance-focused (.focusedProperty instance)
            container (doto (StackPane.)
                        (.setViewOrder -1.0)
                        (-> .getChildren (.add overlay)))
            container-padding (Bindings/createObjectBinding
                                #(let [^Insets insets (.get instance-insets)]
                                   (Insets. (- (.getTop insets))
                                            (- (.getRight insets))
                                            (- (.getBottom insets))
                                            (- (.getLeft insets))))
                                (into-array Observable [instance-insets]))
            container-visible (Bindings/createBooleanBinding
                                #(and (not (.get instance-focused)))
                                (into-array Observable [instance-focused]))]
        (.add children container)
        (.bind (.paddingProperty container) container-padding)
        (.bind (.visibleProperty container) container-visible)
        #(do (.remove children container)
             (.unbind (.paddingProperty container))
             (.unbind (.visibleProperty container)))))
    fx.lifecycle/dynamic))

(def ^:private prop-on-scrubbed
  (fx/make-binding-prop
    (fn bind-on-scrubbed [^Node node on-scrubbed]
      (let [f-vol (volatile! nil)
            prev-x-vol (volatile! nil)
            prev-y-vol (volatile! nil)
            ^EventHandler on-mouse-pressed (fn [^MouseEvent e]
                                             (let [f (on-scrubbed)]
                                               (when-not (fn? f)
                                                 (throw (IllegalStateException. "The on-scrubbed callback must return a function")))
                                               (vreset! f-vol f)
                                               (vreset! prev-x-vol (.getX e))
                                               (vreset! prev-y-vol (.getY e)))
                                             (.consume e))
            ^EventHandler on-mouse-dragged (fn [^MouseEvent e]
                                             (when-let [f @f-vol]
                                               (let [x (.getX e)
                                                     y (.getY e)
                                                     delta-x (- x @prev-x-vol)
                                                     delta-y (- @prev-y-vol y)
                                                     max-delta (if (< (abs delta-y) (abs delta-x)) delta-x delta-y)]
                                                 (.consume e)
                                                 (vreset! prev-x-vol x)
                                                 (vreset! prev-y-vol y)
                                                 (when (<= 1.0 (abs max-delta))
                                                   (f (cond-> max-delta
                                                        (.isShiftDown e) (* 10.0)
                                                        (.isControlDown e) (* 0.1)))))))
            ^EventHandler on-mouse-released (fn [^MouseEvent e]
                                              (when @f-vol
                                                (vreset! f-vol nil)
                                                (.consume e)))]
        (.addEventHandler node MouseEvent/MOUSE_PRESSED on-mouse-pressed)
        (.addEventHandler node MouseEvent/MOUSE_DRAGGED on-mouse-dragged)
        (.addEventHandler node MouseEvent/MOUSE_RELEASED on-mouse-released)
        #(do
           (.removeEventHandler node MouseEvent/MOUSE_PRESSED on-mouse-pressed)
           (.removeEventHandler node MouseEvent/MOUSE_DRAGGED on-mouse-dragged)
           (.removeEventHandler node MouseEvent/MOUSE_RELEASED on-mouse-released))))
    fx.lifecycle/callback))

(defn scrubber
  "Scrubber component, i.e. draggable handle for numeric inputs

  Accepts :stack-pane props, plus:
    :on-scrubbed    a function that's used for scrubbing notifications; when
                    scrubbing starts, gets called with 0 args and should return
                    a scrubbing callback. A scrubbing callback then will be
                    invoked 0 or more times with a double delta (either -10.0,
                    -1.0, -0.1, 0.1, 1.0, or 10.0)"
  [{:keys [on-scrubbed] :as props}]
  (-> props
      (add-style-classes "ext-scrubber")
      (assoc
        :fx/type fx.stack-pane/lifecycle
        :on-mouse-pressed (fn [^MouseEvent e]
                            (.consume e))
        :children [{:fx/type ui/image-icon
                    :path "icons/32/Icons_X_11_scaleupdown.png"
                    :size 14.0}])
      (cond-> on-scrubbed (-> (dissoc :on-scrubbed)
                              (assoc prop-on-scrubbed on-scrubbed)))))

(def ^:private line-height 26.0)

(defn- create-button [] (ButtonWithCappedMinWidth. line-height))

(def ^:private ext-with-button-props (fx/make-ext-with-props fx.button/props))

(defn button
  "Button component"
  [props]
  (let [has-text (not (string/blank? (:text props "")))
        has-icon (some? (:graphic props))]
    {:fx/type ext-with-button-props
     :desc {:fx/type fx/ext-instance-factory :create create-button}
     :props (-> props
                (prepend-style-classes "ext-button")
                (cond-> (or has-text has-icon) (prepend-style-classes
                                                 (cond
                                                   (and has-text has-icon) "ext-button-text-and-icon"
                                                   has-text "ext-button-text"
                                                   :else "ext-button-icon")))
                (util/provide-defaults
                  :alignment :center
                  :focus-traversable false)
                resolve-alignment
                resolve-tooltip)}))

(defn play-invalid-value-animation! [^Node node]
  (let [properties (.getProperties node)]
    (if-let [^SequentialTransition animation (.get properties ::invalid-value-animation)]
      (do (.stop animation)
          (.setTranslateX node 0.0)
          (.playFromStart animation))
      (let [animation (SequentialTransition.
                        node
                        (into-array Animation [(doto (TranslateTransition. (Duration. 30.0)) (.setByX 4.0))
                                               (doto (TranslateTransition. (Duration. 30.0)) (.setByX -8.0))
                                               (doto (TranslateTransition. (Duration. 30.0)) (.setByX 7.0))
                                               (doto (TranslateTransition. (Duration. 30.0)) (.setByX -4.0))
                                               (doto (TranslateTransition. (Duration. 30.0)) (.setByX 1.0))]))]
        (.put properties ::invalid-value-animation animation)
        (.play animation)))))

(defn- handle-value-field-key-pressed [text swap-state on-value-changed on-invalid-value to-value commit-on-enter ^KeyEvent e]
  (let [edit (.getText ^TextInputControl (.getSource e))]
    (condp = (.getCode e)
      KeyCode/ENTER
      (when (and (or commit-on-enter (.isShortcutDown e))
                 (not= edit text))
        (.consume e)
        (if-some [value (to-value edit)]
          (do (swap-state #(-> % (assoc :value value) (dissoc :edit)))
              (when on-value-changed (on-value-changed value)))
          (on-invalid-value (.getSource e))))

      KeyCode/ESCAPE
      (when-not (= edit text)
        (.consume e)
        (swap-state dissoc :edit))

      nil)))

(defn- value-field-focus-listener [edit text swap-state on-value-changed to-value]
  ;; Losing focus normally commits the edit, but cancels it if the field is
  ;; detached. Detachment alone can be temporary and leave focus intact.
  ;; We use a JavaFX listener so cancellation works even when cljfx suppresses
  ;; callbacks during rendering.
  (reify ChangeListener
    (changed [_ observable _ focused]
      (when-not focused
        (let [^Node field (.getBean ^ReadOnlyProperty observable)]
          (cond
            (nil? (.getScene field))
            (swap-state dissoc :edit)

            (and (not fx.lifecycle/*in-progress?*) (not= edit text))
            (if-some [value (to-value edit)]
              (do
                (swap-state #(-> % (assoc :value value) (dissoc :edit)))
                (when on-value-changed
                  (on-value-changed value)))
              (swap-state dissoc :edit))))))))

(def ^:private prop-value-field-text
  (fx.prop/make
    (fx.mutator/setter
      (fn [^TextInputControl text-input text]
        (when-not (= text (.getText text-input))
          (.setText text-input text)
          (.selectRange text-input (count text) 0))))
    fx.lifecycle/scalar))

(def ^:private prop-select-all-text-on-click
  (fx/make-binding-prop
    (fn [^TextInputControl text-input enabled]
      (when enabled
        (let [select-on-release (volatile! false)
              ^EventHandler on-pressed (fn [_]
                                         (when-not (.isFocused text-input)
                                           (.deselect text-input)
                                           (vreset! select-on-release true)))
              ;; sometimes its children remain pressed...
              pressed-pseudo-class (PseudoClass/getPseudoClass "pressed")
              ^EventHandler on-released (fn [_]
                                          (run!
                                            #(.pseudoClassStateChanged ^Node % pressed-pseudo-class false)
                                            (eduction
                                              (coll/tree-xf #(instance? Parent %) Parent/.getChildrenUnmodifiable)
                                              [text-input]))
                                          (when @select-on-release
                                            (vreset! select-on-release false)
                                            (when (and (.isFocused text-input)
                                                       (string/blank? (.getSelectedText text-input)))
                                              (fx/run-later (.selectAll text-input)))))]

          ;; Filter is necessary because the listener will be called after the text field has received focus, i.e. too late
          (.addEventFilter text-input MouseEvent/MOUSE_PRESSED on-pressed)
          ;; Filter is necessary because the TextArea captures the event
          (.addEventFilter text-input MouseEvent/MOUSE_RELEASED on-released)
          #(do (.removeEventFilter text-input MouseEvent/MOUSE_PRESSED on-pressed)
               (.removeEventFilter text-input MouseEvent/MOUSE_RELEASED on-released)))))
    fx.lifecycle/scalar))

(defn- value-field-impl-final-step
  [{:keys [state swap-state text on-value-changed on-invalid-value to-value component commit-on-enter hover-overlay]
    :or {to-value identity
         on-invalid-value play-invalid-value-animation!}
    :as props}]
  (let [edit (:edit state text)]
    (-> props
        (assoc :fx/type component
               :on-text-changed #(swap-state assoc :edit %)
               :on-key-pressed #(handle-value-field-key-pressed text swap-state on-value-changed on-invalid-value to-value commit-on-enter %)
               :on-focused-changed (value-field-focus-listener edit text swap-state on-value-changed to-value)
               prop-value-field-text edit
               prop-select-all-text-on-click true)
        (cond-> hover-overlay
          (-> (dissoc :hover-overlay)
              (assoc prop-hover-overlay hover-overlay)))
        (dissoc :state :swap-state :on-value-changed :on-invalid-value :to-value :text :component :commit-on-enter))))

(defn- stringify-value [f v]
  (if (nil? v)
    ""
    (str (f v))))

(defn- value-field-impl-stringify-step [props]
  {:fx/type ui/ext-memo
   :fn stringify-value
   :args [(:to-string props str) (-> props :state :value)]
   :key :text
   :desc (-> props
             (assoc :fx/type value-field-impl-final-step)
             (dissoc :to-string :value))})

(defn- make-value-field [component commit-on-enter props]
  {:fx/type fx/ext-state
   :initial-state {:value (:value props)}
   :desc (assoc props
           :fx/type value-field-impl-stringify-step
           :component component
           :commit-on-enter commit-on-enter)})

(defn value-field
  "Text field with value commit/reset semantics

  Supports all :text-field props, plus:
    :value               the edited value
    :on-value-changed    value change callback
    :on-invalid-value    1-arg function that gets called when invalid value is
                         submitted with TextInputControl argument, wiggles it by
                         default
    :to-string           value->string converter, default str
    :to-value            string->value converter, default identity, returning
                         nil implies value could not be converted
    :hover-overlay       node description shown on hover"
  [props]
  (make-value-field text-field true props))

(defn password-value-field
  "Password field with value commit/reset semantics

  Supports all :password-field props, plus:
    :value               the edited value
    :on-value-changed    value change callback
    :to-string           value->string converter, default str
    :to-value            string->value converter, default identity, returning
                         nil implies value could not be converted"
  [props]
  (make-value-field password-field true props))

(defn value-area
  "Text area with value commit/reset semantics

  Supports all :text-area props, plus:
    :value               the edited value
    :on-value-changed    value change callback
    :to-string           value->string converter, default str
    :to-value            string->value converter, default identity, returning
                         nil implies value could not be converted"
  [props]
  (make-value-field text-area false props))

(defn- color->web-string
  ([color]
   (color->web-string false color))
  ([ignore-alpha ^Color color]
   (let [nr (Math/round (* (float 255.0) (float (.getRed color))))
         ng (Math/round (* (float 255.0) (float (.getGreen color))))
         nb (Math/round (* (float 255.0) (float (.getBlue color))))
         na (Math/round (* (float 255.0) (float (.getOpacity color))))]
     (if ignore-alpha
       (format "#%02x%02x%02x" nr ng nb)
       (format "#%02x%02x%02x%02x" nr ng nb na)))))

(defn- web-string->color [ignore-alpha ^String s]
  (try
    (let [c (Color/valueOf s)]
      (if (and ignore-alpha (not= 1.0 (.getOpacity c)))
        (Color. (.getRed c) (.getGreen c) (.getBlue c) 1.0)
        c))
    (catch IllegalArgumentException _)))

(defn- clamp-unit
  ^double [n]
  (min 1.0 (max 0.0 (double n))))

(defn vec->color
  "Converts an [r g b] or [r g b a] vector to a Color, clamping each component
  to the 0.0 .. 1.0 range that Color requires. Values outside that range occur
  in the wild, and Color's constructor throws on them."
  ^Color [[r g b a]]
  (Color. (clamp-unit r)
          (clamp-unit g)
          (clamp-unit b)
          (clamp-unit (or a 1.0))))

(def ^:private on-color-dropper-mouse-pressed MouseEvent/.consume)

(def ^:private saved-colors-prefs-path [:workflow :saved-colors])

(defn- handle-color-picker-shown [^MouseEvent e]
  (when-let [overlay (.lookup (.getRoot (.getScene ^Node (.getSource e))) "#overlay")]
    (.setVisible overlay true)))

(defn- handle-color-picker-hidden [^MouseEvent e]
  (when-let [overlay (.lookup (.getRoot (.getScene ^Node (.getSource e))) "#overlay")]
    (.setVisible overlay false)))

(defn- on-color-picker-invalid-value [^Node text-field]
  (play-invalid-value-animation! (.getParent text-field)))

(defn color-picker
  "Color picker component

  Accepts :horizontal props, plus:
    :value                 edited Color value
    :on-value-changed      value change callback
    :ignore-alpha          whether the view should ignore the alpha, default
                           false
    :color-dropper         whether to show the color dropper, default true
    :prefs                 if provided, loads/persists custom colors
    :color                 either :warning or :error"
  [{:keys [value on-value-changed ignore-alpha color-dropper prefs editable on-dropper-activated on-dropper-deactivated]
    :or {color-dropper true
         editable true}
    :as props}]
  {:fx/type fx/ext-on-instance-lifecycle
   :on-created (fn [^Node node]
                 (ui/user-data! node ::color-dropper-key (color-dropper/make-color-dropper!)))
   :on-deleted (fn [^Node node]
                 (when-let [color-dropper (ui/user-data node ::color-dropper-key)]
                   (color-dropper/deactivate! color-dropper)
                   (ui/user-data! node ::color-dropper-key nil)))
   :desc
   (-> props
       (dissoc :value :on-value-changed :ignore-alpha :color-dropper :prefs :editable :on-dropper-activated :on-dropper-deactivated)
       (assoc
         :fx/type horizontal
         :style-class "ext-color-picker"
         :children [(cond->
                      {:fx/type value-field
                       :style-class "ext-color-picker-field"
                       :h-box/hgrow :always
                       :to-string (fn/partial color->web-string ignore-alpha)
                       :to-value (fn/partial web-string->color ignore-alpha)
                       :on-invalid-value on-color-picker-invalid-value
                       :editable editable
                       :value value
                       :on-value-changed on-value-changed}
                      (and color-dropper on-value-changed editable)
                      (assoc
                        :hover-overlay
                        {:fx/type hover-overlay
                         :alignment :right
                         :padding 4
                         :content
                         {:fx/type fx.pane/lifecycle
                          :style-class "color-dropper-icon"
                          :children [{:fx/type ui/image-icon
                                      :path "icons/32/Icons_M_03_colorpicker.png"
                                      :size 16.0}]
                          :on-mouse-pressed on-color-dropper-mouse-pressed
                          :on-mouse-clicked (fn [^MouseEvent event]
                                              (let [source (.getSource event)]
                                                (when (instance? Node source)
                                                  (when-let [node (ui/closest-node-with-style "ext-color-picker" source)]
                                                    (when-let [color-dropper (ui/user-data node ::color-dropper-key)]
                                                      (color-dropper/activate! color-dropper on-value-changed on-dropper-activated on-dropper-deactivated event))))))}}))
                    (cond-> {:fx/type fx.color-picker/lifecycle
                             :focus-traversable false
                             :disable (not editable)
                             :style-class "ext-color-picker-icon"
                             :on-shown handle-color-picker-shown
                             :on-hidden handle-color-picker-hidden}
                      value (assoc :value value)
                      on-value-changed (assoc :on-value-changed on-value-changed)
                      prefs (assoc :custom-colors (prefs/get prefs saved-colors-prefs-path)
                                   :on-custom-colors-changed #(prefs/set! prefs saved-colors-prefs-path (mapv color->web-string %))))])
       resolve-input-color)})

(def ^:private ext-with-expanded-scroll-pane-content-props
  (fx/make-ext-with-props
    {:content (fx.prop/make
                (fx.mutator/adder-remover
                  (fn add-scroll-pane-content [^ScrollPane scroll-pane ^Region content]
                    ;; The content may contain a matching scrollbar.
                    (let [^Region scroll-bar
                          (.lookup scroll-pane ".ext-scroll-pane>.scroll-bar:horizontal")]
                      (.setContent scroll-pane content)
                      (when content
                        (.bind (.minHeightProperty content)
                               (Bindings/createDoubleBinding
                                 (fn []
                                   (cond-> (.getHeight scroll-pane)
                                     (.isVisible scroll-bar)
                                     (- (.getHeight scroll-bar))))
                                 (into-array
                                   Observable
                                   [(.heightProperty scroll-pane)
                                    (.visibleProperty scroll-bar)
                                    (.heightProperty scroll-bar)]))))))
                  (fn remove-scroll-pane-content [^ScrollPane scroll-pane ^Region content]
                    (when content
                      (.unbind (.minHeightProperty content)))
                    (.setContent scroll-pane nil)))
                fx.lifecycle/dynamic)}))

(def ^:private ext-with-scroll-pane-skin-props
  (fx/make-ext-with-props
    {:skin (fx.prop/make
             (fx.mutator/adder-remover
               (fn add-skin [^ScrollPane instance flag]
                 {:pre [(true? flag)]}
                 (.setSkin instance (ScrollPaneSkin. instance)))
               (fn remove-skin [_ _]
                 (throw (AssertionError. "Can't remove skin!"))))
             fx.lifecycle/scalar)}))

(defn scroll
  "Scroll pane that automatically makes its content to fill the whole viewport

  Supports all :scroll-pane props"
  [props]
  ;; We need to set ScrollPane skin, so it creates ScrollBars, so we can grow
  ;; the content to fill the ScrollPane
  {:fx/type ext-with-expanded-scroll-pane-content-props
   :props (if-let [content (:content props)]
            {:content content}
            {})
   :desc {:fx/type ext-with-scroll-pane-skin-props
          :props {:skin true}
          :desc (-> props
                    (assoc :fx/type fx.scroll-pane/lifecycle)
                    (dissoc :content)
                    (prepend-style-classes "ext-scroll-pane")
                    (util/provide-defaults :fit-to-width true))}})

(defn paragraph
  "Resizable label with word-wrapping

  Supports all :label props, plus:
    :alignment    additionally supports :top, :left, :right and :bottom
    :color        either :text, :hint, :override, :warning or :error
    :tooltip      additionally supports string values and (preferably) maps with
                  the following keys:
                    :severity    :error, :warning, or :info
                    :message     string"
  [props]
  (-> props
      (assoc :fx/type fx.label/lifecycle)
      (prepend-style-classes "label")
      (util/provide-defaults
        :max-width Double/MAX_VALUE
        :max-height Double/MAX_VALUE
        :wrap-text true)
      resolve-alignment
      resolve-label-color
      resolve-tooltip))

(def ext-localize
  "Localization extension lifecycle

  Expected props:
    :localization    required, localization instance
    :message         required, localization MessagePattern
    :desc            required, wrapped node lifecycle
    :object-fn       optional, fn from wrapped component instance to localizable
                     object, defaults to identity"
  (reify fx.lifecycle/Lifecycle
    (create [_ {:keys [localization message desc object-fn]} opts]
      (let [component (fx.lifecycle/create fx.lifecycle/dynamic desc opts)
            object (cond-> (fx.component/instance component) object-fn object-fn)]
        (localization/localize! object localization message)
        (with-meta {:localization localization
                    :message message
                    :child component
                    :object object}
          ui/child-instance-meta)))
    (advance [_ component {:keys [localization message desc object-fn]} opts]
      (let [component (update component :child #(fx.lifecycle/advance fx.lifecycle/dynamic % desc opts))
            object (cond-> (fx.component/instance component) object-fn object-fn)
            old-localization (:localization component)]
        (if (or (not (identical? localization old-localization))
                (not (identical? object (:object component)))
                (not= message (:message component)))
          (do
            (localization/unlocalize! (:object component) old-localization)
            (localization/localize! object localization message)
            (-> component
                (assoc :object object)
                (assoc :localization localization)
                (assoc :message message)))
          component)))
    (delete [_ component opts]
      (localization/unlocalize! (fx/instance component) (:localization component))
      (fx.lifecycle/delete fx.lifecycle/dynamic (:child component) opts))))

(def ext-error-boundary
  "Extension lifecycle that captures all lifecycle errors

  Props (all required):
    :catch    cljfx desc that will be shown when the wrapped throws errors
              during lifecycle, will receive 2 additional props:
                :exception    Throwable instance
                :caught       boolean, indicating whether the exception was
                              caught just now
    :desc     the wrapped desc"
  (reify fx.lifecycle/Lifecycle
    (create [_ this-desc opts]
      (let [desc (:desc this-desc)]
        (with-meta
          (try
            {:child (fx.lifecycle/create fx.lifecycle/dynamic desc opts)}
            (catch Throwable e
              {:child (fx.lifecycle/create fx.lifecycle/dynamic (assoc (:catch this-desc) :exception e :caught true) opts)
               :exception e
               :desc desc}))
          ui/child-instance-meta)))
    (advance [this component this-desc opts]
      (let [desc (:desc this-desc)]
        (if-let [e (:exception component)]
          (if (= desc (:desc component))
            (update component :child #(fx.lifecycle/advance fx.lifecycle/dynamic % (assoc (:catch this-desc) :exception e :caught false) opts))
            (do (fx.lifecycle/delete this component opts)
                (fx.lifecycle/create this this-desc opts)))
          (try
            (update component :child #(fx.lifecycle/advance fx.lifecycle/dynamic % desc opts))
            (catch Throwable e
              (fx.lifecycle/delete this component opts)
              (with-meta
                {:child (fx.lifecycle/create fx.lifecycle/dynamic (assoc (:catch this-desc) :exception e :caught true) opts)
                 :exception e
                 :desc desc}
                ui/child-instance-meta))))))
    (delete [_ component opts]
      (fx.lifecycle/delete fx.lifecycle/dynamic (:child component) opts))))

(def resizable-image
  (fx.composite/describe
    ResizableImageView
    :ctor []
    ;; ResizableImageView uses fitToWidth and fitToHeight internally during
    ;; resize, ignoring externally set values
    :props (dissoc fx.image-view/props :fit-to-width :fit-to-height)))

(defn- customize-tree-view! [tree-view]
  (ui/customize-tree-view! tree-view {:double-click-expand false}))

(defn tree-view [props]
  {:fx/type fx/ext-on-instance-lifecycle
   :on-created customize-tree-view!
   :desc (assoc props :fx/type fx.tree-view/lifecycle)})
