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

(ns editor.fxui.tree-view
  (:require [cljfx.api :as fx]
            [cljfx.composite :as fx.composite]
            [cljfx.ext.multiple-selection-model :as fx.ext.multiple-selection-model]
            [cljfx.fx.border-pane :as fx.border-pane]
            [cljfx.fx.h-box :as fx.h-box]
            [cljfx.fx.label :as fx.label]
            [cljfx.fx.list-cell :as fx.list-cell]
            [cljfx.fx.list-view :as fx.list-view]
            [cljfx.fx.popup :as fx.popup]
            [cljfx.fx.region :as fx.region]
            [cljfx.fx.stack-pane :as fx.stack-pane]
            [cljfx.fx.text-field :as fx.text-field]
            [cljfx.fx.tree-cell :as fx.tree-cell]
            [cljfx.fx.tree-view :as fx.tree-view]
            [cljfx.fx.v-box :as fx.v-box]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.error-reporting :as error-reporting]
            [editor.future :as future]
            [editor.fuzzy-text :as fuzzy-text]
            [editor.fxui :as fxui]
            [editor.handler :as handler]
            [editor.keymap :as keymap]
            [editor.localization :as localization]
            [editor.ui :as ui]
            [editor.ui.fuzzy-choices :as fuzzy-choices]
            [editor.util :as util]
            [util.coll :as coll]
            [util.fn :as fn]
            [util.thread-util :as thread-util])
  (:import [com.defold.control ExtendedTreeView]
           [java.util IdentityHashMap]
           [java.util.concurrent ExecutorService]
           [javafx.beans.binding Bindings]
           [javafx.beans.property DoubleProperty Property SimpleDoubleProperty]
           [javafx.beans.value ChangeListener ObservableValue]
           [javafx.event EventHandler]
           [javafx.geometry Orientation]
           [javafx.scene Node]
           [javafx.scene.control Label ListView ScrollBar SelectionMode SkinBase TextField TreeCell TreeItem TreeView]
           [javafx.scene.control.skin TextFieldSkin VirtualFlow]
           [javafx.scene.input KeyCode KeyCombination KeyEvent MouseButton MouseEvent]
           [javafx.scene.layout Region]
           [javafx.scene.text Text]
           [javafx.stage Popup]))

(set! *warn-on-reflection* true)

(defn- snapshot-tree [root show-root value children]
  (letfn [(snapshot-item [entries indices item]
            (snapshot-children (conj! entries {:indices indices :item (value item)})
                               indices item))
          (snapshot-children [entries indices item]
            (reduce-kv (fn [entries index child]
                         (snapshot-item entries (conj indices index) child))
                       entries
                       (vec (children item))))]
    (persistent!
      (if show-root
        (snapshot-item (transient []) [] root)
        (snapshot-children (transient []) [] root)))))

