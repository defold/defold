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

(ns editor.cljfx-form-view
  (:require [cljfx.api :as fx]
            [cljfx.ext.list-view :as fx.ext.list-view]
            [cljfx.ext.table-view :as fx.ext.table-view]
            [cljfx.fx.button :as fx.button]
            [cljfx.fx.check-box :as fx.check-box]
            [cljfx.fx.column-constraints :as fx.column-constraints]
            [cljfx.fx.combo-box :as fx.combo-box]
            [cljfx.fx.context-menu :as fx.context-menu]
            [cljfx.fx.grid-pane :as fx.grid-pane]
            [cljfx.fx.h-box :as fx.h-box]
            [cljfx.fx.image-view :as fx.image-view]
            [cljfx.fx.label :as fx.label]
            [cljfx.fx.list-view :as fx.list-view]
            [cljfx.fx.menu-item :as fx.menu-item]
            [cljfx.fx.scroll-pane :as fx.scroll-pane]
            [cljfx.fx.separator :as fx.separator]
            [cljfx.fx.split-pane :as fx.split-pane]
            [cljfx.fx.stack-pane :as fx.stack-pane]
            [cljfx.fx.table-cell :as fx.table-cell]
            [cljfx.fx.table-column :as fx.table-column]
            [cljfx.fx.table-view :as fx.table-view]
            [cljfx.fx.text-field :as fx.text-field]
            [cljfx.fx.text-formatter :as fx.text-formatter]
            [cljfx.fx.tooltip :as fx.tooltip]
            [cljfx.fx.v-box :as fx.v-box]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [clojure.set :as set]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.dialogs :as dialogs]
            [editor.editor-extensions.node-types :as node-types]
            [editor.error-reporting :as error-reporting]
            [editor.field-expression :as field-expression]
            [editor.form :as form]
            [editor.fxui :as fxui]
            [editor.fxui.combo-box :as fxui.combo-box]
            [editor.handler :as handler]
            [editor.icons :as icons]
            [editor.localization :as localization]
            [editor.markdown-view :as markdown-view]
            [editor.math :as math]
            [editor.resource :as resource]
            [editor.resource-dialog :as resource-dialog]
            [editor.settings :as settings]
            [editor.ui :as ui]
            [editor.url :as url]
            [editor.view :as view]
            [editor.workspace :as workspace]
            [internal.util :as util]
            [util.coll :as coll]
            [util.defonce :as defonce]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.text-util :as text-util])
  (:import [com.defold.control DefoldStringConverter]
           [java.io File]
           [java.util Comparator]
           [javafx.collections FXCollections]
           [javafx.collections.transformation SortedList]
           [javafx.event Event]
           [javafx.scene Node]
           [javafx.scene.control Cell ComboBox ListView ListView$EditEvent TableColumn TableColumn$CellEditEvent TableView TableView$ResizeFeatures TextField]
           [javafx.scene.control.skin TableColumnHeader]
           [javafx.scene.input KeyCode KeyEvent MouseButton MouseEvent]
           [javafx.scene.layout GridPane]
           [javafx.scene.paint Color]
           [javafx.util Callback]))

(set! *warn-on-reflection* true)

(def ^:private line-height 27)
(def ^:private line-spacing 12)

(def ^:private cell-height (inc line-height))

(def ^:private small-field-width 120)
(def ^:private normal-field-width 400)
(def ^:private choicebox-field-width 200)
(def ^:private large-field-width 1000)

(g/defnk produce-form-view [renderer form-data ui-state]
  (renderer {:form-data form-data
             :ui-state ui-state})
  nil)

(g/defnode CljfxFormView
  (inherits view/WorkbenchView)
  (input form-data g/Any :substitute {})
  (property ui-state g/Any (default {:filter-term ""}))
  (property renderer g/Any)
  (output sidebar-panes g/Any (g/constantly [:outline-pane]))
  (output form-view g/Any :cached produce-form-view))

(node-types/register-node-type-name! CljfxFormView "form")

(defmulti handle-event :event-type)

(defmethod handle-event :default [e]
  (prn :handle
       (:event-type e)
       (dissoc e :event-type :ui-state :form-data :workspace :project :parent)))

(defmethod handle-event :clear [{:keys [path]}]
  {:clear path})

(defmethod handle-event :set [{:keys [path fx/event]}]
  {:set [path event]})

(defonce ^:private uri-string-converter
  (DefoldStringConverter. str url/try-parse))

(defonce ^:private float-converter
  (DefoldStringConverter.
    field-expression/format-real
    #(or (field-expression/to-float %) (throw (RuntimeException.)))))

(defonce ^:private double-converter
  (DefoldStringConverter.
    field-expression/format-real
    #(or (field-expression/to-double %) (throw (RuntimeException.)))))

(defonce ^:private int-converter
  (DefoldStringConverter.
    field-expression/format-int
    #(or (field-expression/to-int %) (throw (RuntimeException.)))))

(defonce ^:private long-converter
  (DefoldStringConverter.
    field-expression/format-int
    #(or (field-expression/to-long %) (throw (RuntimeException.)))))

(defn- number-string-converter [value]
  (condp instance? value
    Float float-converter
    Double double-converter
    Integer int-converter
    Long long-converter))

(defn- make-resource-string-converter [workspace]
  (DefoldStringConverter.
    resource/resource->proj-path
    #(some->> (when-not (string/blank? %) %)
              (workspace/to-absolute-proj-path)
              (workspace/resolve-workspace-resource workspace))))

(defn- text-field [props]
  (assoc props
    :fx/type fx.text-field/lifecycle
    :style-class ["text-field" "cljfx-form-text-field"]))

(defn- add-image-fit-size [{:keys [fit-size] :as props}]
  (-> props
      (dissoc :fit-size)
      (update :graphic assoc :fit-width fit-size :fit-height fit-size)))

(defn- add-image [props]
  (cond-> (-> props
              (dissoc :image)
              (assoc :graphic {:fx/type fx.image-view/lifecycle
                               :image (icons/get-image (:image props))}))

    (contains? props :fit-size)
    add-image-fit-size))

(defn- icon-button [props]
  (cond-> (assoc props
            :fx/type fx.button/lifecycle
            :style-class ["button" "cljfx-form-icon-button"])

    (contains? props :image)
    add-image))

(defmulti form-input-view
  "Form input component function

  Expects a form field with specific keys for each :type, plus:
    :value                        current-value
    :on-value-changed             a map event that will get notification of new
                                  value
    :state                        this component's local state
    :state-path                   assoc-in path used by component to change its
                                  state
    :resource-string-converter    a resource string converter
    :localization-state           the localization state"
  :type)

(defmethod form-input-view :default [{:keys [value]}]
  {:fx/type fx.label/lifecycle
   :wrap-text true
   :text (str value)})

(defmulti cell-input-view
  "Analogous to form input, but displayed in a cell (in list-view or table-view)

  Expects same keys as [[form-input-view]], but `:on-value-changed` is used for
  temporarily saving value while continuing edit. Additional keys:
  - `:on-commit` - a map event that will get notification with committed value
  - `:on-cancel` - a map event that will get notification if user cancels edit"
  :type)

(def ^:private ext-with-key-pressed-props
  (fx/make-ext-with-props
    {:on-filter-key-pressed (fxui/make-event-filter-prop KeyEvent/KEY_PRESSED)
     :on-key-pressed (fxui/make-event-handler-prop KeyEvent/KEY_PRESSED)}))

(defmethod handle-event :cancel-on-escape [{:keys [on-cancel ^KeyEvent fx/event]}]
  (when (= KeyCode/ESCAPE (.getCode event))
    {:dispatch (assoc on-cancel :fx/event event)}))

(defn- wrap-cancel-on-escape [desc on-cancel]
  {:fx/type ext-with-key-pressed-props
   :props {:on-filter-key-pressed {:event-type :cancel-on-escape
                                   :on-cancel on-cancel}}
   :desc desc})

(defn- default-cell-input-view [field]
  (wrap-cancel-on-escape
    (assoc field
      :fx/type form-input-view
      :on-value-changed (:on-commit field))
    (:on-cancel field)))

(defmethod cell-input-view :default [field]
  (default-cell-input-view field))

(defn- focus-text-field-when-on-scene! [^Node node]
  (fxui/focus-when-on-scene! (.lookup node "TextField")))

(defn- wrap-focus-text-field [desc]
  {:fx/type fx/ext-on-instance-lifecycle
   :on-created focus-text-field-when-on-scene!
   :desc desc})

;; region string input

(defn- text-formatter [props]
  {:fx/type fx/ext-recreate-on-key-changed
   :key (:value-converter props)
   :desc (assoc props :fx/type fx.text-formatter/lifecycle)})

(defmethod form-input-view :string [{:keys [value on-value-changed]}]
  {:fx/type text-field
   :max-width normal-field-width
   :text-formatter {:fx/type text-formatter
                    :value-converter :default
                    :value value
                    :on-value-changed on-value-changed}})

(defmethod cell-input-view :string [field]
  (wrap-focus-text-field (default-cell-input-view field)))

;; endregion

;; region boolean input

(defn- ensure-value [value field]
  (if (nil? value) (form/field-default field) value))

(defmethod form-input-view :boolean [{:keys [value on-value-changed] :as field}]
  {:fx/type fx.check-box/lifecycle
   :style-class ["check-box" "cljfx-form-check-box"]
   :selected (ensure-value value field)
   :on-selected-changed on-value-changed})

;; endregion

;; region integer input

(defmethod form-input-view :integer [{:keys [value on-value-changed max-width] :as field}]
  (let [value (ensure-value value field)
        value-converter (number-string-converter value)]
    {:fx/type text-field
     :alignment :center-right
     :max-width (or max-width small-field-width)
     :text-formatter {:fx/type text-formatter
                      :value-converter value-converter
                      :value value
                      :on-value-changed on-value-changed}}))

(defmethod cell-input-view :integer [field]
  (wrap-focus-text-field (default-cell-input-view field)))

;; endregion

;; region number input

(defmethod form-input-view :number [{:keys [value on-value-changed pref-width max-width] :as field}]
  (let [value (ensure-value value field)
        value-converter (number-string-converter value)]
    {:fx/type text-field
     :alignment :center-right
     :pref-width (or pref-width :use-computed-size)
     :max-width (or max-width small-field-width)
     :text-formatter {:fx/type text-formatter
                      :value-converter value-converter
                      :value value
                      :on-value-changed on-value-changed}}))

(defmethod cell-input-view :number [field]
  (wrap-focus-text-field (default-cell-input-view field)))

;; endregion

;; region url input

(defmethod handle-event :skip-malformed-urls [{:keys [fx/event on-value-changed]}]
  (when event
    {:dispatch (assoc on-value-changed :fx/event event)}))

(defmethod form-input-view :url [{:keys [value on-value-changed]}]
  {:fx/type text-field
   :max-width normal-field-width
   :text-formatter {:fx/type text-formatter
                    :value-converter uri-string-converter
                    :value value
                    :on-value-changed {:event-type :skip-malformed-urls
                                       :on-value-changed on-value-changed}}})

(defmethod cell-input-view :url [field]
  (wrap-focus-text-field (default-cell-input-view field)))

;; endregion

;; region vec4 input

(defmethod handle-event :on-vec4-element-change [{:keys [value index on-value-changed fx/event]}]
  {:dispatch (assoc on-value-changed :fx/event (assoc value index event))})

(defmethod form-input-view :vec4 [{:keys [value on-value-changed] :as field}]
  (let [labels ["X" "Y" "Z" "W"]
        value (ensure-value value field)]
    {:fx/type fx.h-box/lifecycle
     :padding {:left 5}
     :spacing 5
     :max-width normal-field-width
     :children (into []
                     (map-indexed
                       (fn [i n]
                         {:fx/type fx.h-box/lifecycle
                          :alignment :center
                          :spacing 5
                          :children [{:fx/type fx.label/lifecycle
                                      :min-width :use-pref-size
                                      :text (get labels i)}
                                     {:fx/type form-input-view
                                      :type :number
                                      :h-box/hgrow :always
                                      :pref-width normal-field-width
                                      :max-width :use-computed-size
                                      :value n
                                      :on-value-changed {:event-type :on-vec4-element-change
                                                         :on-value-changed on-value-changed
                                                         :value value
                                                         :index i}}]}))
                     value)}))

(defmethod handle-event :keep-edit [{:keys [state-path ui-state fx/event on-value-changed]}]
  [[:set-ui-state (assoc-in ui-state (conj state-path :value) event)]
   [:dispatch (assoc on-value-changed :fx/event event)]])

(defmethod handle-event :commit-on-enter [{:keys [^KeyEvent fx/event on-commit state-path ui-state]}]
  (when (= KeyCode/ENTER (.getCode event))
    (let [value (get-in ui-state (conj state-path :value) ::no-value)]
      (when-not (= value ::no-value)
        {:dispatch (assoc on-commit :fx/event value)}))))

(defn- wrap-commit-on-enter [desc on-commit state-path]
  {:fx/type ext-with-key-pressed-props
   :props {:on-key-pressed {:event-type :commit-on-enter
                            :on-commit on-commit
                            :state-path state-path}}
   :desc desc})

(defmethod cell-input-view :vec4 [{:keys [on-cancel
                                          on-commit
                                          on-value-changed
                                          state
                                          state-path]
                                   :as field}]
  (-> field
      (assoc :fx/type form-input-view
             :state-path (conj state-path :form-input-state)
             :on-value-changed {:event-type :keep-edit
                                :state-path state-path
                                :on-value-changed on-value-changed})
      (cond-> (contains? state :form-input-state)
        (assoc :state (:form-input-state state)))
      (wrap-cancel-on-escape on-cancel)
      (wrap-commit-on-enter on-commit state-path)
      (wrap-focus-text-field)))

;; endregion

;; region color input

(defn- color->value
  "Assocs the color into the old value to retain its vector and number types."
  [value ^Color color]
  (let [coerce (if (math/float32? (first value)) float double)]
    (cond-> (assoc value
              0 (coerce (.getRed color))
              1 (coerce (.getGreen color))
              2 (coerce (.getBlue color)))
      (= 4 (count value))
      (assoc 3 (coerce (.getOpacity color))))))

;; The color picker calls :on-value-changed directly, so we need the
;; map-event-handler to dispatch the form event ourselves.
(ui/defc form-color-picker-view
  {:compose [{:fx/type fxui/ext-map-event-handler}
             {:fx/type fx/ext-get-env :env [:prefs]}]}
  [{:keys [value on-value-changed map-event-handler prefs]}]
  {:fx/type fxui/color-picker
   :max-width normal-field-width
   :prefs prefs
   :ignore-alpha (not= 4 (count value))
   :value (fxui/vec->color value)
   :on-value-changed (fn [^Color color]
                       (map-event-handler
                         (assoc on-value-changed :fx/event (color->value value color))))})

(defmethod form-input-view :color [{:keys [value on-value-changed] :as field}]
  {:fx/type form-color-picker-view
   :value (ensure-value value field)
   :on-value-changed on-value-changed})

;; endregion

;; region mat4 input

(def ^:private matrix-field-label-texts
  ;; These correspond to the semantic meaning of the linear values in the array
  ;; of doubles. We might choose to present the fields in a different order in
  ;; the form.
  ["X" "X" "X" "X"
   "Y" "Y" "Y" "Y"
   "Z" "Z" "Z" "Z"
   "T" "T" "T" "W"])

(defn- matrix-field-grid [^long row-column-count double-values on-value-changed]
  (let [labels
        (for [^long row (range row-column-count)
              ^long column (range row-column-count)]
          (let [text (matrix-field-label-texts (+ column (* row 4)))
                presentation-row column
                presentation-column (* row 2)
                margin {:left 5}]
            {:fx/type fx.label/lifecycle
             :grid-pane/row presentation-row
             :grid-pane/column presentation-column
             :grid-pane/hgrow :never
             :grid-pane/margin margin
             :grid-pane/fill-height true
             :padding {:right 5}
             :min-width :use-pref-size
             :text text}))

        text-fields
        (for [^long row (range row-column-count)
              ^long column (range row-column-count)]
          (let [component-index (+ column (* row row-column-count))
                component-value (double-values component-index)
                presentation-row column
                presentation-column (inc (* row 2))]
            {:fx/type form-input-view
             :type :number
             :grid-pane/row presentation-row
             :grid-pane/column presentation-column
             :grid-pane/hgrow :always
             :pref-width normal-field-width
             :max-width :use-computed-size
             :value component-value
             :on-value-changed {:event-type :on-matrix-element-change
                                :on-value-changed on-value-changed
                                :value double-values
                                :index component-index}}))]

    {:fx/type fx.grid-pane/lifecycle
     :vgap 4
     :max-width normal-field-width
     :children (interleave labels text-fields)}))

(defmethod handle-event :on-matrix-element-change [{:keys [value index on-value-changed fx/event]}]
  {:dispatch (assoc on-value-changed :fx/event (assoc value index event))})

(defmethod form-input-view :mat4 [{:keys [value on-value-changed] :as field}]
  (let [value (ensure-value value field)
        row-column-count (case (count value)
                           4 2
                           9 3
                           16 4)]
    (matrix-field-grid row-column-count value on-value-changed)))

;; endregion

;; region choicebox input

(ui/defc form-choicebox-combo-box-view
  {:compose [{:fx/type fxui/ext-map-event-handler}]}
  [{:keys [value on-value-changed options to-string show-on-focus map-event-handler disable pref-width max-width error localization-state]
    :or {disable false
         to-string str
         pref-width choicebox-field-width}}]
  (let [value->label (into {} options)]
    (cond-> {:fx/type fxui.combo-box/view
             :pref-width pref-width
             :max-width (or max-width pref-width)
             :disable disable
             :value value
             :show-on-focus show-on-focus
             :on-value-changed #(map-event-handler (assoc on-value-changed :fx/event %))
             :to-string #(or (value->label %) (to-string %))
             :items (mapv first options)}
      error
      (assoc :color :error)

      error
      (fxui/apply-tooltip {:severity :error
                           :message (localization-state error)}))))

(defn- form-editable-choicebox-view [{:keys [value
                                             on-value-changed
                                             options
                                             from-string
                                             to-string
                                             disable
                                             pref-width
                                             max-width]
                                      :or {disable false
                                           to-string str
                                           pref-width choicebox-field-width}}]
  (let [value->label (into {} options)
        label->value (set/map-invert value->label)]
    {:fx/type fx.combo-box/lifecycle
     :style-class ["combo-box" "combo-box-base" "cljfx-form-combo-box"]
     :pref-width pref-width
     :max-width (or max-width pref-width)
     :disable disable
     :value value
     :on-value-changed on-value-changed
     :converter (DefoldStringConverter.
                  #(get value->label % (to-string %))
                  #(or (label->value %) (from-string %)))
     :editable true
     :button-cell (fn [x]
                    {:text (value->label x)})
     :cell-factory (fn [x]
                     {:text (value->label x)})
     :items (mapv first options)}))

(defn- show-combo-box! [^ComboBox combo-box]
  (.show combo-box))

(defmethod form-input-view :choicebox [{:keys [from-string] :as field}]
  (if (some? from-string)
    (form-editable-choicebox-view field)
    (assoc field :fx/type form-choicebox-combo-box-view)))

(defmethod cell-input-view :choicebox [{:keys [from-string] :as field}]
  (if (some? from-string)
    {:fx/type fx/ext-on-instance-lifecycle
     :on-created show-combo-box!
     :desc (default-cell-input-view field)}
    {:fx/type fxui/vertical
     :children [{:fx/type fxui/ext-focused-by-default
                 :desc (default-cell-input-view (assoc field :show-on-focus true))}]}))

;; endregion

;; region list view input

(defmethod handle-event :on-list-edit-start [{:keys [^ListView$EditEvent fx/event state-path ui-state]}]
  {:set-ui-state (assoc-in ui-state (conj state-path :edit) {:index (.getIndex event)
                                                             :list (.getTarget event)})})

(defmethod handle-event :on-list-edit-cancel [{:keys [state-path ui-state]}]
  {:set-ui-state (update-in ui-state state-path dissoc :edit)})

(defmethod handle-event :commit-list-item [{:keys [index fx/event on-edited state-path ui-state]}]
  (ui/run-later
    (.select (.getSelectionModel ^ListView (get-in ui-state (conj state-path :edit :list)))
             ^int index))
  {:set-ui-state (update-in ui-state state-path dissoc :edit)
   :dispatch (assoc on-edited :fx/event {:index index :item event})})

(defn- absolute-or-maybe-proj-path
  ^String [^File file workspace in-project]
  (if in-project
    (workspace/as-proj-path workspace file)
    (.getAbsolutePath file)))

(defn- add-list-elements [added-list-elements {:keys [on-added state-path ui-state value]}]
  (let [old-element-count (count value)
        new-element-count (+ old-element-count (count added-list-elements))
        added-indices (vec (range old-element-count new-element-count))]
    [[:dispatch (assoc on-added :fx/event added-list-elements)]
     [:set-ui-state (assoc-in ui-state (conj state-path :selected-indices) added-indices)]]))

(defn- dialog-title-text [localization-state localization-key title fallback-message]
  (or (when localization-key
        (let [title-key (str "form.title." localization-key)]
          (when (localization/defines-message-key? localization-state title-key)
            (localization-state (localization/message title-key)))))
      title
      (localization-state fallback-message)))

(defmethod handle-event :add-list-element [{:keys [element fx/event project workspace localization localization-key] :as map-event}]
  (case (:type element)
    :directory
    (when-some [selected-directory (dialogs/make-directory-dialog
                                     (dialog-title-text @localization localization-key (:title element) (localization/message "dialog.directory.title.select"))
                                     (workspace/project-directory workspace)
                                     (fxui/event->window event))]
      (if-some [valid-directory-path (absolute-or-maybe-proj-path selected-directory workspace (:in-project element))]
        (add-list-elements [valid-directory-path] map-event)
        {:show-dialog :directory-not-in-project}))

    :file
    (when-some [selected-file (dialogs/make-file-dialog
                                (dialog-title-text @localization localization-key (:title element) (localization/message "dialog.file.title.select"))
                                (:filter element)
                                nil
                                (fxui/event->window event))]
      (if-some [valid-file-path (absolute-or-maybe-proj-path selected-file workspace (:in-project element))]
        (add-list-elements [valid-file-path] map-event)
        {:show-dialog :file-not-in-project}))

    :resource
    (when-some [selected-resources (coll/not-empty (resource-dialog/make
                                                     workspace project
                                                     {:ext (:filter element)
                                                      :selection :multiple}))]
      (add-list-elements selected-resources map-event))

    ;; default
    (add-list-elements [(form/field-default element)] map-event)))

(defmethod handle-event :remove-list-selection [{:keys [on-removed state-path ui-state selected-indices]}]
  (let [indices-path (conj state-path :selected-indices)]
    [[:dispatch (assoc on-removed :fx/event (set selected-indices))]
     [:set-ui-state (-> ui-state
                        (assoc-in indices-path [])
                        (update-in state-path dissoc :edit))]]))

(defmethod handle-event :list-select [{:keys [state-path fx/event ui-state]}]
  {:set-ui-state (assoc-in ui-state (conj state-path :selected-indices) event)})

(def ^:private ext-with-list-cell-factory-props
  (fx/make-ext-with-props
    {:cell-factory fxui/list-cell-factory-prop}))

(defmethod handle-event :cancel-list-edit [{:keys [^KeyEvent fx/event
                                                   ui-state
                                                   state-path]}]
  (when-let [cell (ui/closest-node-of-type ListView (.getTarget event))]
    [[:set-ui-state (update-in ui-state state-path dissoc :edit)]
     [:cancel-edit cell]]))

(defmethod handle-event :keep-list-edit [{:keys [ui-state state-path fx/event]}]
  {:set-ui-state (assoc-in ui-state (conj state-path :edit :value) event)})

(defn- edited-list-cell-view [element {:keys [state-path state on-edited resource-string-converter localization-state]} item]
  (let [edit (:edit state)]
    (-> element
        (assoc :fx/type cell-input-view
               :value item
               :on-cancel {:event-type :cancel-list-edit
                           :state-path state-path}
               :on-value-changed {:event-type :keep-list-edit
                                  :state-path state-path}
               :on-commit {:event-type :commit-list-item
                           :state-path state-path
                           :on-edited on-edited
                           :index (:index edit)}
               :localization-state localization-state
               :resource-string-converter resource-string-converter
               :state-path (conj state-path :edit :state))
        (cond-> (contains? edit :state)
          (assoc :state (:state edit))))))

(defn- display-value-text [{:keys [type] :as field} value]
  (case type
    :resource (resource/resource->proj-path value)
    :choicebox (or (->> field :options (coll/some #(when (= (first %) value) (second %))))
                   ((:to-string field str) value))
    :vec4 (->> value (e/map field-expression/format-number) (coll/join-to-string "  "))
    (str value)))

(defn- list-cell-factory [element edit-index [i v]]
  (let [edited (= edit-index i)
        ref {:fx/type fx/ext-get-ref :ref [::edit edit-index]}]
    (if edited
      (case (:type element)
        :url
        {:style {:-fx-padding 0}
         :graphic ref}

        :resource
        {:style {:-fx-padding [2 2 2 0]}
         :graphic ref}

        {:graphic ref})
      {:text (display-value-text element v)})))

(def ^:private add-message (localization/message "form.context-menu.add"))

(def ^:private remove-message (localization/message "form.context-menu.remove"))

(def ^:private prop-list-selected-indices
  (fx/make-prop
    (fx.mutator/setter
      (fn [^ListView view [selected-indices _]]
        (let [model (.getSelectionModel view)]
          (.clearSelection model)
          (when-not (coll/empty? selected-indices)
            (.selectIndices (.getSelectionModel view) (first selected-indices) (into-array Integer/TYPE (rest selected-indices)))))))
    fx.lifecycle/scalar))

(defn- list-input [{:keys [;; state
                           state
                           state-path
                           ;; value
                           value
                           on-added                         ;; [item ...]
                           on-edited                        ;; {:index int :item item}
                           on-removed                       ;; #{index ...}
                           ;; field
                           element
                           localization-key
                           localization-state]
                    :or {state {:selected-indices []}
                         value []}
                    :as field}]
  (let [{:keys [selected-indices edit]} state
        disable-add (not (form/has-default? element))
        disable-remove (coll/empty? selected-indices)
        add-event {:event-type :add-list-element
                   :value value
                   :on-added on-added
                   :state-path state-path
                   :element element
                   :localization-key localization-key}
        remove-event {:event-type :remove-list-selection
                      :on-removed on-removed
                      :state-path state-path
                      :selected-indices selected-indices}]
    {:fx/type fx.v-box/lifecycle
     :spacing 4
     :children [{:fx/type fx/ext-let-refs
                 :refs (when edit
                         {[::edit (:index edit)] (edited-list-cell-view
                                                   element
                                                   field
                                                   (get value (:index edit)))})
                 :desc {:fx/type fxui/ext-with-advance-events
                        :desc
                        {:fx/type ext-with-list-cell-factory-props
                         :props {:cell-factory (fn/partial list-cell-factory
                                                           element
                                                           (:index edit))}
                         :desc
                         {:fx/type fx.ext.list-view/with-selection-props
                          :props {:selection-mode :multiple
                                  ;; item count is used as a "refresh key", i.e.
                                  ;; it forces re-selection on item remove
                                  prop-list-selected-indices [selected-indices (count value)]
                                  :on-selected-indices-changed {:event-type :list-select
                                                                :state-path state-path}}
                          :desc
                          {:fx/type fx.list-view/lifecycle
                           :style-class ["list-view" "cljfx-form-list-view"]
                           :max-width normal-field-width
                           :items (into [] (map-indexed vector) value)
                           :editable true
                           :on-edit-start {:event-type :on-list-edit-start
                                           :state-path state-path}
                           :on-edit-cancel {:event-type :on-list-edit-cancel
                                            :state-path state-path}
                           :pref-height (+ 2                ;; top and bottom insets
                                           1                ;; bottom padding
                                           9                ;; horizontal scrollbar height
                                           (* cell-height
                                              (max (count value) 1)))
                           :fixed-cell-size cell-height
                           :context-menu {:fx/type fx.context-menu/lifecycle
                                          :items [{:fx/type fx.menu-item/lifecycle
                                                   :text (localization-state add-message)
                                                   :disable disable-add
                                                   :on-action add-event}
                                                  {:fx/type fx.menu-item/lifecycle
                                                   :text (localization-state remove-message)
                                                   :disable disable-remove
                                                   :on-action remove-event}]}}}}}}
                {:fx/type fx.h-box/lifecycle
                 :spacing 4
                 :children [{:fx/type icon-button
                             :disable disable-add
                             :on-action add-event
                             :image "icons/32/Icons_M_07_plus.png"
                             :fit-size 16}
                            {:fx/type icon-button
                             :disable disable-remove
                             :on-action remove-event
                             :image "icons/32/Icons_M_11_minus.png"
                             :fit-size 16}]}]}))

(defmethod handle-event :add-list-items [{:keys [value on-value-changed fx/event]}]
  {:dispatch (assoc on-value-changed :fx/event (coll/into-vector value event))})

(defn- keep-indices [indices coll]
  (into (coll/empty-with-meta coll)
        (keep-indexed
          (fn [i x]
            (when (indices i) x)))
        coll))

(defn- remove-indices [indices coll]
  (keep-indices (complement indices) coll))

(defmethod handle-event :remove-list-items [{:keys [value on-value-changed fx/event]}]
  {:dispatch (assoc on-value-changed :fx/event (remove-indices event value))})

(defmethod handle-event :edit-list-item [{:keys [value on-value-changed fx/event]}]
  (let [{:keys [index item]} event]
    {:dispatch (assoc on-value-changed :fx/event (assoc value index item))}))

(defmethod form-input-view :list [{:keys [value on-value-changed]
                                   :or {value []}
                                   :as field}]
  (assoc field
    :fx/type list-input
    :max-width normal-field-width
    :on-edited {:event-type :edit-list-item
                :value value
                :on-value-changed on-value-changed}
    :on-added {:event-type :add-list-items
               :value value
               :on-value-changed on-value-changed}
    :on-removed {:event-type :remove-list-items
                 :value value
                 :on-value-changed on-value-changed}))

;; endregion

;; region resource input

(defmethod handle-event :open-resource [{:keys [^Event fx/event value]}]
  {:open-resource [(.getTarget event) value]})

(defmethod handle-event :on-resource-selected [{:keys [workspace
                                                       project
                                                       filter
                                                       on-value-changed]}]
  (when-let [resource (first (resource-dialog/make workspace project {:ext filter}))]
    {:dispatch (assoc on-value-changed :fx/event resource)}))

(defmethod form-input-view :resource [{:keys [value
                                              on-value-changed
                                              filter
                                              max-width
                                              resource-string-converter]}]
  {:fx/type fx.h-box/lifecycle
   :spacing 4
   :max-width (or max-width normal-field-width)
   :children [{:fx/type text-field
               :h-box/hgrow :always
               :text-formatter {:fx/type text-formatter
                                :value-converter resource-string-converter
                                :value value
                                :on-value-changed on-value-changed}}
              {:fx/type icon-button
               :disable (not (and (resource/openable-resource? value)
                                  (resource/exists? value)))
               :image "icons/32/Icons_S_14_linkarrow.png"
               :fit-size 22
               :on-action {:event-type :open-resource
                           :value value}}
              {:fx/type icon-button
               :text "\u2026"
               :on-action {:event-type :on-resource-selected
                           :on-value-changed on-value-changed
                           :filter filter}}]})

(defmethod cell-input-view :resource [field]
  (wrap-focus-text-field (default-cell-input-view field)))

;; endregion

;; region file input

(defmethod handle-event :on-file-selected [{:keys [on-value-changed
                                                   filter
                                                   ^Event fx/event
                                                   title
                                                   in-project
                                                   workspace
                                                   localization
                                                   localization-key]}]
  (when-some [selected-file (dialogs/make-file-dialog
                              (dialog-title-text @localization localization-key title (localization/message "dialog.file.title.select"))
                              filter
                              nil
                              (fxui/event->window event))]
    (if-some [valid-file-path (absolute-or-maybe-proj-path selected-file workspace in-project)]
      {:dispatch (assoc on-value-changed :fx/event valid-file-path)}
      {:show-dialog :file-not-in-project})))

(defmethod form-input-view :file [{:keys [on-value-changed value filter title in-project localization-key]}]
  {:fx/type fx.h-box/lifecycle
   :spacing 4
   :max-width normal-field-width
   :children [{:fx/type text-field
               :h-box/hgrow :always
               :text-formatter {:fx/type text-formatter
                                :value-converter :default
                                :value value
                                :on-value-changed on-value-changed}}
              {:fx/type icon-button
               :text "\u2026"
               :on-action {:event-type :on-file-selected
                           :localization-key localization-key
                           :on-value-changed on-value-changed
                           :filter filter
                           :in-project in-project
                           :title title}}]})

;; endregion

;; region directory input

(defmethod handle-event :on-directory-selected [{:keys [on-value-changed title fx/event in-project workspace localization localization-key]}]
  (when-some [selected-directory (dialogs/make-directory-dialog
                                   (dialog-title-text @localization localization-key title (localization/message "dialog.directory.title.select"))
                                   nil
                                   (fxui/event->window event))]
    (if-some [valid-directory-path (absolute-or-maybe-proj-path selected-directory workspace in-project)]
      {:dispatch (assoc on-value-changed :fx/event valid-directory-path)}
      {:show-dialog :directory-not-in-project})))

(defmethod form-input-view :directory [{:keys [on-value-changed value title in-project localization-key]}]
  {:fx/type fx.h-box/lifecycle
   :spacing 4
   :max-width normal-field-width
   :children [{:fx/type text-field
               :h-box/hgrow :always
               :text-formatter {:fx/type text-formatter
                                :value-converter :default
                                :value value
                                :on-value-changed on-value-changed}}
              {:fx/type icon-button
               :text "\u2026"
               :on-action {:event-type :on-directory-selected
                           :localization-key localization-key
                           :on-value-changed on-value-changed
                           :in-project in-project
                           :title title}}]})

;; endregion

;; region table input

(defmethod handle-event :on-table-edit-start [{:keys [^TableColumn$CellEditEvent fx/event
                                                      column-path
                                                      ui-state
                                                      state-path]}]
  (let [index (.getRowValue event)]
    {:set-ui-state (update-in ui-state
                              (conj state-path :edit)
                              (fn [edit]
                                (if (and (= (:index edit) index)
                                         (= (:path edit) column-path))
                                  edit
                                  {:index index
                                   :path column-path
                                   :table (.getTableView event)})))}))

(defn- value-with-edit [value edit]
  (let [edit-path (into [(:index edit)] (:path edit))]
    (assoc-in value edit-path (:value edit))))

(defmethod handle-event :on-table-edit-cancel [{:keys [value
                                                       on-value-changed
                                                       ui-state
                                                       state-path]}]
  (let [edit (get-in ui-state (conj state-path :edit))]
    (cond-> [[:set-ui-state (update-in ui-state state-path dissoc :edit)]]

      (some? (:value edit))
      (conj [:dispatch (assoc on-value-changed :fx/event (value-with-edit value edit))]))))

(defmethod handle-event :commit-table-edit [{:keys [fx/event
                                                    edit-path
                                                    ui-state
                                                    state-path
                                                    value
                                                    on-value-changed]}]
  (.edit ^TableView (get-in ui-state (conj state-path :edit :table)) -1 nil)
  {:dispatch (assoc on-value-changed :fx/event (assoc-in value edit-path event))})

(defmethod handle-event :keep-table-edit [{:keys [ui-state state-path fx/event]}]
  (let [state (get-in ui-state state-path)]
    (when (contains? state :edit)
      {:set-ui-state (assoc-in ui-state (conj state-path :edit :value) event)})))

(defmethod handle-event :cancel-table-edit [{:keys [^KeyEvent fx/event
                                                    ui-state
                                                    state-path]}]
  (when-let [^Cell cell (ui/closest-node-of-type Cell (.getTarget event))]
    [[:set-ui-state (update-in ui-state state-path dissoc :edit)]
     [:cancel-edit cell]]))

(defmethod handle-event :on-table-element-added [{:keys [ui-state
                                                         state-path
                                                         value
                                                         on-value-changed
                                                         element]}]
  (let [new-value (util/conjv value element)]
    [[:dispatch (assoc on-value-changed :fx/event new-value)]
     [:set-ui-state (assoc-in ui-state
                              (conj state-path :selected-indices)
                              [(dec (count new-value))])]]))

(defmethod handle-event :remove-table-selection [{:keys [value
                                                         on-value-changed
                                                         ui-state
                                                         state-path]}]
  (let [{:keys [selected-indices edit] :as state} (get-in ui-state state-path)
        selected-indices (set selected-indices)
        new-value (remove-indices selected-indices value)]
    ;; When we remove a row that has been edited, JavaFX will commit the edit.
    ;; However, by that point, the state will have already changed to a new
    ;; state without the item that was deleted. This can result in either
    ;; creating a new row with only one field set (if the deleted row was the
    ;; last), or applying the edit to the next row after the deleted row (if it
    ;; wasn't the last). Cancelling the edit here solves the issue.
    (when edit
      (.edit ^TableView (:table edit) -1 nil))
    [[:dispatch (assoc on-value-changed :fx/event new-value)]
     [:set-ui-state (assoc-in ui-state state-path (-> state
                                                      (assoc :selected-indices [])
                                                      (dissoc :edit)))]]))

(defmethod handle-event :table-select [{:keys [ui-state state-path fx/event]}]
  {:set-ui-state (assoc-in ui-state (conj state-path :selected-indices) event)})

(def ^:private prop-table-indices
  ;; The table owns a sorted view of the source indices. Cell edits leave the
  ;; items intact, and clearing the sort restores the source order.
  (fx/make-prop
    (fx.mutator/observable-list
      (fn table-source-indices [^TableView table]
        (let [items (.getItems table)]
          (if (instance? SortedList items)
            (.getSource ^SortedList items)
            (let [source (FXCollections/observableArrayList)
                  sorted-items (SortedList. source)]
              (.bind (.comparatorProperty sorted-items) (.comparatorProperty table))
              (.setItems table sorted-items)
              source)))))
    fx.lifecycle/scalar))

(def ^:private prop-on-table-mouse-pressed
  (fxui/make-event-filter-prop MouseEvent/MOUSE_PRESSED))

(defn- commit-text-before-table-sort [^MouseEvent event]
  (when (= MouseButton/PRIMARY (.getButton event))
    (let [^TableColumnHeader header
          (ui/closest-node-of-type TableColumnHeader (.getTarget event))

          ^TableColumn column (some-> header .getTableColumn)]
      (when (some-> column .isSortable)
        (let [table (.getTableView column)
              focus-owner (.getFocusOwner (.getScene table))]
          ;; JavaFX moves focus to the table on press and sorts on release.
          (when (and (instance? TextField focus-owner)
                     (identical? table (ui/closest-node-of-type TableView focus-owner)))
            (.commitValue ^TextField focus-owner)))))))

(defn- edited-table-cell-view [column
                               {:keys [value
                                       on-value-changed
                                       state-path
                                       state
                                       localization-state
                                       resource-string-converter]
                                :or {value []}}
                               item]
  (let [{:keys [edit]} state
        edit-path (into [(:index edit)] (:path column))
        input-state-path (conj state-path :edit :state)]
    (-> column
        (assoc :fx/type cell-input-view
               :value item
               :max-width normal-field-width
               :on-value-changed {:event-type :keep-table-edit
                                  :state-path state-path}
               :on-cancel {:event-type :cancel-table-edit
                           :state-path state-path}
               :on-commit {:event-type :commit-table-edit
                           :edit-path edit-path
                           :state-path state-path
                           :value value
                           :on-value-changed on-value-changed}
               :localization-state localization-state
               :resource-string-converter resource-string-converter
               :state-path input-state-path)
        (cond-> (contains? edit :state)
          (assoc :state (:state edit))))))

(defn- table-cell-factory [{:keys [path type] :as column} rows edit index]
  (let [edited
        (and (= index (:index edit))
             (= path (:path edit)))

        ref {:fx/type fx/ext-get-ref :ref [::edit (:index edit) (:path edit)]}]
    (if edited
      (-> type
          (case
            :choicebox {:style {:-fx-padding -2}}
            :vec4 {:style {:-fx-padding "-2 0 0 0"}}
            (:integer :number :string) {:style {:-fx-padding -1}}
            :resource {:style {:-fx-padding [0 2 2 0]}}
            {})
          (assoc :graphic ref))
      (let [cell-value (get-in (get rows index) path)]
        (case type
          (:integer :number) {:text (field-expression/format-number cell-value)
                              :alignment :center-right}
          {:text (display-value-text column cell-value)})))))

(defn- get-label-text [localization-state {:keys [localization-key label title]}]
  (let [fallback (or label title)]
    (if localization-key
      (let [label-key (str "form.label." localization-key)]
        (if (localization/defines-message-key? localization-state label-key)
          (localization-state (localization/message label-key))
          fallback))
      fallback)))

(defn- get-help-text [localization-state {:keys [localization-key help]}]
  (let [help (coll/not-empty help)]
    (if localization-key
      (let [help-key (str "form.help." localization-key)]
        (if (localization/defines-message-key? localization-state help-key)
          (localization-state (localization/message help-key))
          help))
      help)))

;; Value equality keeps the comparator stable until the displayed text changes,
;; so renders during an edit do not trigger sorting.
(defonce/record TableColumnComparator [sort-values]
  Comparator
  (compare [_ left-index right-index]
    (.compare String/CASE_INSENSITIVE_ORDER
              (get sort-values left-index "")
              (get sort-values right-index ""))))

(defn- table-column [{:keys [path type sortable] :as column}
                     {:keys [state state-path value on-value-changed localization-state]
                      :or {value []}}]
  (let [{:keys [edit]} state

        comparator
        (if-not sortable
          TableColumn/DEFAULT_COMPARATOR
          (->TableColumnComparator
            (mapv (fn [row] (str (display-value-text column (get-in row path))))
                  value)))]
    {:fx/type fx.table-column/lifecycle
     :reorderable false
     :sortable (boolean sortable)
     :comparator comparator
     :min-width (cond
                  (and (= :vec4 type)
                       (= path (:path edit)))
                  235

                  (and (= :resource type)
                       (= path (:path edit)))
                  235

                  :else
                  80)
     :on-edit-start {:event-type :on-table-edit-start
                     :state-path state-path
                     :column-path path}
     :on-edit-cancel {:event-type :on-table-edit-cancel
                      :value value
                      :on-value-changed on-value-changed
                      :state-path state-path}
     :text (get-label-text localization-state column)
     :cell-value-factory identity
     :cell-factory {:fx/cell-type fx.table-cell/lifecycle
                    :describe (fn/partial table-cell-factory column value (dissoc edit :value))}}))

(def custom-table-resize-policy
  (reify Callback
    (call [_ resize-features]
      (let [^TableView$ResizeFeatures resize-features resize-features
            ^TableColumn resized-column (.getColumn resize-features)
            delta (.getDelta resize-features)
            ^TableView table (.getTable resize-features)
            columns (.getColumns table)
            total-width (.getWidth table)
            ^TableColumn last-column (last columns)]
        (when resized-column
          (let [new-width (max (.getMinWidth resized-column) (+ (.getPrefWidth resized-column) delta))]
            (.setPrefWidth resized-column new-width)))
        (when (and last-column (not= resized-column last-column))
          (let [used-width (reduce + (map #(.getWidth ^TableColumn %) (butlast columns)))
                remaining-width (- total-width used-width (* 2 (.size columns)))]
            (.setPrefWidth last-column (max (.getMinWidth last-column) remaining-width))))
        true))))

(defmethod form-input-view :table [{:keys [value
                                           on-value-changed
                                           columns
                                           state
                                           state-path
                                           localization-state]
                                    :or {value []}
                                    :as field}]
  (let [{:keys [selected-indices edit]} state
        disable-remove (coll/empty? selected-indices)
        default-row (form/table-row-defaults field)
        disable-add (nil? default-row)
        on-added {:event-type :on-table-element-added
                  :value value
                  :on-value-changed on-value-changed
                  :state-path state-path
                  :element default-row}
        on-removed {:event-type :remove-table-selection
                    :value value
                    :on-value-changed on-value-changed
                    :state-path state-path}]
    {:fx/type fx/ext-let-refs
     :refs (when edit
             (let [i (:index edit)
                   path (:path edit)
                   edited-column (coll/first-where #(= path (:path %)) columns)
                   edited-value (or (:value edit)
                                    (get-in value (into [i] path)))]
               {[::edit i path] (edited-table-cell-view edited-column field edited-value)}))
     :desc {:fx/type fx.v-box/lifecycle
            :spacing 4
            :children [{:fx/type fx.stack-pane/lifecycle
                        :style-class "cljfx-table-view-wrapper"
                        :children
                        [{:fx/type fxui/ext-with-advance-events
                          :desc {:fx/type fx.ext.table-view/with-selection-props
                                 :props {:selection-mode :multiple
                                         :selected-items (vec selected-indices)
                                         :on-selected-items-changed {:event-type :table-select
                                                                     :state-path state-path}}
                                 :desc {:fx/type fx.table-view/lifecycle
                                        :style-class ["table-view" "cljfx-table-view"]
                                        :editable true
                                        :fixed-cell-size line-height
                                        :pref-height (+ line-height ;; header
                                                        2   ;; insets
                                                        9   ;; bottom scrollbar
                                                        (* line-height
                                                           (max 1 (count value))))
                                        :column-resize-policy custom-table-resize-policy
                                        :columns (mapv #(table-column % field)
                                                       columns)
                                        prop-table-indices (range (count value))
                                        prop-on-table-mouse-pressed commit-text-before-table-sort
                                        :context-menu {:fx/type fx.context-menu/lifecycle
                                                       :items [{:fx/type fx.menu-item/lifecycle
                                                                :text (localization-state add-message)
                                                                :disable disable-add
                                                                :on-action on-added}
                                                               {:fx/type fx.menu-item/lifecycle
                                                                :text (localization-state remove-message)
                                                                :disable disable-remove
                                                                :on-action on-removed}]}}}}]}
                       {:fx/type fx.h-box/lifecycle
                        :spacing 4
                        :children [{:fx/type icon-button
                                    :disable disable-add
                                    :on-action on-added
                                    :image "icons/32/Icons_M_07_plus.png"
                                    :fit-size 16}
                                   {:fx/type icon-button
                                    :disable disable-remove
                                    :on-action on-removed
                                    :image "icons/32/Icons_M_11_minus.png"
                                    :fit-size 16}]}]}}))

;; endregion

;; region 2panel-input

(defmethod handle-event :2panel-key-added [{:keys [value
                                                   on-value-changed
                                                   on-add
                                                   key-path
                                                   default-row
                                                   fx/event]}]
  (let [new-value (coll/into-vector
                    value
                    (map #(assoc-in default-row key-path %))
                    event)]
    (if on-add
      (do (on-add) nil)
      {:dispatch (assoc on-value-changed :fx/event new-value)})))

(defmethod handle-event :2panel-key-edited [{:keys [value on-value-changed key-path set]
                                             {:keys [index item]} :fx/event}]
  (if set
    (do (set (get value index) key-path item) nil)
    (let [new-value (assoc-in value (into [index] key-path) item)]
      {:dispatch (assoc on-value-changed :fx/event new-value)})))

(defmethod handle-event :2panel-key-removed [{:keys [value
                                                     on-value-changed
                                                     fx/event
                                                     on-remove]}]
  (if on-remove
    (do (on-remove (keep-indices event value)) nil)
    {:dispatch (assoc on-value-changed :fx/event (remove-indices event value))}))

(defmethod handle-event :2panel-value-set [{:keys [value
                                                   index
                                                   value-path
                                                   on-value-changed
                                                   fx/event
                                                   set]}]
  (if set
    (do (set (get value index) value-path event) nil)
    (let [new-value (assoc-in value (into [index] value-path) event)]
      {:dispatch (assoc on-value-changed :fx/event new-value)})))

(defmethod handle-event :2panel-value-clear [{:keys [value
                                                     index
                                                     value-path
                                                     on-value-changed
                                                     set]}]
  (if set
    (do (set (get value index) value-path nil) nil)
    (let [path (into [index] value-path)
          new-value (update-in value (butlast path) dissoc (last path))]
      {:dispatch (assoc on-value-changed :fx/event new-value)})))

(defn- request-field-focus [state index path]
  (-> state
      (assoc :selected-indices [index])
      (assoc :focus-request {:path path
                             :n (inc (:focus-request-seq state 0))})
      (update :focus-request-seq (fnil inc 0))))

(defmethod handle-event :2panel-focus-applied [{:keys [state-path focus-request ui-state]}]
  (let [request-path (conj state-path :focus-request)]
    (when (= focus-request (get-in ui-state request-path))
      {:set-ui-state (update-in ui-state state-path dissoc :focus-request)})))

(defmethod handle-event :2panel-summary-added [{:keys [value default-row key-path on-value-changed state-path ui-state]}]
  (let [new-value (conj (vec value) default-row)]
    [[:dispatch (assoc on-value-changed :fx/event new-value)]
     [:set-ui-state (update-in ui-state state-path request-field-focus (dec (count new-value)) key-path)]]))

(defmethod handle-event :2panel-summary-cell-clicked [{:keys [index path state-path ui-state fx/event]}]
  (when (= 2 (.getClickCount ^MouseEvent event))
    {:set-ui-state (update-in ui-state state-path request-field-focus index path)}))

(defmethod handle-event :2panel-summary-removed [{:keys [value selected-index on-value-changed state-path ui-state]}]
  (let [new-value (remove-indices #{selected-index} value)
        next-index (min selected-index (dec (count new-value)))]
    [[:dispatch (assoc on-value-changed :fx/event new-value)]
     [:set-ui-state (assoc-in ui-state (conj state-path :selected-indices)
                              (if (neg? next-index) [] [next-index]))]]))

(def ^:private prop-table-selected-indices
  ;; Replacing the table items clears its selection, so the items are part of
  ;; the value to force re-selection when they change.
  (fx/make-prop
    (fx.mutator/setter
      (fn [^TableView view [selected-indices _]]
        (let [model (.getSelectionModel view)]
          (when (not= selected-indices (vec (.getSelectedIndices model)))
            (.clearSelection model)
            (when-not (coll/empty? selected-indices)
              (.selectIndices model (first selected-indices) (into-array Integer/TYPE (rest selected-indices))))))))
    fx.lifecycle/scalar))

(def ^:private ext-with-focus-request-props
  ;; Focuses the node whenever the request token changes. The grid cell is set
  ;; here because form-input-view drops :grid-pane/* props.
  (fx/make-ext-with-props
    {:grid-pane-row (fx/make-prop
                      (fx.mutator/setter #(GridPane/setRowIndex %1 (some-> %2 int)))
                      fx.lifecycle/scalar)
     :grid-pane-column (fx/make-prop
                         (fx.mutator/setter #(GridPane/setColumnIndex %1 (some-> %2 int)))
                         fx.lifecycle/scalar)
     :focus-request (fx/make-prop
                      (fx.mutator/setter
                        (fn [^Node node [token map-event-handler state-path]]
                          (when token
                            ;; Composite inputs focus their first control.
                            (let [target (or (.lookup node ".text-field") node)]
                              ;; cljfx ignores event handlers during a render, so focusing here
                              ;; would skip the handler that opens choice boxes. fx/run-later and
                              ;; ui/run-later keep the render's bindings, so use plain runLater.
                              (ui/do-run-later #(fxui/focus-when-on-scene! target))
                              (fx/run-later
                                (map-event-handler {:event-type :2panel-focus-applied
                                                    :state-path state-path
                                                    :focus-request token}))))))
                      fx.lifecycle/scalar)}))

(ui/defc focus-request-input-view
  {:compose [{:fx/type fxui/ext-map-event-handler}]}
  [{:keys [desc row focus-request state-path map-event-handler]}]
  {:fx/type ext-with-focus-request-props
   :props {:grid-pane-row row
           :grid-pane-column 2
           :focus-request (when focus-request [focus-request map-event-handler state-path])}
   :desc desc})

(defn- summary-table-cell-description [column state-path item-field-paths [index item]]
  (if (nil? item)
    {:text ""}
    (let [value (if-let [value-fn (:value-fn column)]
                  (value-fn item)
                  (get-in item (:path column)))
          label (if (some? value) (display-value-text column value) "")]
      (cond-> {:text label}
        ;; Only cells with a matching detail field can request focus.
        (contains? (item-field-paths item) (:path column))
        (assoc :on-mouse-clicked {:event-type :2panel-summary-cell-clicked
                                  :index index
                                  :path (:path column)
                                  :state-path state-path})

        (not (string/blank? label))
        (assoc :tooltip {:fx/type fx.tooltip/lifecycle :text label})))))

(defn- summary-table-input [{:keys [value summary-columns full-width localization-state state-path state
                                    on-value-changed default-row key-path item-field-paths]}]
  (let [selected-index (-> state :selected-indices util/only)
        add-event {:event-type :2panel-summary-added
                   :value value
                   :default-row default-row
                   :key-path key-path
                   :on-value-changed on-value-changed
                   :state-path state-path}
        remove-event {:event-type :2panel-summary-removed
                      :value value
                      :selected-index selected-index
                      :on-value-changed on-value-changed
                      :state-path state-path}]
    ;; Returns [table buttons] so the caller can lay them out separately.
    [{:fx/type fx.stack-pane/lifecycle
      :style-class "cljfx-table-view-wrapper"
      :children [{:fx/type fxui/ext-with-advance-events
                  :desc {:fx/type fx.ext.table-view/with-selection-props
                         :props {:selection-mode :single
                                 prop-table-selected-indices [(vec (:selected-indices state)) value]
                                 :on-selected-indices-changed {:event-type :table-select
                                                               :state-path state-path}}
                         :desc {:fx/type fx.table-view/lifecycle
                                :style-class ["table-view" "cljfx-table-view"]
                                :editable false
                                :max-width (if full-width ##Inf large-field-width)
                                :pref-width 400
                                :fixed-cell-size line-height
                                :pref-height (+ line-height 11 (* line-height (max 1 (count value))))
                                :column-resize-policy custom-table-resize-policy
                                :columns (mapv (fn [column]
                                                 {:fx/type fx.table-column/lifecycle
                                                  :reorderable false
                                                  :sortable false
                                                  :min-width 60
                                                  :pref-width (:pref-width column 100)
                                                  :text (get-label-text localization-state column)
                                                  :cell-value-factory (fn [[index item]] [index item])
                                                  ;; The :describe form lets cells dispatch map events.
                                                  :cell-factory
                                                  {:fx/cell-type :table-cell
                                                   :describe (fn/partial summary-table-cell-description
                                                                         column state-path item-field-paths)}})
                                               summary-columns)
                                :items (into [] (map-indexed vector) value)
                                :context-menu {:fx/type fx.context-menu/lifecycle
                                               :items [{:fx/type fx.menu-item/lifecycle
                                                        :text (localization-state add-message)
                                                        :disable (nil? default-row)
                                                        :on-action add-event}
                                                       {:fx/type fx.menu-item/lifecycle
                                                        :text (localization-state remove-message)
                                                        :disable (nil? selected-index)
                                                        :on-action remove-event}]}}}}]}
     {:fx/type fx.h-box/lifecycle
      :spacing 4
      :children [{:fx/type icon-button
                  :disable (nil? default-row)
                  :on-action add-event
                  :image "icons/32/Icons_M_07_plus.png"
                  :fit-size 16}
                 {:fx/type icon-button
                  :disable (nil? selected-index)
                  :on-action remove-event
                  :image "icons/32/Icons_M_11_minus.png"
                  :fit-size 16}]}]))

(defn- selected-item-field-views
  "Returns the label, optional reset button and input descs for a field of the
  selected item in a 2panel field."
  [{:keys [value on-value-changed state state-path resource-string-converter localization-state project] :as panel-field}
   selected-index
   field]
  (let [fn-setter (:set panel-field)
        field-path (into [selected-index] (:path field))
        field-value (get-in value field-path ::no-value)
        field-state-path (conj state-path :val selected-index (:path field))
        field-state (get-in state [:val selected-index (:path field)] ::no-value)
        help-text (get-help-text localization-state field)]
    {:label-view (cond-> {:fx/type fx.label/lifecycle
                          :grid-pane/column 0
                          :grid-pane/margin {:top 5}
                          :opacity 0.6
                          :text (get-label-text localization-state field)}
                   help-text
                   (fxui/apply-tooltip
                     {:fx/type fxui/tooltip
                      :content-display :graphic-only
                      :style {:-fx-padding 0}
                      :graphic {:fx/type markdown-view/view
                                :content help-text
                                :max-width 350.0
                                :project project}}))
     :reset-button (when (and (form/optional-field? field)
                              (not= field-value ::no-value))
                     {:fx/type icon-button
                      :grid-pane/column 1
                      :image "icons/32/Icons_S_02_Reset.png"
                      :on-action {:event-type :2panel-value-clear
                                  :index selected-index
                                  :value-path (:path field)
                                  :set fn-setter
                                  :value value
                                  :on-value-changed on-value-changed}})
     :input-view (cond->
                   (assoc field :fx/type form-input-view
                          :value (if (= ::no-value field-value)
                                   (form/field-default field)
                                   field-value)
                          :on-value-changed {:event-type :2panel-value-set
                                             :index selected-index
                                             :value-path (:path field)
                                             :value value
                                             :set fn-setter
                                             :on-value-changed on-value-changed}
                          :state-path field-state-path
                          :localization-state localization-state
                          :project project
                          :resource-string-converter resource-string-converter)
                   (not= ::no-value field-state)
                   (assoc :state field-state))}))

(defmethod form-input-view :2panel [{:keys [value
                                            on-value-changed
                                            state
                                            state-path
                                            panel-key
                                            resource-string-converter
                                            localization-state]
                                     :as field}]
  (let [indented-label-column-width 150
        default-row (form/two-panel-defaults field)
        key-path (:path panel-key)
        state (cond-> state (not (coll/empty? value)) (update :key update :selected-indices #(if (coll/empty? %) [0] %)))
        selected-index (-> state :key :selected-indices util/only)
        fn-setter (:set field)

        item-list
        (cond-> {:fx/type list-input
                 :value (mapv #(get-in % key-path) value)
                 :on-added {:event-type :2panel-key-added
                            :value value
                            :on-value-changed on-value-changed
                            :key-path key-path
                            :default-row default-row
                            :on-add (:on-add field)}
                 :on-edited {:event-type :2panel-key-edited
                             :value value
                             :on-value-changed on-value-changed
                             :set fn-setter
                             :key-path key-path}
                 :on-removed {:event-type :2panel-key-removed
                              :value value
                              :on-value-changed on-value-changed
                              :on-remove (:on-remove field)}
                 :state-path (conj state-path :key)
                 :element panel-key
                 :localization-state localization-state
                 :resource-string-converter resource-string-converter}

          (contains? state :key)
          (assoc :state (:key state)))

        selected-item-fields
        (when selected-index
          {:fx/type fx.v-box/lifecycle
           :spacing line-spacing
           :children
           (into []
                 (comp
                   (mapcat :fields)
                   (map
                     (fn [item-field]
                       (let [{:keys [label-view reset-button input-view]} (selected-item-field-views field selected-index item-field)]
                         {:fx/type fx.stack-pane/lifecycle
                          :alignment :center-left
                          :children
                          [{:fx/type fx.grid-pane/lifecycle
                            :column-constraints [{:fx/type fx.column-constraints/lifecycle
                                                  :hgrow :always}
                                                 {:fx/type fx.column-constraints/lifecycle
                                                  :hgrow :never
                                                  :min-width line-height
                                                  :max-width line-height}]
                            :max-width indented-label-column-width
                            :min-height line-height
                            :hgap 4
                            :translate-x (- -5.0 indented-label-column-width)
                            :children (cond-> [label-view]
                                        reset-button (conj reset-button))}
                           input-view]}))))
                 (:sections
                   (if-some [panel-form-fn (:panel-form-fn field)]
                     (let [selected-item (get value selected-index ::no-value)]
                       (when (not= ::no-value selected-item)
                         (panel-form-fn selected-item)))
                     (:panel-form field))))})]

    {:fx/type fx.v-box/lifecycle
     :disable (boolean (:disable field))
     ;; Allow hovering labels translated outside their input panes.
     :pick-on-bounds false
     :spacing line-spacing
     :children (if selected-item-fields
                 [item-list selected-item-fields]
                 [item-list])}))

(defn- two-panel-item-field-paths [key-path panel-form-fn panel-form item]
  (into #{key-path}
        (comp (mapcat :fields) (map :path))
        (:sections (if panel-form-fn
                     (panel-form-fn item)
                     panel-form))))

(defmethod form-input-view :table-2panel [{:keys [value on-value-changed state state-path panel-key summary-columns full-width localization-state] :as field}]
  (let [default-row (form/two-panel-defaults field)
        state (cond-> state (not (coll/empty? value)) (update :key update :selected-indices #(if (coll/empty? %) [0] %)))
        selected-index (-> state :key :selected-indices util/only)
        focus-request (get-in state [:key :focus-request])

        [table buttons]
        (summary-table-input {:value value
                              :summary-columns (into [panel-key] summary-columns)
                              :full-width full-width
                              :localization-state localization-state
                              :state-path (conj state-path :key)
                              :state (:key state)
                              :on-value-changed on-value-changed
                              :default-row default-row
                              :key-path (:path panel-key)
                              :item-field-paths (fn/partial two-panel-item-field-paths
                                                            (:path panel-key)
                                                            (:panel-form-fn field)
                                                            (:panel-form field))})

        selected-item-fields
        (when selected-index
          (let [item-fields (into []
                                  (mapcat :fields)
                                  (-> (if-let [panel-form-fn (:panel-form-fn field)]
                                        (let [selected-item (get value selected-index ::no-value)]
                                          (when (not= ::no-value selected-item)
                                            (panel-form-fn selected-item)))
                                        (:panel-form field))
                                      :sections
                                      (update-in [0 :fields] #(into [panel-key] %))))
                reset-column-width (if (coll/any? form/optional-field? item-fields) line-height 0)]
            ;; One grid for all rows, so the label column fits the widest label.
            {:fx/type fx.grid-pane/lifecycle
             :min-width 375
             :hgap 8
             :vgap line-spacing
             :column-constraints [{:fx/type fx.column-constraints/lifecycle
                                   :min-width :use-pref-size}
                                  {:fx/type fx.column-constraints/lifecycle
                                   :min-width reset-column-width
                                   :max-width reset-column-width}
                                  {:fx/type fx.column-constraints/lifecycle
                                   :hgrow :always}]
             :children
             (into []
                   (comp
                     (map-indexed
                       (fn [row item-field]
                         (let [{:keys [label-view reset-button input-view]} (selected-item-field-views field selected-index item-field)
                               field-focus-request (when (= (:path item-field) (:path focus-request))
                                                     focus-request)]
                           (cond-> [(assoc label-view :grid-pane/row row)
                                    {:fx/type focus-request-input-view
                                     :row row
                                     :focus-request field-focus-request
                                     :state-path (conj state-path :key)
                                     :desc (cond-> input-view
                                             (= :choicebox (:type item-field))
                                             (assoc :pref-width 240
                                                    :show-on-focus field-focus-request))}]
                             reset-button (conj (assoc reset-button :grid-pane/row row))))))
                     cat)
                   item-fields)}))]

    {:fx/type fx.v-box/lifecycle
     :spacing 4
     :children
     [{:fx/type fx.split-pane/lifecycle
       :style-class ["split-pane" "cljfx-form-summary-split"]
       :divider-positions [0.62]
       :items [(assoc table :min-width 200)
               {:fx/type fx.scroll-pane/lifecycle
                :style-class "cljfx-form-detail-panel"
                :fit-to-width true
                :fit-to-height true
                :vbar-policy :never
                :min-viewport-height 1
                :min-width 160
                :content {:fx/type fx.v-box/lifecycle
                          :padding 10
                          :spacing line-spacing
                          :children (if selected-item-fields
                                      [selected-item-fields]
                                      [{:fx/type fx.label/lifecycle
                                        :opacity 0.6
                                        :text (localization-state
                                                (localization/message
                                                  (if (coll/empty? value)
                                                    "form.table-2panel.add-row"
                                                    "form.table-2panel.select-row")))}])}}]}
      buttons]}))

;; endregion

(defn- make-row [values ui-state resource-string-converter row field localization-state project]
  (let [{:keys [path visible full-width]} field
        value (get values path ::no-value)
        state-path [:components path]
        state (get-in ui-state state-path ::no-value)
        error (settings/get-setting-error
                (when-not (= value ::no-value) value)
                field
                :build-targets)
        help-text (get-help-text localization-state field)]
    (cond-> []
      (not full-width)
      (conj (cond->
              {:fx/type fx.label/lifecycle
               :fx/key [:label path]
               :grid-pane/row row
               :grid-pane/column 0
               :grid-pane/valignment :top
               :grid-pane/margin {:top 5}
               :visible visible
               :managed visible
               :alignment :top-left
               :text (get-label-text localization-state field)}
              help-text
              (fxui/apply-tooltip
                {:fx/type fxui/tooltip
                 :content-display :graphic-only
                 :style {:-fx-padding 0}
                 :graphic {:fx/type markdown-view/view
                           :content help-text
                           :max-width 350.0
                           :project project}})))
      (and (form/optional-field? field)
           (not= value ::no-value))
      (conj {:fx/type icon-button
             :fx/key [:clear path]
             :grid-pane/row row
             :grid-pane/column 1
             :grid-pane/valignment :top
             :grid-pane/halignment :right
             :visible visible
             :managed visible
             :image "icons/32/Icons_S_02_Reset.png"
             :on-action {:event-type :clear
                         :path path}})

      :always
      (conj (cond-> {:fx/type fx.v-box/lifecycle
                     :fx/key [:control path]
                     :style-class (case (:severity error)
                                    :fatal ["cljfx-form-error"]
                                    :warning ["cljfx-form-warning"]
                                    [])
                     :grid-pane/row row
                     :grid-pane/column (if full-width 0 2)
                     :visible visible
                     :managed visible
                     :min-height line-height
                     :alignment :center-left
                     :children [(cond-> field
                                  :always
                                  (assoc :fx/type form-input-view
                                         :localization-state localization-state
                                         :project project
                                         :resource-string-converter resource-string-converter
                                         :value (if (= ::no-value value)
                                                  (form/field-default field)
                                                  value)
                                         :on-value-changed {:event-type :set
                                                            :path path}
                                         :state-path state-path)

                                  (not= ::no-value state)
                                  (assoc :state state))]}
              full-width
              (assoc :grid-pane/column-span 3
                     :grid-pane/hgrow :always))))))

(defn- section-view [{:keys [title title-style-class help help-icon fields values ui-state resource-string-converter visible localization-state project]}]
  (let [title-view {:fx/type fx.label/lifecycle
                    :style-class (cond-> ["label" "cljfx-form-title"]
                                   title-style-class (conj title-style-class))
                    :text title}]
    {:fx/type fx.v-box/lifecycle
     :visible visible
     :managed visible
     :children (cond-> []

                 :always
                 (conj (if (and help help-icon)
                         {:fx/type fx.h-box/lifecycle
                          :spacing 6
                          :alignment :center-left
                          :children [title-view
                                     (fxui/apply-tooltip
                                       {:fx/type fx.label/lifecycle
                                        :style-class ["label" "cljfx-form-help-icon"]
                                        :graphic {:fx/type fxui/icon-graphic
                                                  :type :icon/circle-question
                                                  :size 14}}
                                       {:fx/type fxui/tooltip
                                        :content-display :graphic-only
                                        :style {:-fx-padding 0}
                                        :graphic {:fx/type markdown-view/view
                                                  :content help
                                                  :max-width 350.0
                                                  :project project}})]}
                         title-view))

                 (and help (not help-icon))
                 (conj {:fx/type fx.label/lifecycle :text help})

                 :always
                 (conj {:fx/type fx.grid-pane/lifecycle
                        :style-class "cljfx-form-fields"
                        :vgap line-spacing
                        :column-constraints [{:fx/type fx.column-constraints/lifecycle
                                              :min-width 150
                                              :max-width 150}
                                             {:fx/type fx.column-constraints/lifecycle
                                              :min-width line-height
                                              :max-width line-height}
                                             {:fx/type fx.column-constraints/lifecycle
                                              :hgrow :always
                                              :min-width 200
                                              :max-width large-field-width}]
                        :children (first
                                    (reduce
                                      (fn [[acc row] field]
                                        [(into acc (make-row values
                                                             ui-state
                                                             resource-string-converter
                                                             row
                                                             field
                                                             localization-state
                                                             project))
                                         (if (:visible field) (inc row) row)])
                                      [[] 0]
                                      fields))}))}))

;; region filtering

(defmulti filterable-strings :type)

(defmethod filterable-strings :default [{:keys [value]}]
  (when (some? value)
    [(str value)]))

(defmethod filterable-strings :boolean [_]
  [])

(defmethod filterable-strings :list [{:keys [value] :as field}]
  (eduction
    (map #(assoc (:element field) :value %))
    (mapcat filterable-strings)
    value))

(defmethod filterable-strings :resource [{:keys [value]}]
  [(resource/resource->proj-path value)])

(defmethod filterable-strings :choicebox [{:keys [value] :as field}]
  (when (some? value)
    [((:to-string field str) value)]))

(defn- annotate-field [field values filter-term section-visible localization-state]
  (let [value (get values (:path field) ::no-value)
        visible (and (or section-visible
                         (text-util/includes-ignore-case? (get-label-text localization-state field) filter-term)
                         (coll/any? #(text-util/includes-ignore-case? % filter-term)
                                    (filterable-strings
                                      (assoc field :value (if (= value ::no-value)
                                                            (form/field-default field)
                                                            value)))))
                     (or (not (:deprecated field))
                         (some? (settings/get-setting-error
                                  (if (= value ::no-value) nil value)
                                  field
                                  :build-targets))))]
    (assoc field :visible visible)))

(defn- annotate-section [{:keys [fields] :as section} values filter-term localization-state]
  (let [title (get-label-text localization-state section)
        help (get-help-text localization-state section)
        visible (or (text-util/includes-ignore-case? title filter-term)
                    (and (some? help)
                         (text-util/includes-ignore-case? help filter-term)))
        fields (into []
                     (comp
                       (remove :hidden)
                       (map #(annotate-field % values filter-term visible localization-state)))
                     fields)]
    (-> section
        (assoc :visible (coll/any? :visible fields)
               :title title
               :fields fields)
        (cond-> help (assoc :help help)))))

(defmethod handle-event :filter-text-changed [{:keys [ui-state fx/event]}]
  {:set-ui-state (assoc ui-state :filter-term event)})

(defmethod handle-event :filter-key-pressed [{:keys [^KeyEvent fx/event ui-state]}]
  (when (= KeyCode/ESCAPE (.getCode event))
    {:set-ui-state (assoc ui-state :filter-term "")}))

(defmethod handle-event :navigate-sections [{:keys [fx/event ui-state sections selected-section-title]}]
  (when (instance? KeyEvent event)
    (let [^KeyEvent event event]
      (when (= KeyEvent/KEY_PRESSED (.getEventType event))
        (condp = (.getCode event)
          KeyCode/DOWN
          (do (.consume event)
              (when-let [next-section (->> sections
                                           (drop-while #(not= % selected-section-title))
                                           second)]
                {:set-ui-state (assoc ui-state :selected-section-title next-section)}))

          KeyCode/UP
          (do (.consume event)
              (when-let [prev-section (->> sections
                                           (take-while #(not= % selected-section-title))
                                           last)]
                {:set-ui-state (assoc ui-state :selected-section-title prev-section)}))

          nil)))))

(defn- filter-text-field [{:keys [text sections selected-section-title localization-state]}]
  (wrap-focus-text-field
    {:fx/type fx.text-field/lifecycle
     :id "filter-text-field"
     :min-height :use-pref-size
     :pref-height 10
     :max-height :use-pref-size
     :style-class ["text-field" "filter-text-field"]
     :prompt-text (localization-state (localization/message "form.filter"))
     :text text
     :event-filter {:event-type :navigate-sections
                    :sections sections
                    :selected-section-title selected-section-title}
     :on-key-pressed {:event-type :filter-key-pressed}
     :on-text-changed {:event-type :filter-text-changed}}))

;; endregion

(defn- make-section-views [sections values ui-state resource-string-converter localization-state project]
  (first
    (reduce
      (fn
        ([[acc seen-visible] section]
         (let [section-view (assoc section
                              :fx/type section-view
                              :values values
                              :ui-state ui-state
                              :localization-state localization-state
                              :project project
                              :resource-string-converter resource-string-converter)
               visible (:visible section)]
           (if (coll/empty? acc)
             [(conj acc section-view) visible]
             [(into acc [{:fx/type fx.separator/lifecycle
                          :style-class "cljfx-form-separator"
                          :visible (and seen-visible visible)
                          :managed (and seen-visible visible)}
                         section-view])
              (or seen-visible visible)]))))
      [[] false]
      sections)))

;; region jump-to

(defmethod handle-event :jump-to [{:keys [section ui-state]}]
  {:set-ui-state (assoc ui-state :selected-section-title section)})

(defn- section-group-text [localization-state group]
  (let [group-key (str "form.group." (string/lower-case group))]
    (if (localization/defines-message-key? localization-state group-key)
      (localization-state (localization/message group-key))
      group)))

(defn- form-sections [{:keys [groups sections selected-section-title localization-state]}]
  {:fx/type fx/ext-let-refs
   :refs (into {}
               (comp
                 (mapcat val)
                 (map (juxt identity
                            (fn [title]
                              {:fx/type fx.label/lifecycle
                               :pseudo-classes (if (= title selected-section-title) #{:active} #{})
                               :max-width ##Inf
                               :style-class "cljfx-form-section-button"
                               :on-mouse-clicked {:event-type :jump-to :section title}
                               :text title}))))
               groups)
   :desc {:fx/type fxui/ext-ensure-scroll-pane-child-visible
          :child-desc {:fx/type fx/ext-get-ref :ref selected-section-title}
          :scroll-pane-desc {:fx/type fx.scroll-pane/lifecycle
                             :event-filter {:event-type :navigate-sections
                                            :sections sections
                                            :selected-section-title selected-section-title}
                             :style-class "cljfx-form-contents-scroll-pane"
                             :hbar-policy :never
                             :fit-to-width true
                             :fit-to-height true
                             :content {:fx/type fx.v-box/lifecycle
                                       :fill-width true
                                       :spacing 16
                                       :children (mapv (fn [[group titles]]
                                                         {:fx/type fx.v-box/lifecycle
                                                          :fill-width true
                                                          :children (into [{:fx/type fx.label/lifecycle
                                                                            :style-class "cljfx-form-section-header"
                                                                            :text (section-group-text localization-state group)}]
                                                                          (map
                                                                            (fn [title]
                                                                              {:fx/type fx/ext-get-ref :ref title}))
                                                                          titles)})
                                                       groups)}}}})

;; endregion

(defn- form-view [{:keys [parent form-data ui-state resource-string-converter localization-state project]}]
  (let [{:keys [sections values group-order default-section-name]} form-data
        filter-term (:filter-term ui-state)
        annotated-sections (mapv #(annotate-section % values filter-term localization-state) sections)
        navigation (:navigation form-data true)]
    {:fx/type fxui/ext-with-anchor-pane-props
     :desc {:fx/type ui/ext-value
            :value parent}
     :props {:children [(if navigation
                          (let [visible-sections (filterv :visible annotated-sections)
                                groups (->> visible-sections
                                            (util/group-into
                                              {}
                                              (sorted-set-by #(.compareToIgnoreCase ^String %1 %2))
                                              :group
                                              :title)
                                            (sort-by #(group-order (key %) ##Inf)))
                                visible-titles (into #{} (map :title) visible-sections)
                                selected-section-title (or (-> ui-state :selected-section-title (or default-section-name) visible-titles)
                                                           (some-> groups first val first visible-titles))
                                selected-section (coll/first-where #(= selected-section-title (:title %)) visible-sections)]
                            {:fx/type fx.h-box/lifecycle
                             :anchor-pane/top 0
                             :anchor-pane/right 0
                             :anchor-pane/bottom 0
                             :anchor-pane/left 0
                             :children [{:fx/type fx.v-box/lifecycle
                                         :min-width 160
                                         :pref-width 160
                                         :style-class "cljfx-form-contents"
                                         :view-order 0
                                         :children [{:fx/type filter-text-field
                                                     :v-box/margin 12
                                                     :localization-state localization-state
                                                     :text filter-term
                                                     :sections (mapcat val groups)
                                                     :selected-section-title selected-section-title}
                                                    {:fx/type form-sections
                                                     :localization-state localization-state
                                                     :sections (mapcat val groups)
                                                     :selected-section-title selected-section-title
                                                     :groups groups}]}
                                        {:fx/type fx/ext-on-instance-lifecycle
                                         :h-box/hgrow :always
                                         :on-created #(ui/context! % :form {:root parent} nil)
                                         :desc {:fx/type fx.scroll-pane/lifecycle
                                                :id "scroll-pane"
                                                :view-order 1
                                                :fit-to-width true
                                                :content (cond-> {:fx/type fx.v-box/lifecycle
                                                                  :style-class "cljfx-form"}
                                                           selected-section
                                                           (assoc :children
                                                             [(assoc selected-section
                                                                :fx/type section-view
                                                                :fx/key selected-section-title
                                                                :values values
                                                                :ui-state ui-state
                                                                :localization-state localization-state
                                                                :project project
                                                                :resource-string-converter resource-string-converter)]))}}]})

                          {:fx/type fx/ext-on-instance-lifecycle
                           :anchor-pane/top 0
                           :anchor-pane/right 0
                           :anchor-pane/bottom 0
                           :anchor-pane/left 0
                           :on-created #(ui/context! % :form {:root parent} nil)
                           :desc {:fx/type fx.scroll-pane/lifecycle
                                  :id "scroll-pane"
                                  :view-order 1
                                  :fit-to-width true
                                  :content {:fx/type fx.v-box/lifecycle
                                            :style-class "cljfx-form"
                                            :children (make-section-views
                                                        annotated-sections
                                                        values
                                                        ui-state
                                                        resource-string-converter
                                                        localization-state
                                                        project)}}})]}}))

(defn- wrap-force-refresh [f view-id]
  (fn [event]
    (f event)
    (g/node-value view-id :form-view)))

(defn- create-renderer [view-id parent workspace project prefs localization]
  (let [resource-string-converter (make-resource-string-converter workspace)]
    (fx/create-renderer
      :error-handler error-reporting/report-exception!
      :opts {:fx.opt/map-event-handler
             (-> handle-event
                 (fx/wrap-co-effects
                   {:ui-state #(g/node-value view-id :ui-state)
                    :form-data #(g/node-value view-id :form-data)
                    :workspace (constantly workspace)
                    :project (constantly project)
                    :parent (constantly parent)
                    :localization (constantly localization)})
                 (fx/wrap-effects
                   {:dispatch fx/dispatch-effect
                    :set (fn [[path value] _]
                           (let [ops (:form-ops (g/node-value view-id :form-data))]
                             (g/transact (form/set-value ops path value))))
                    :clear (fn [path _]
                             (let [ops (:form-ops (g/node-value view-id :form-data))]
                               (when (form/can-clear? ops)
                                 (g/transact (form/clear-value ops path)))))
                    :set-ui-state (fn [ui-state _event]
                                    (g/transact
                                      {:undoable false}
                                      (g/set-property view-id :ui-state ui-state)))
                    :cancel-edit (fn [x _]
                                   (cond
                                     (instance? Cell x)
                                     (fx/run-later (.cancelEdit ^Cell x))

                                     (instance? ListView x)
                                     (.edit ^ListView x -1)))
                    :open-resource (fn [[node value] _]
                                     (ui/run-command node :file.open value))
                    :show-dialog (fn [dialog-type _]
                                   (case dialog-type
                                     :directory-not-in-project
                                     (dialogs/make-info-dialog
                                       localization
                                       {:title (localization/message "dialog.form-view.directory-not-in-project.title")
                                        :icon :icon/triangle-error
                                        :header (localization/message "dialog.form-view.directory-not-in-project.header")})

                                     :file-not-in-project
                                     (dialogs/make-info-dialog
                                       localization
                                       {:title (localization/message "dialog.form-view.file-not-in-project.title")
                                        :icon :icon/triangle-error
                                        :header (localization/message "dialog.form-view.file-not-in-project.header")})))})
                 (wrap-force-refresh view-id))}

      :middleware (comp
                    fxui/wrap-dedupe-desc
                    (fx/wrap-map-desc
                      (fn [{:keys [form-data ui-state]}]
                        {:fx/type fx/ext-set-env
                         :env {:prefs prefs}
                         :desc {:fx/type fx/ext-watcher
                                :ref localization
                                :key :localization-state
                                :desc {:fx/type form-view
                                       :form-data form-data
                                       :ui-state ui-state
                                       :parent parent
                                       :project project
                                       :resource-string-converter resource-string-converter}}}))))))

(defn- make-form-view-node [parent resource-node workspace project prefs localization]
  (g/make-nodes [view CljfxFormView]
    (g/set-property view :renderer (create-renderer view parent workspace project prefs localization))
    (g/connect resource-node :form-data view :form-data)))

(defn make-form-view-node! [parent resource-node workspace project prefs localization]
  (first
    (g/tx-nodes-added
      (g/transact
        {:undoable false}
        (make-form-view-node parent resource-node workspace project prefs localization)))))

(defn- make-form-view [parent resource-node opts]
  (let [{:keys [workspace project prefs tab localization]} opts
        view-id (make-form-view-node! parent resource-node workspace project prefs localization)

        dispose-repaint-timer!
        (ui/node-timer!
          parent 30 "refresh-form-view"
          (fn [_elapsed-time]
            (g/node-value view-id :form-view)))]

    (g/node-value view-id :form-view)
    (ui/on-closed! tab (fn [_]
                         (dispose-repaint-timer!)
                         ;; dispose the state to e.g. unwatch the localization
                         ((g/node-value view-id :renderer) nil)))
    view-id))

(defn register-view-types [workspace]
  (workspace/register-view-type workspace
    :id :form
    :label (localization/message "resource.view.form")
    :make-view-fn make-form-view))

(handler/defhandler :edit.find :form
  (run [^Node root]
    (when-let [node (.lookup root "#filter-text-field")]
      (.requestFocus node))))