(defn- record-field [field value label]
  (let [previous-label (:label field)
        values (get field :values #{})]
    {:values (if (set? value) (into values value) (conj values (str value)))
     :label (cond
              (nil? previous-label) label
              (or (nil? label) (= previous-label label)) previous-label
              :else ::conflicting-label)}))

(defn- submit-index! [get-items {:keys [item-text item-fields localization-state]} evaluation-context on-index on-error]
  (^[Runnable] ExecutorService/.submit
    future/io-executor
    (bound-fn build-index []
      (try
        (let [text-entries
              (coll/pmapv
                (fn index-text [{:keys [item] :as entry}]
                  (assoc entry :label (localization-state (item-text item evaluation-context))))
                (get-items))]
          (if-not item-fields
            (ui/run-later (on-index {:text-entries text-entries :entries text-entries}))
            (do
              (ui/run-later (on-index {:text-entries text-entries}))
              (loop [start 0
                     entries (transient [])
                     qualifiers (transient {})
                     last-publish nil]
                (if (= start (count text-entries))
                  (let [entries (persistent! entries)
                        qualifiers (persistent! qualifiers)]
                    (ui/run-later (on-index {:entries entries :qualifiers qualifiers})))
                  (let [end (min (+ start 64) (count text-entries))

                        batch
                        (coll/pmapv
                          (fn index-fields [{:keys [item] :as entry}]
                            (let [descriptors
                                  (item-fields item evaluation-context)

                                  fields
                                  (coll/map-vals :value descriptors)]
                              [(assoc entry :fields fields) descriptors]))
                          (subvec text-entries start end))

                        qualifiers
                        (reduce
                          (fn collect-qualifiers [qualifiers [_ descriptors]]
                            (reduce-kv (fn [qualifiers key {:keys [value label]}]
                                         (assoc! qualifiers key (record-field (get qualifiers key) value label)))
                                       qualifiers descriptors))
                          qualifiers
                          batch)

                        now (System/nanoTime)

                        publish
                        (and (< end (count text-entries))
                             (pos? (count qualifiers))
                             (or (nil? last-publish) (>= (- now (long last-publish)) 50000000)))

                        snapshot (when publish (persistent! qualifiers))]
                    (when publish
                      (ui/run-later (on-index {:qualifiers snapshot})))
                    (recur end
                           (reduce (fn [entries [entry _]] (conj! entries entry)) entries batch)
                           (if publish (transient snapshot) qualifiers)
                           (if publish now last-publish))))))))
        (catch InterruptedException _)
        (catch Exception error
          (ui/run-later (on-error error)))))))

(def ^:private query-token-pattern
  #"(?:[^\"\s]++|\"(?:[^\"\\]++|\\.)*+(?:\"|\\?$))+")

(def ^:private qualifier-pattern
  #"(-?)([^-\s:\"][^\s:\"]*):(.*)")

(defn- unescape-value [value]
  (string/replace value #"\\[\"\\nrt]" {"\\\"" "\"" "\\\\" "\\" "\\n" "\n" "\\r" "\r" "\\t" "\t"}))

(defn- unquote-value [literal]
  (some-> (re-matches #"\"((?:[^\"\\]++|\\.)*)\"" literal) second unescape-value))

(defn- parse-number [value]
  (when (re-matches #"[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?" value)
    (try
      (bigdec value)
      (catch NumberFormatException _ nil))))

(defn- parse-qualifier [[_ exclude field raw-value]]
  (let [[_ operator literal] (re-matches #"([<>]=?)?(.*)" raw-value)

        value
        (if (string/starts-with? literal "\"")
          (unquote-value literal)
          (coll/not-empty literal))]
    {:field field
     :exclude (= "-" exclude)
     :operator operator
     :value (some-> value util/lower-case*)
     :number (when value (parse-number value))}))

(defn- numeric-order [value bound]
  (cond
    (ratio? value) (compare (bigdec (numerator value)) (* bound (bigdec (denominator value))))
    (float? value) (when (Double/isFinite (double value)) (compare (bigdec (str value)) bound))
    (number? value) (compare (bigdec value) bound)))

(defn- qualifier-matches? [fields {:keys [field exclude operator value number]}]
  (when (and (some? value) (or (nil? operator) number))
    (let [actual (get fields field)
          order (when number (numeric-order actual number))

          matches
          (case operator
            "<" (= -1 order)
            "<=" (or (= -1 order) (= 0 order))
            ">" (= 1 order)
            ">=" (or (= 1 order) (= 0 order))
            (cond
              (string? actual) (= value (util/lower-case* actual))
              (set? actual) (coll/any? #(= value (util/lower-case* %)) actual)
              (boolean? actual) (= value (str actual))
              :else (= 0 order)))]
      (if exclude (not matches) matches))))

(defn- parse-query [text]
  (let [matcher (re-matcher query-token-pattern text)]
    (loop [tokens []
           words []
           filters []]
      (if-not (.find matcher)
        {:text text :tokens tokens :words words :filters filters}
        (let [term (.group matcher)
              tokens (conj tokens (coll/pair (.start matcher) (.end matcher)))]
          (if-let [qualifier (re-matches qualifier-pattern term)]
            (recur tokens words (conj filters (parse-qualifier qualifier)))
            (recur tokens (conj words term) filters)))))))

(def ^:private empty-query (parse-query ""))

(defn- find-matches [entries {:keys [text words filters]}]
  (let [pattern (fuzzy-text/prepare-pattern (coll/join-to-string " " words))
        match-label (not (fuzzy-text/empty-prepared-pattern? pattern))

        results
        (coll/pmapv
          (fn match-entry [{:keys [fields label] :as entry}]
            (when (coll/every? (partial qualifier-matches? fields) filters)
              (if-not match-label
                entry
                (when-let [[_ positions] (fuzzy-text/match-path pattern label)]
                  (assoc entry :positions positions)))))
          entries)

        matches (filterv some? results)
        highlights (IdentityHashMap.)]
    (when match-label
      (doseq [{:keys [item] :as match} matches]
        (.put highlights item match)))
    {:text text :matches matches :highlights highlights}))

(defn- submit-search! [entries query on-result]
  (.submit ^ExecutorService future/io-executor
           ^Runnable
           (fn run-search []
             (try
               (let [result (find-matches entries query)]
                 (ui/run-later (on-result result)))
               (catch InterruptedException _)))))

(defn- token-at-caret [{:keys [text tokens]} caret]
  (let [caret (min caret (count text))]
    (if-let [[start end] (coll/first-where (fn [[start end]] (<= start caret end)) tokens)]
      {:start start :end end :prefix (subs text start caret)}
      {:start caret :end caret :prefix ""})))

(defn- matching-values [values typed]
  (if (string/blank? typed)
    (vec (coll/sort values))
    (let [pattern (fuzzy-text/prepare-pattern typed)]
      (->> values
           (keep (fn [value]
                   (when-let [[score] (fuzzy-text/match pattern value)]
                     [(not (.equalsIgnoreCase ^String value typed)) score (count value) value])))
           sort
           (mapv peek)))))

(defn- quote-value [value]
  (str "\"" (string/escape value {\" "\\\"" \\ "\\\\" \newline "\\n" \return "\\r" \tab "\\t"}) "\""))

(defn- completions [query caret qualifiers requested]
  (let [{:keys [start end prefix] :as token} (token-at-caret query caret)
        [_ exclude field value-prefix] (re-matches qualifier-pattern prefix)
        values (when field (:values (get qualifiers field)))]
    (cond
      values
      (when-not (re-find #"^[<>]" value-prefix)
        (let [quoted (string/starts-with? value-prefix "\"")
              quoted-value (when quoted (unquote-value value-prefix))

              typed
              (if quoted
                (or quoted-value (unescape-value (subs value-prefix 1)))
                value-prefix)

              matching (matching-values values typed)

              exact
              (and (= 1 (count matching))
                   (= (util/lower-case* typed) (util/lower-case* (first matching))))

              choices
              (if (and requested (coll/empty? matching))
                (vec (coll/sort values))
                matching)

              qualifier (str exclude field ":")
              anchor-index (+ start (count qualifier))]
          (when (or requested (not exact) (and quoted (nil? quoted-value)))
            (mapv (fn [value]
                    (assoc token
                      :anchor-index anchor-index
                      :replacement (str qualifier
                                        (if (or quoted (= "" value) (re-find #"[\s\"]|^[<>]" value))
                                          (quote-value value)
                                          value))
                      :label (if (or (= "" value) (re-find #"[\n\r\t]" value))
                               (quote-value value)
                               value)
                      :complete true))
                  choices))))

      (or requested (coll/not-empty prefix))
      (let [negated (string/starts-with? prefix "-")
            typed (if negated (subs prefix 1) prefix)
            qualifier-keys (vec (coll/keys qualifiers))
            matching (matching-values qualifier-keys typed)

            append
            (and requested (< start end) (or (string/blank? prefix) (coll/empty? matching)))

            [_ _ _ existing-value]
            (when-not append
              (re-matches qualifier-pattern (subs (:text query) start end)))

            replacement-end (- end (count existing-value))]
        (mapv (fn [key]
                (let [label (:label (get qualifiers key))]
                  (assoc token
                    :start (if append end start)
                    :end replacement-end
                    :anchor-index (if append end (+ start (if negated 1 0)))
                    :append append
                    :replacement (str (when (and negated (not append)) "-") key ":")
                    :label key
                    :hint (when (not= ::conflicting-label label) label))))
              (if append (vec (coll/sort qualifier-keys)) matching))))))

(def ^:private prop-on-caret-changed
  (fx/make-prop
    (fx.mutator/property-change-listener TextField/.caretPositionProperty)
    fx.lifecycle/change-listener))

(defn- query-field
  ^TextField [^TreeView tree]
  (.lookup tree ".tree-find-query"))

(def ^:private completion-row-height 21)
(def ^:private completion-page-size 10)

(defn- move-dropdown-cursor [index code item-count]
  (let [current (long (or index 0))

        next-index
        (condp = code
          KeyCode/UP (dec current)
          KeyCode/DOWN (if index (inc current) 0)
          KeyCode/PAGE_UP (max 0 (- current completion-page-size))
          KeyCode/PAGE_DOWN (+ current completion-page-size))]
    (when (<= 0 next-index)
      (min next-index (dec item-count)))))

(def ^:private prop-completion-index
  (fx/make-prop
    (fx.mutator/setter
      (fn select-completion [^ListView choices index]
        (let [row (int (or index 0))]
          (.clearAndSelect (.getSelectionModel choices) row)
          ;; ListView.scrollTo puts the row at the top even when it is visible.
          (when-let [^VirtualFlow flow (.lookup choices ".virtual-flow")]
            (.scrollTo flow row)))))
    fx.lifecycle/scalar))

(defn- accept-completion! [tree {:keys [start end append replacement complete]}]
  (let [field (query-field tree)
        suffix (subs (.getText field) end)
        space (when (and complete (not (string/starts-with? suffix " "))) " ")
        caret (+ start (if append 1 0) (count replacement) (if complete 1 0))]
    (.replaceText field (int start) (int end) (str (when append " ") replacement space))
    (.requestFocus field)
    (.positionCaret field (int caret))))

(defn- describe-completion [tree swap-state localization-state {:keys [label hint replacement]}]
  (cond-> {:text label
           :on-mouse-clicked (fn choose-completion [^MouseEvent event]
                               (when (= MouseButton/PRIMARY (.getButton event))
                                 (when-let [item (coll/first-where
                                                   #(= replacement (:replacement %))
                                                   (:completion-items (swap-state)))]
                                   (accept-completion! tree item))))}
    hint (assoc :content-display :right
                :graphic {:fx/type fx.label/lifecycle
                          :style-class ["label" "tree-find-hint"]
                          :text (localization-state hint)})))

(def ^:private prop-completion-popup
  (fx/make-binding-prop
    (fn bind-completion-popup [^TextField field ^Popup popup]
      (when-not (.getSkin field)
        (.setSkin field (TextFieldSkin. field)))
      (let [scene (.getScene field)
            window (.getWindow scene)
            ^Region menu (.getFirst (.getContent popup))
            ^ListView choices (.lookup menu ".tree-find-dropdown")

            position!
            (fn position! []
              (when-let [bottom (.localToScreen field 0.0 (.getHeight field))]
                (let [^TextFieldSkin skin (.getSkin field)
                      index (min (.getLength field) (int (.getUserData menu)))
                      text-x (.getMinX (.getCharacterBounds skin index))

                      ^Region row (.lookup choices ".list-cell")

                      inset
                      (+ (.getLeft (.getInsets choices)) (.getLeft (.getInsets row)))

                      x (- (+ (.getX bottom) text-x) inset)]
                  (.setAnchorX popup x)
                  (.setAnchorY popup (.getY bottom)))))

            ^ChangeListener reposition (fn reposition [_ _ _] (position!))

            geometry
            [(.localToSceneTransformProperty field) (.widthProperty field)
             (.xProperty window) (.yProperty window)]

            ^EventHandler hidden
            (fn popup-hidden [_]
              (doseq [^ObservableValue property geometry]
                (.removeListener property reposition))
              nil)]
        ;; Popup's lifecycle hides it on deletion, even without prop retraction.
        (.setOnHidden popup hidden)
        (let [bottom (.localToScreen field 0.0 (.getHeight field))]
          (.show popup field (.getX bottom) (.getY bottom)))
        (position!)
        (doseq [^ObservableValue property geometry]
          (.addListener property reposition))))
    fx.lifecycle/dynamic))

(def ^:private show-filters-shortcut (KeyCombination/valueOf "Ctrl+Space"))
(def ^:private previous-shortcut (KeyCombination/valueOf "Up"))
(def ^:private next-shortcut (KeyCombination/valueOf "Down"))
(def ^:private page-up-shortcut (KeyCombination/valueOf "Page Up"))
(def ^:private page-down-shortcut (KeyCombination/valueOf "Page Down"))
(def ^:private complete-shortcut (KeyCombination/valueOf "Tab"))
(def ^:private accept-match-shortcut (KeyCombination/valueOf "Enter"))
(def ^:private accept-all-matches-shortcut (KeyCombination/valueOf "Shift+Enter"))

(def ^:private filter-shortcut-hint
  (localization/message "ui.tree-find.filters"
                        {"shortcut" (keymap/shortcut-display-text show-filters-shortcut)}))

(def ^:private search-prompt
  (localization/message "ui.tree-find.prompt"))

(defn- dismiss-completions [state]
  (assoc state :completion-mode :dismissed :completion-items nil :completion-index nil))

(defn- completion-menu [tree items selected-index swap-state localization-state]
  (let [{:keys [anchor-index]} (first items)
        visible-row-count (min completion-page-size (count items))]
    {:fx/type fx/ext-recreate-on-key-changed
     :key (select-keys (first items) [:anchor-index :prefix :complete])
     :desc {:fx/type fx.popup/lifecycle
            :anchor-location :content-top-left
            :auto-fix true
            :hide-on-escape false
            :auto-hide true
            :consume-auto-hiding-events false
            :on-auto-hide (fn dismiss [_] (swap-state dismiss-completions))
            :content [{:fx/type fx.stack-pane/lifecycle
                       :user-data anchor-index
                       :style-class "tree-find-menu"
                       :stylesheets [(str (io/resource "editor.css"))]
                       :children [{:fx/type fx.region/lifecycle
                                   :mouse-transparent true
                                   :style-class ["completion-popup-background" "tree-find-menu-background"]}
                                  {:fx/type fxui/ext-with-extra-props
                                   :props {prop-completion-index selected-index}
                                   :desc {:fx/type fx.list-view/lifecycle
                                          :style-class (cond-> ["tree-find-dropdown"]
                                                         selected-index (conj "selecting-completion"))
                                          :focus-traversable false
                                          :fixed-cell-size completion-row-height
                                          :pref-height (+ 2 (* completion-row-height visible-row-count))
                                          :min-height Region/USE_PREF_SIZE
                                          :items items
                                          :cell-factory {:fx/cell-type fx.list-cell/lifecycle
                                                         :describe (fn/partial describe-completion tree swap-state localization-state)}}}]}]}}))

(defn- match-item
  ^TreeItem [^TreeView tree {:keys [indices]}]
  ;; Realize lazy children while collapsed so JavaFX shifts
  ;; selection only once, when expanding the parent.
  (reduce (fn child-at-index [^TreeItem parent child-index]
            (.get (.getChildren parent) (int child-index)))
          (.getRoot tree)
          indices))

(defn- expand-parents! [^TreeItem item]
  (when-let [parent (.getParent item)]
    (expand-parents! parent)
    (.setExpanded parent true)))

(defn- reveal-row!
  ^long [^TreeView tree item]
  (expand-parents! item)
  (.getRow tree item))

(defn matching-rows
  "Returns the row indices of matching TreeItems in visible tree order."
  [^TreeView tree matches?]
  (if-let [root (.getRoot tree)]
    (coll/into-> [root] []
      (coll/tree-xf TreeItem/.isExpanded TreeItem/.getChildren)
      (drop (if (.isShowRoot tree) 0 1))
      (keep-indexed (fn [row item] (when (matches? item) row))))
    []))

(defn select-rows!
  "Selects the given rows and makes (rows lead-index) the lead and focused row.

  Pass an empty vector to clear the selection."
  [^TreeView tree rows lead-index]
  (let [selection-model (.getSelectionModel tree)]
    (case (count rows)
      0 (.clearSelection selection-model)

      1
      (let [row (int (first rows))]
        (.clearAndSelect selection-model row)
        ;; clearAndSelect does nothing if the row is already selected.
        (.focus (.getFocusModel tree) row))

      ;; JavaFX uses the last index for both focus and Left/Right navigation.
      (let [last-index (dec (count rows))

            ordered
            (assoc rows lead-index (peek rows) last-index (rows lead-index))]
        (.clearSelection selection-model)
        (.selectIndices selection-model
                        (int (first ordered))
                        (int-array (subvec ordered 1)))))))

(defn select-items!
  "Reveals and selects TreeItems in tree order, focusing (items lead-index)."
  [^TreeView tree items lead-index]
  (let [rows
        (if (= 1 (count items))
          [(reveal-row! tree (first items))]
          (do
            (run! expand-parents! items)
            (matching-rows tree (set items))))]
    (select-rows! tree rows lead-index)))

(def ^:private prop-preview-match
  (fx/make-prop
    (fx.mutator/setter
      (fn preview-match [^TreeView tree [result match-index swap-state]]
        (when-let [match (get (:matches result) match-index)]
          ;; Advancing the tree can invalidate the result during this render.
          (when (identical? result (:result (swap-state)))
            (let [row (reveal-row! tree (match-item tree match))]
              (ui/scroll-tree-view-to-center-item! tree row))))))
    fx.lifecycle/scalar))

(defn- retain-completion-order [previous choices]
  (if (and (coll/not-empty previous) (coll/not-empty choices))
    (let [by-replacement (coll/pair-map-by :replacement identity choices)

          existing
          (coll/into-> previous [] (keep (comp by-replacement :replacement)))

          retained (coll/into-> existing #{} (map :replacement))]
      (coll/into-> choices existing (remove (comp retained :replacement))))
    choices))

(defn- with-completions [state]
  (let [{:keys [query caret completion-mode completion-index]} state
        qualifiers (get-in state [:index :qualifiers])

        completion-items
        (when (not= :dismissed completion-mode)
          (retain-completion-order
            (:completion-items state)
            (completions query caret qualifiers (= :requested completion-mode))))

        completion-index
        (when-let [selection (some->> completion-index (get (:completion-items state)) :replacement)]
          (coll/first-index-where #(= selection (:replacement %)) completion-items))]
    (assoc state :completion-items completion-items :completion-index completion-index)))

(defn- edit-input [state key value]
  (-> state
      (assoc key value)
      (dissoc :completion-mode :completion-index :completion-items)
      with-completions))

(defn- current-matches [{:keys [query result]}]
  ;; Keep the last preview while searching. An edit and its undo can occur
  ;; before the next render, in which case the same result is still valid.
  (when (= (:text query) (:text result))
    (:matches result)))

(defn- move-cursor [{:keys [completion-items] :as state} code]
  (if (coll/not-empty completion-items)
    (update state :completion-index move-dropdown-cursor code (count completion-items))
    (if-let [matches (coll/not-empty (current-matches state))]
      (let [offset (if (= KeyCode/UP code) -1 1)]
        (update state :match-index #(max 0 (min (dec (count matches)) (+ % offset)))))
      state)))

(defn- accept-matches! [^TreeView tree swap-state on-reselect all]
  (let [selection-model (.getSelectionModel tree)]
    (when (or (not all) (= SelectionMode/MULTIPLE (.getSelectionMode selection-model)))
      (let [{:keys [match-index] :as state}
            (swap-state
              (fn close-on-match [state]
                (cond-> state
                  (coll/not-empty (current-matches state)) (assoc :search-tree nil))))

            matches (current-matches state)]
        (when-let [match (get matches match-index)]
          (if all
            (select-items! tree (mapv (partial match-item tree) matches) match-index)
            (let [item (match-item tree match)
                  reselect (identical? item (.getSelectedItem selection-model))]
              (select-items! tree [item] 0)
              (when (and reselect on-reselect)
                (on-reselect (.getValue item)))))
          (ui/scroll-tree-view-to-center-item! tree (.getSelectedIndex selection-model))
          (.requestFocus tree))))))

(defn- navigate-search! [^TreeView tree swap-state on-reselect ^KeyEvent event]
  (let [code (.getCode event)
        {:keys [completion-items completion-index]} (swap-state)
        completion (get completion-items (or completion-index 0))]
    (cond
      (= KeyCode/ESCAPE code)
      (do
        (if completion
          (swap-state dismiss-completions)
          (do
            (swap-state assoc :search-tree nil :query empty-query :caret 0)
            (.requestFocus tree)))
        (.consume event))

      (.match ^KeyCombination show-filters-shortcut event)
      (do
        (swap-state
          (fn request-completions [state]
            (with-completions (assoc state :completion-mode :requested :completion-index nil))))
        (.consume event))

      (or (.match ^KeyCombination previous-shortcut event)
          (.match ^KeyCombination next-shortcut event)
          (and completion
               (or (.match ^KeyCombination page-up-shortcut event)
                   (.match ^KeyCombination page-down-shortcut event))))
      (do
        (swap-state move-cursor code)
        (.consume event))

      (.match ^KeyCombination accept-all-matches-shortcut event)
      (do
        (accept-matches! tree swap-state on-reselect true)
        (.consume event))

      (and completion
           (or (= KeyCode/ENTER code)
               (.match ^KeyCombination complete-shortcut event)))
      (do
        (accept-completion! tree completion)
        (.consume event))

      (= KeyCode/ENTER code)
      (do
        (when (.match ^KeyCombination accept-match-shortcut event)
          (accept-matches! tree swap-state on-reselect false))
        (.consume event)))))

(defn- inline-search [{:keys [tree state swap-state item-fields on-reselect localization-state]}]
  (let [{:keys [match-index completion-items completion-index]} state
        query (get-in state [:query :text])
        completing (coll/not-empty completion-items)
        matches (current-matches state)
        total (count matches)

        status
        (cond
          (or completing (string/blank? query)) nil
          (nil? matches) (localization/message "ui.tree-find.searching")
          :else (localization/message "ui.tree-find.matches"
                                      {"current" (if (zero? total) 0 (inc match-index))
                                       "total" total}))]
    {:fx/type fx.stack-pane/lifecycle
     :style-class "tree-find-panel"
     :min-width 0
     :max-width 162
     :max-height Region/USE_PREF_SIZE
     :on-mouse-pressed ui/ignore-event-filter
     :on-drag-detected ui/ignore-event-filter
     fxui/prop-filter-key-pressed (fn/partial navigate-search! tree swap-state on-reselect)
     :children
     [{:fx/type fx.region/lifecycle
       :mouse-transparent true
       :style-class ["breakpoint-editor-background" "tree-find-panel-background"]}
      {:fx/type fx.v-box/lifecycle
       :style-class ["cljfx-form-contents" "tree-find-content"]
       :children [{:fx/type fxui/ext-with-extra-props
                   :props (when completing
                            {prop-completion-popup
                             (completion-menu tree completing completion-index swap-state localization-state)})
                   :desc {:fx/type fx.text-field/lifecycle
                          :min-width 0
                          :min-height :use-pref-size
                          :pref-height 10
                          :max-height :use-pref-size
                          :style-class (cond-> ["text-field" "filter-text-field" "tree-find-query"]
                                         (and completing completion-index) (conj "selecting-completion"))
                          :on-mouse-pressed (fn edit-query [_] (swap-state assoc :completion-index nil))
                          :prompt-text (localization-state search-prompt)
                          :text query
                          prop-on-caret-changed #(swap-state edit-input :caret %)
                          :on-text-changed #(swap-state edit-input :query (parse-query %))}}
                  (if status
                    {:fx/type fx.label/lifecycle
                     :style-class ["label" "tree-find-footer"]
                     :padding {:top 2}
                     :text (localization-state status)}
                    {:fx/type fx.label/lifecycle
                     :min-width Region/USE_PREF_SIZE
                     :style-class ["label" "tree-find-hint" "tree-find-footer"]
                     :padding {:top 2}
                     :visible (and (= "" query) (some? item-fields))
                     :text (localization-state filter-shortcut-hint)})]}]}))

(defn- search-view
  [props]
  {:fx/type fx.stack-pane/lifecycle
   :managed false
   :pick-on-bounds false
   :view-order -1
   :children [(assoc props
                :fx/type inline-search
                :stack-pane/alignment :top-right
                :stack-pane/margin 6)]})

(defn- bind-search-overlay! [^TreeView tree ^Region overlay swap-state]
  (let [^SkinBase skin (.getSkin tree)
        scene (.getScene tree)
        focus-owner-property (.focusOwnerProperty scene)

        layout!
        (fn layout! []
          (.resizeRelocate overlay 0.0 0.0 (.getWidth tree) (.getHeight tree)))

        ^ChangeListener resize (fn resize [_ _ _] (layout!))

        ^ChangeListener detach
        (fn detach [_ _ _] (swap-state assoc :search-tree nil))

        dismiss-outside!
        (fn dismiss-outside! [target]
          (when (and (instance? Node target)
                     (not (ui/closest-node-where #(identical? overlay %) target)))
            (swap-state assoc :search-tree nil)))

        ;; The dropdown has its own scene, and deactivating the window
        ;; does not move focus to another node in the tree's scene.
        ^ChangeListener focus-owner-changed
        (fn focus-owner-changed [_ _ target] (dismiss-outside! target))

        ^EventHandler mouse-pressed
        (fn mouse-pressed [^MouseEvent event]
          (when (= MouseButton/PRIMARY (.getButton event))
            (dismiss-outside! (.getTarget event))))]
    (.add (.getChildren skin) overlay)
    (layout!)
    (.addListener (.layoutBoundsProperty tree) resize)
    (.addListener (.sceneProperty tree) detach)
    (.addListener (.skinProperty tree) detach)
    (.addListener focus-owner-property focus-owner-changed)
    (.addEventFilter scene MouseEvent/MOUSE_PRESSED mouse-pressed)
    (let [field (query-field tree)]
      (ui/do-run-later
        (fn focus-query! []
          (when (.getScene field)
            (.requestFocus field)
            (.selectAll field)))))
    (fn dispose-search! []
      (.removeListener (.layoutBoundsProperty tree) resize)
      (.removeListener (.sceneProperty tree) detach)
      (.removeListener (.skinProperty tree) detach)
      (.removeListener focus-owner-property focus-owner-changed)
      (.removeEventFilter scene MouseEvent/MOUSE_PRESSED mouse-pressed)
      (.remove (.getChildren skin) overlay)
      (swap-state dissoc :completion-mode))))

(def ^:private prop-search-overlay
  (fx/make-prop
    (fx.mutator/setter
      (fn attach-overlay [tree [overlay swap-state]]
        (when overlay
          (ui/user-data! overlay ::dispose (bind-search-overlay! tree overlay swap-state)))))
    (fx.lifecycle/wrap-on-delete
      (fxui/tuple-lifecycle fx.lifecycle/dynamic fx.lifecycle/scalar)
      (fn detach-overlay [[overlay _]]
        ((ui/user-data overlay ::dispose))))))

(defn- clear-index [state]
  (dissoc state :index :result :completion-items :completion-index))

(defn- index-tree! [^TreeView tree {:keys [item-children] :as options} swap-state tree-revision]
  (when tree
    (let [root (.getRoot tree)
          show-root (.isShowRoot tree)

          get-items
          (cond
            (nil? root)
            (constantly [])

            item-children
            (partial snapshot-tree (.getValue root) show-root thread-util/abortable-identity! item-children)

            :else
            (constantly (snapshot-tree root show-root TreeItem/.getValue TreeItem/.getChildren)))

          ;; Expanding a lazy branch creates TreeItems for indexed values.
          observed-root (when-not item-children root)
          active (volatile! true)

          restart!
          (fn restart! []
            (swap-state
              (fn invalidate-index [state]
                (-> state
                    (update :tree-revision inc)
                    clear-index))))

          ^ChangeListener root-changed (fn root-changed [_ _ _] (restart!))
          ^EventHandler tree-changed (fn tree-changed [_] (restart!))

          index-job
          (submit-index! get-items options (g/make-evaluation-context)
                         (fn publish-index! [batch]
                           (when @active
                             (swap-state
                               (fn publish-index [state]
                                 (if (not= tree-revision (:tree-revision state))
                                   state
                                   (with-completions (update state :index merge batch)))))))
                         (fn index-failed! [error]
                           (when @active
                             (swap-state assoc :search-tree nil)
                             (error-reporting/report-exception! error))))]
      (.addListener (.rootProperty tree) root-changed)
      (.addListener (.showRootProperty tree) root-changed)
      (when observed-root
        (.addEventHandler observed-root (TreeItem/childrenModificationEvent) tree-changed)
        (.addEventHandler observed-root (TreeItem/valueChangedEvent) tree-changed))
      (fn dispose-index! []
        (vreset! active false)
        (thread-util/cancel-future! index-job)
        (.removeListener (.rootProperty tree) root-changed)
        (.removeListener (.showRootProperty tree) root-changed)
        (when observed-root
          (.removeEventHandler observed-root (TreeItem/childrenModificationEvent) tree-changed)
          (.removeEventHandler observed-root (TreeItem/valueChangedEvent) tree-changed))
        (swap-state clear-index)))))

(defn- search! [entries query tree-revision swap-state]
  (when (and entries (not (string/blank? (:text query))))
    (let [active (volatile! true)

          job
          (submit-search! entries query
                          (fn accept-result! [result]
                            (when @active
                              (swap-state
                                (fn accept-result [state]
                                  (if (and (:search-tree state)
                                           (= query (:query state))
                                           (= tree-revision (:tree-revision state)))
                                    (assoc state :result result :match-index 0)
                                    state))))))]
      (fn cancel-search! []
        (vreset! active false)
        (thread-util/cancel-future! job)))))

(handler/defhandler :edit.find ::tree-view
  (run [find!] (find!)))

(def ^:private prop-context
  (fx/make-binding-prop
    (fn bind-context [^TreeView tree [make-context swap-state]]
      (let [{:keys [name env selection-provider dynamics adapters]}
            (if make-context (make-context tree) (handler/->context ::tree-view {}))

            find!
            (fn find! []
              (when (and (.getScene tree) (.getSkin tree))
                (swap-state assoc :search-tree tree)
                (when-let [field (query-field tree)]
                  (.requestFocus field)
                  (.selectAll field))))]
        (ui/context! tree name
                     (cond-> (assoc env :tree-view tree)
                       swap-state (assoc :find! find!))
                     selection-provider dynamics adapters)
        #(ui/user-data! tree ::ui/context nil)))
    fx.lifecycle/scalar))

(def ^:private prop-scroll-offset
  (fx/make-binding-prop
    (fn bind-scroll-offset [^TreeView tree ^DoubleProperty offset]
      (let [connect!
            (fn connect! []
              (.unbind offset)
              (.set offset 0.0)
              (when-let [^ScrollBar scrollbar
                         (coll/first-where
                           #(= Orientation/HORIZONTAL (.getOrientation ^ScrollBar %))
                           (.lookupAll tree ".scroll-bar"))]
                (.bind offset
                       (.otherwise
                         (.then (Bindings/when (.visibleProperty scrollbar))
                                (.subtract (.valueProperty scrollbar) (.maxProperty scrollbar)))
                         0.0))))

            ^ChangeListener skin-changed
            (fn skin-changed [_ _ _] (connect!))]
        (.addListener (.skinProperty tree) skin-changed)
        (connect!)
        (fn unbind-scroll-offset []
          (.removeListener (.skinProperty tree) skin-changed)
          (.unbind offset))))
    fx.lifecycle/scalar))

(def ^:private prop-accessory-offset
  (fx/make-binding-prop
    (fn bind-accessory-offset [^Node accessory ^DoubleProperty offset]
      (.bind (.translateXProperty accessory) offset)
      #(.unbind (.translateXProperty accessory)))
    fx.lifecycle/scalar))

(defn- bind-cell-color [^Node node ^Property color]
  (let [connect!
        (fn connect! []
          (when-let [^TreeCell cell (ui/closest-node-of-type TreeCell node)]
            (.bind color (.textFillProperty cell))))

        ^ChangeListener changed (fn changed [_ _ _] (connect!))]
    (.addListener (.sceneProperty node) changed)
    (connect!)
    (fn unbind-cell-color []
      (.removeListener (.sceneProperty node) changed)
      (.unbind color))))

(def ^:private prop-title-color
  (fx/make-binding-prop
    (fn bind-title-color [^Label label _]
      (bind-cell-color label (.textFillProperty label)))
    fx.lifecycle/scalar))

(def ^:private prop-text-color
  (fx/make-binding-prop
    (fn bind-text-color [^Text text _]
      (bind-cell-color text (.fillProperty text)))
    fx.lifecycle/scalar))

(defn- describe-cell [localization-state highlights current-item scroll-offset describe item]
  ;; JavaFX clears the item before publishing the empty flag during recycling.
  (if (nil? item)
    {}
    (let [{:keys [text graphic suffix accessory editor] :as desc}
          (describe item)

          text (localization-state text)

          desc
          (-> desc
              (dissoc :suffix :accessory :editor)
              (assoc :text text)
              (cond-> (identical? item current-item)
                (update :pseudo-classes coll/conj-set :tree-find-current)))

          match (when highlights (.get ^IdentityHashMap highlights item))
          positions (when (= text (:label match)) (:positions match))]
      (if-not (or suffix accessory editor positions)
        desc
        (let [title
              (or editor
                  (cond-> {:fx/type fx.label/lifecycle
                           :style-class ["label" "tree-view-title"]
                           prop-title-color true
                           :text text
                           :min-width :use-pref-size}
                    positions
                    (assoc :content-display :graphic-only
                           :graphic (-> (fuzzy-choices/make-matched-text-flow-cljfx text positions)
                                        (assoc :style-class "tree-find-match-text")
                                        (update :children
                                                (partial mapv
                                                         (fn describe-text [run]
                                                           (-> run
                                                               (assoc :style-class
                                                                 (cond-> ["text"]
                                                                   (:style-class run) (conj (:style-class run))))
                                                               (cond-> (not= "matched" (:style-class run))
                                                                 (assoc prop-text-color true))))))))))

              content
              {:fx/type fx.h-box/lifecycle
               :style-class "h-box"
               :alignment :center-left
               :spacing (:graphic-text-gap desc 4)
               :children (cond-> []
                           graphic (conj graphic)
                           true (conj title)
                           suffix (conj suffix))}]
          (assoc desc
            :content-display :graphic-only
            :graphic (if-not (or accessory editor)
                       (assoc content :style-class ["h-box" "tree-find-cell-graphic"])
                       {:fx/type fx.border-pane/lifecycle
                        :style-class "anchor-pane"
                        :min-width 0
                        :center content
                        :right (when accessory
                                 {:fx/type fx.stack-pane/lifecycle
                                  prop-accessory-offset scroll-offset
                                  :children [accessory]})})))))))

(def ^:private tree-view-lifecycle
  (fx.composite/describe
    ExtendedTreeView
    :ctor []
    :props (assoc fx.tree-view/props
             :on-selected-items-changed
             (fx.ext.multiple-selection-model/on-selected-items-changed-prop TreeView/.getSelectionModel))
    :prop-order {:root -2 :selection-mode -1 prop-context 1 prop-preview-match 2}))

(defn- handle-tree-key-pressed! [handler ^KeyEvent event]
  (when-not (instance? TextField (.getTarget event))
    (ui/custom-tree-view-key-pressed! event)
    (when handler
      (handler event))))

(ui/defc view
  {:doc "TreeView with cljfx cell factories and optional search.

  :localization-state  localization snapshot
  :context             optional (fn [tree-view] -> handler/Context)
  :on-selected-items-changed  optional (fn [tree-items])
  :filter-key-pressed  optional (fn [event]) for tree keys outside text fields
  :cell-factory        optional map
                         :fx/cell-type    composite, default fx.tree-cell/lifecycle
                         :describe        (fn [item] -> cell-props)
                                          default (fn [item] {:text (str item)})
                                          Supported cell props include
                                            :text         searchable label
                                            :graphic      node before the label
                                            :suffix       node after the label
                                            :accessory    node pinned to the
                                                          viewport's right edge
                                            :editor       node replacing the label
  :search              nil or {:item-text (fn [item evaluation-context] -> message|string)
                               :item-children optional (fn [item] -> reducible of items)
                               :on-reselect optional (fn [item])
                               :item-fields (fn [item evaluation-context]
                                              -> {string {:value string|boolean|number|#{string}
                                                          :label message|string}})}

  A set of strings matches any of its values and offers each as a completion.
  By default, search traverses TreeItems on the FX thread. With :item-children,
  search traverses values from the root on a background thread. Return the same
  child values in tree order and replace the root when the data changes.

  :on-reselect runs on the FX thread after accepting an already selected match,
  when the selected item listener won't fire. Focus returns to the tree.

  Item callbacks run concurrently with one evaluation context per search session.
  Localization changes restart an open search and preserve its query."
   :compose [{:fx/type fx/ext-state
              :initial-state {:query empty-query
                              :tree-revision 0
                              :caret 0
                              :match-index 0}}
             {:fx/type fxui/ext-with-instances
              :inputs {:scroll-offset {:fx/type fx/ext-instance-factory
                                       :create SimpleDoubleProperty/new}}}
             {:fx/type fx/ext-effect
              :fn index-tree!
              :args [(when (:search props) (:search-tree (:state props)))
                     (assoc (:search props) :localization-state (:localization-state props))
                     (:swap-state props)
                     (:tree-revision (:state props))]}
             {:fx/type fx/ext-effect
              :fn search!
              :args [(let [{:keys [search-tree query index]} (:state props)]
                       (when (and search-tree (:search props))
                         (if (coll/empty? (:filters query)) (:text-entries index) (:entries index))))
                     (:query (:state props))
                     (:tree-revision (:state props))
                     (:swap-state props)]}]}
  [{:keys [localization-state search context cell-factory instances state swap-state] :as props}]
  (let [tree (when search (:search-tree state))
        scroll-offset (:scroll-offset instances)

        result
        (when (and tree (not (string/blank? (get-in state [:query :text]))))
          (:result state))

        current-match (get (:matches result) (:match-index state))
        current-item (:item current-match)
        highlights (:highlights result)

        cell-factory
        (merge {:fx/cell-type fx.tree-cell/lifecycle
                :describe (fn describe-item [item] {:text (str item)})}
               cell-factory)]
    (-> props
        (dissoc :localization-state :search :context :filter-key-pressed :instances :state :swap-state)
        (assoc :fx/type tree-view-lifecycle
               fxui/prop-filter-key-pressed (fn/partial handle-tree-key-pressed! (:filter-key-pressed props))
               fxui/prop-filter-mouse-pressed ui/custom-tree-view-mouse-pressed!
               prop-scroll-offset scroll-offset
               :cell-factory
               (update cell-factory :describe
                       (fn wrap-describe [describe]
                         (fn/partial describe-cell localization-state highlights current-item scroll-offset describe))))
        (cond-> (or context search)
          (assoc prop-context [context (when search swap-state)])

          tree
          (assoc prop-search-overlay
            [{:fx/type search-view
              :state state
              :tree tree
              :localization-state localization-state
              :item-fields (:item-fields search)
              :on-reselect (:on-reselect search)
              :swap-state swap-state}
             swap-state])

          current-match
          (update :pseudo-classes coll/conj-set :tree-find-preview)

          ;; A refined query can keep the same first match after scrolling.
          current-match
          (assoc prop-preview-match [result (:match-index state) swap-state])))))
