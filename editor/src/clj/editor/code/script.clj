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

(ns editor.code.script
  (:require [dynamo.graph :as g]
            [editor.code.data :as data]
            [editor.code.resource :as r]
            [editor.code.script-annotations :as script-annotations]
            [editor.code.script-compilation :as script-compilation]
            [editor.code.script-intelligence :as script-intelligence]
            [editor.defold-project :as project]
            [editor.dependency-classifications :as dependency-classifications]
            [editor.graph-util :as gu]
            [editor.localization :as localization]
            [editor.lsp :as lsp]
            [editor.lua :as lua]
            [editor.lua-parser :as lua-parser]
            [editor.properties :as properties]
            [editor.resource :as resource]
            [editor.types :as types]
            [editor.workspace :as workspace]
            [schema.core :as s]
            [util.coll :as coll]
            [util.eduction :as e]))

(set! *warn-on-reflection* true)
(set! *unchecked-math* :warn-on-boxed)

;; Lua block open/close keywords for indentation, and what closes what. A
;; closer only pops a frame of its own kind, so a stray `end` inside a table
;; constructor cannot close the `{`.
(defn- lua-open-keyword-kind [^String token]
  (case token
    ("do" "then" "function" "else") :block
    "repeat" :repeat
    nil))

(defn- lua-close-keyword-kind [^String token]
  (case token
    "end" :block
    "until" :repeat
    nil))

(defn- lua-bracket-kind [ch]
  (case ch
    (\( \)) :paren
    (\{ \}) :brace
    (\[ \]) :bracket
    nil))

(defn- long-bracket-level
  "The number of = signs in the long bracket at index, or -1 if there is none.
  bracket is \\[ when finding an opener and \\] when finding a closer."
  ^long [^String line ^long index ^long len ^Character bracket]
  (loop [j (inc index)]
    (cond
      (>= j len) -1
      (= \= (.charAt line j)) (recur (inc j))
      (= bracket (.charAt line j)) (- j index 1)
      :else -1)))

(defn- long-bracket-end
  "The index just past the next closing bracket of the given level, or -1."
  ^long [^String line ^long from ^long level]
  (let [len (.length line)]
    (loop [i from]
      (cond
        (>= i len) -1
        (and (= \] (.charAt line i))
             (== level (long-bracket-level line i len \])))
        (+ i level 2)
        :else (recur (inc i))))))

;; lua-lex-line scans a line, lua-indent-counts summarizes it.
;;
;; The scanner emits one token per structural bracket or block keyword, as [dir kind index]:
;; - Skips quoted strings and comments without tokenizing their contents
;; - Tracks lexer state that carries across lines: long strings/comments, short
;;   strings continued by a trailing backslash, and unfinished function headers
;; - Records the opening column of function parameter lists, so parameters can
;;   line up under the first one. Other openers just indent by one level
;; - Treats `else` as closing and reopening a block, and `elseif` as just
;;   closing one (the `then` after it opens the new block)
;; - Reports the index of the last character that was code, so the summary can
;;   tell an unfinished assignment from an `=` inside a string or comment, and
;;   a line of code from a blank or comment-only one
;;
;; The summary cancels matched opens/closes and reports what's left:
;; - :closes - kinds of the closers with no matching opener on this line;
;;   these may pop matching enclosing frames and affect later lines
;; - :leading - the kind of the closer the line starts with, or nil if it does
;;   not start with one. Only a matching closer at the start should dedent the
;;   line; one at the end is continuation punctuation
;; - :opens - one entry per still-open bracket/keyword, holding its :kind,
;;   whether it is a :bracket rather than a block keyword, and its :col, which
;;   is either:
;;     * the column to align its contents to (just past the bracket, with
;;       tabs expanded, so it matches where the text actually appears)
;;     * or nil, if no parameter follows the opening parenthesis, or if the
;;       opener is not a function parameter list
;; - :unfinished - :assignment if the line ends on a bare `=`, or nil
;; - :trailing-comma - whether the line ends on a comma
;; - :has-code - whether the line has any code on it at all
;;
;; A closer whose kind does not match is dropped. On well-formed code that
;; never happens, since a closer's opener is always the innermost one still
;; open; on half-typed code it keeps the mistake from disturbing the rest.
(defn lua-lex-line [^String line {:keys [in-long-bracket after-function]}]
  (let [len (long (.length line))]
    (loop [i 0
           ^Character in-quote nil
           escaped false
           in-long-bracket in-long-bracket
           after-function after-function
           tokens []
           last-code -1]
      (if (>= i len)
        ;; A short string continues on the next line when the line ends on a
        ;; backslash. Function headers may continue until their parameter list.
        [tokens {:in-long-bracket (if (and in-quote escaped) [in-quote :quote] in-long-bracket)
                 :after-function after-function}
         last-code]
        (let [ch (.charAt line i)]
          (cond
            in-long-bracket
            ;; Resume lexing after the matching long-bracket delimiter, or in
            ;; the short string the line above continued.
            (let [[level kind] in-long-bracket]
              (if (= :quote kind)
                (recur i level false nil after-function tokens last-code)
                (let [close (long-bracket-end line i (long level))]
                  (if (neg? close)
                    [tokens {:in-long-bracket in-long-bracket
                             :after-function after-function}
                     last-code]
                    (recur close in-quote false nil after-function tokens
                           (if (= :comment kind) last-code (dec close)))))))

            in-quote
            (cond
              escaped (recur (inc i) in-quote false nil after-function tokens last-code)
              (= ch \\) (recur (inc i) in-quote true nil after-function tokens last-code)
              (= ch in-quote) (recur (inc i) nil false nil after-function tokens i)
              :else (recur (inc i) in-quote false nil after-function tokens last-code))

            ;; A comment is multiline when -- is followed by a long bracket.
            (and (= ch \-) (< (inc i) len) (= (.charAt line (inc i)) \-))
            (let [open (+ i 2)
                  level (if (and (< open len) (= \[ (.charAt line open)))
                          (long-bracket-level line open len \[)
                          -1)]
              (if (neg? level)
                (recur len in-quote false nil after-function tokens last-code)
                (recur (+ open level 2) in-quote false [level :comment] after-function tokens last-code)))

            ;; Start of quote
            (or (= ch \") (= ch \'))
            (recur (inc i) ch false nil after-function tokens i)

            ;; Start of a long string.
            (and (= ch \[) (<= 0 (long-bracket-level line i len \[)))
            (let [level (long-bracket-level line i len \[)]
              (recur (+ i level 2) in-quote false [level :string] after-function tokens (+ i level 1)))

            ;; Scan a whole identifier so keywords match only at word boundaries.
            (or (Character/isLetter ch) (= ch \_))
            (let [end (long
                        (loop [j (inc i)]
                          (if (and (< j len)
                                   (let [c (.charAt line j)]
                                     (or (Character/isLetterOrDigit c) (= c \_))))
                            (recur (inc j))
                            j)))
                  tok (.substring line i end)]
              (recur end in-quote false nil
                     ;; A name may sit between `function` and its parameter list.
                     (or (= "function" tok) after-function)
                     (case tok
                       ;; Closes the previous branch and opens a new one.
                       "else" (conj tokens [:close :block nil] [:open :block nil])
                       ;; The `then` on the same line supplies the :open.
                       "elseif" (conj tokens [:close :block nil])
                       (if-let [kind (lua-open-keyword-kind tok)]
                         (conj tokens [:open kind nil])
                         (if-let [kind (lua-close-keyword-kind tok)]
                           (conj tokens [:close kind nil])
                           tokens)))
                     (dec end)))

            ;; Emit structural bracket tokens and ignore other punctuation.
            :else
            (let [tokens (cond-> tokens
                           (contains? #{\{ \( \[} ch)
                           (conj [:open (lua-bracket-kind ch) (when (and after-function (= ch \()) i)])

                           (contains? #{\} \) \]} ch)
                           (conj [:close (lua-bracket-kind ch) nil]))]
              (recur (inc i) in-quote false nil
                     (and after-function
                          (or (Character/isWhitespace ch) (= ch \.) (= ch \:)))
                     tokens
                     (if (Character/isWhitespace ch) last-code i)))))))))

(defn- code-after-index? [^String line ^long index]
  (let [len (.length line)]
    (loop [i (inc index)]
      (cond
        (>= i len) false
        (Character/isWhitespace (.charAt line i)) (recur (inc i))

        (and (= \- (.charAt line i))
             (< (inc i) len)
             (= \- (.charAt line (inc i))))
        (let [open (+ i 2)
              level (if (and (< open len) (= \[ (.charAt line open)))
                      (long-bracket-level line open len \[)
                      -1)
              end (if (neg? level) -1 (long-bracket-end line (+ open level 2) level))]
          (if (neg? end)
            false
            (recur end)))

        :else true))))

(defn- visual-column
  ^long [^String line ^long index ^long tab-spaces]
  (loop [i 0
         column 0]
    (if (= i index)
      column
      (recur (inc i)
             (if (= \tab (.charAt line i))
               (+ column (- tab-spaces (long (mod column tab-spaces))))
               (inc column))))))

(def ^:private lua-close-line-pattern
  #"^\s*((\b(elseif|else|end|until)\b)|[)}\]])")

(defn lua-indent-counts [^String line lex-state tab-spaces]
  (let [[tokens lex-state ^long last-code] (lua-lex-line line lex-state)
        in-long-bracket (:in-long-bracket lex-state)
        ;; A line whose last code character is a bare `=` leaves an assignment
        ;; unfinished, and a trailing comma leaves continuation punctuation.
        code (and (not (contains? #{:string :quote} (get in-long-bracket 1)))
                  (not (neg? last-code)))
        unfinished (when (and code (= \= (.charAt line last-code))
                              (or (zero? last-code)
                                  (case (.charAt line (dec last-code))
                                    (\= \~ \< \>) false
                                    true)))
                     :assignment)
        trailing-comma (and code (= \, (.charAt line last-code)))
        ;; Cancel matched pairs, leaving only structure that crosses this line.
        leftover (reduce (fn [stack t]
                           (let [top (peek stack)]
                             (if (and (= :close (t 0)) (some-> top (get 0) (= :open)))
                               (if (= (t 1) (top 1))
                                 (pop stack)
                                 stack)
                               (conj stack t))))
                         []
                         tokens)
        n (count leftover)
        closes (loop [i 0
                      closes []]
                 (if (or (= i n) (= :open ((leftover i) 0)))
                   closes
                   (recur (inc i) (conj closes ((leftover i) 1)))))
        ;; Everything past the leading closers is an opener, since a closer only
        ;; survives the reduce while nothing is open.
        opens (mapv (fn [t]
                      {:kind (t 1)
                       :bracket (contains? #{:paren :brace :bracket} (t 1))
                       :col (when-let [index (t 2)]
                              (when (code-after-index? line index)
                                (inc (visual-column line index tab-spaces))))})
                    (subvec leftover (count closes)))]
    {:closes closes
     :opens opens
     :leading (when (re-find lua-close-line-pattern line) (first closes))
     :unfinished unfinished
     :trailing-comma trailing-comma
     :has-code (not (neg? last-code))
     :lex-state lex-state
     :in-multiline-scope (boolean in-long-bracket)}))

(def lua-grammar
  {:name "Lua"
   :scope-name "source.lua"
   :indent {:counts lua-indent-counts
            :restart-scan? (fn [^String line]
                             (and (or (<= 0 (.indexOf line (int \[)))
                                      (<= 0 (.indexOf line (int \]))))
                                  (re-find #"\[=*\[|\]=*\]" line)))
            :end lua-close-line-pattern
            :multiline-scopes #{"string.quoted.other.multiline.lua" "comment.block.lua"
                                "string.quoted.double.lua" "string.quoted.single.lua"}}
   :line-comment "--"
   :auto-insert {:characters {\" \"
                              \' \'
                              \[ \]
                              \( \)
                              \{ \}}
                 :close-characters #{\" \' \] \) \}}
                 :exclude-scopes #{"punctuation.definition.string.quoted.begin.lua"
                                   "punctuation.definition.string.begin.lua"
                                   "string.quoted.other.multiline.lua"
                                   "string.quoted.double.lua"
                                   "string.quoted.single.lua"
                                   "constant.character.escape.lua"
                                   "punctuation.definition.comment.lua"
                                   "comment.block.lua"
                                   "comment.line.double-dash.lua"}
                 :open-scopes {\' "punctuation.definition.string.quoted.begin.lua"
                               \" "punctuation.definition.string.quoted.begin.lua"
                               \[ "punctuation.definition.string.begin.lua"}
                 :close-scopes {\' "punctuation.definition.string.quoted.end.lua"
                                \" "punctuation.definition.string.quoted.end.lua"
                                \] "punctuation.definition.string.end.lua"}}
   :completion-trigger-characters #{"."}
   :ignored-completion-trigger-characters #{"{" ","}
   :patterns [{:captures {1 {:name "keyword.control.lua"}
                          2 {:name "entity.name.function.scope.lua"}
                          3 {:name "entity.name.function.lua"}
                          4 {:name "punctuation.definition.parameters.begin.lua"}
                          5 {:name "variable.parameter.function.lua"}
                          6 {:name "punctuation.definition.parameters.end.lua"}}
               :match #"\b(function)(?:\s+([a-zA-Z_.:]+[.:])?([a-zA-Z_]\w*)\s*)?(\()([^)]*)(\))"
               :name "meta.function.lua"}
              {:match #"(?<![\d.])\s0x[a-fA-F\d]+|\b\d+(\.\d+)?([eE]-?\d+)?|\.\d+([eE]-?\d+)?"
               :name "constant.numeric.lua"}
              {:begin #"'"
               :begin-captures {0 {:name "punctuation.definition.string.quoted.begin.lua"}}
               :end #"'"
               :end-captures {0 {:name "punctuation.definition.string.quoted.end.lua"}}
               :name "string.quoted.single.lua"
               :patterns [{:match #"\\."
                           :name "constant.character.escape.lua"}]}
              {:begin #"\""
               :begin-captures {0 {:name "punctuation.definition.string.quoted.begin.lua"}}
               :end #"\""
               :end-captures {0 {:name "punctuation.definition.string.quoted.end.lua"}}
               :name "string.quoted.double.lua"
               :patterns [{:match #"\\."
                           :name "constant.character.escape.lua"}]}
              {:begin #"(?<!--)\[(=*)\["
               :begin-captures {0 {:name "punctuation.definition.string.begin.lua"}}
               :end #"\]\1\]"
               :end-captures {0 {:name "punctuation.definition.string.end.lua"}}
               :name "string.quoted.other.multiline.lua"}
              {:begin #"--\[(=*)\["
               :captures {0 {:name "punctuation.definition.comment.lua"}}
               :end #"\]\1\]"
               :name "comment.block.lua"}
              {:captures {1 {:name "punctuation.definition.comment.lua"}}
               :match #"(--).*"
               :name "comment.line.double-dash.lua"}
              {:match #"\b(and|or|not|break|do|else|for|if|elseif|return|then|repeat|while|until|end|function|local|in|goto)\b"
               :name "keyword.control.lua"}
              {:match #"(?<![^.]\.|:)\b([A-Z_][0-9A-Z_]*|false|nil|true|math\.(pi|huge))\b|(?<![.])\.{3}(?!\.)"
               :name "constant.language.lua"}
              {:match #"(?<![^.]\.|:)\b(self)\b"
               :name "variable.language.self.lua"}
              {:match #"(?<![^.]\.|:)\b(assert|collectgarbage|dofile|error|getfenv|getmetatable|ipairs|loadfile|loadstring|module|next|pairs|pcall|print|rawequal|rawget|rawset|require|select|setfenv|setmetatable|tonumber|tostring|type|unpack|xpcall)\b(?=\s*(?:[({\"']|\[\[))"
               :name "support.function.lua"}
              {:match #"(?<![^.]\.|:)\b(coroutine\.(create|resume|running|status|wrap|yield)|string\.(byte|char|dump|find|format|gmatch|gsub|len|lower|match|rep|reverse|sub|upper)|table\.(concat|insert|maxn|remove|sort)|math\.(abs|acos|asin|atan2?|ceil|cosh?|deg|exp|floor|fmod|frexp|ldexp|log|log10|max|min|modf|pow|rad|random|randomseed|sinh?|sqrt|tanh?)|io\.(close|flush|input|lines|open|output|popen|read|tmpfile|type|write)|os\.(clock|date|difftime|execute|exit|getenv|remove|rename|setlocale|time|tmpname)|package\.(cpath|loaded|loadlib|path|preload|seeall)|debug\.(debug|[gs]etfenv|[gs]ethook|getinfo|[gs]etlocal|[gs]etmetatable|getregistry|[gs]etupvalue|traceback))\b(?=\s*(?:[({\"']|\[\[))"
               :name "support.function.library.lua"}
              {:match #"\b([A-Za-z_]\w*)\b(?=\s*(?:[({\"']|\[\[))"
               :name "support.function.any-method.lua"}
              {:match #"(?<=[^.]\.|:)\b([A-Za-z_]\w*)"
               :name "variable.other.lua"}
              {:match #"\+|-|%|#|\*|\/|\^|==?|~=|<=?|>=?|(?<!\.)\.{2}(?!\.)"
               :name "keyword.operator.lua"}]})

(def lua-code-opts {:code {:grammar lua-grammar}})

(g/deftype ScriptPropertyType
  (s/enum :script-property-type-number
          :script-property-type-hash
          :script-property-type-url
          :script-property-type-vector3
          :script-property-type-vector4
          :script-property-type-quat
          :script-property-type-boolean
          :script-property-type-text
          :script-property-type-resource))

(defn- prop->key [p]
  (-> p :name properties/user-name->key))

(g/defnk produce-script-property-entries [^:unsafe _evaluation-context _this _node-id deleted? name resource-kind type value]
  (when-not deleted?
    (let [{:keys [basis-ref]} _evaluation-context
          project (project/get-project @basis-ref)
          workspace (project/workspace project _evaluation-context)
          prop-kw (properties/user-name->key name)
          prop-type (script-compilation/script-property-type->property-type type)
          edit-type (script-compilation/script-property-edit-type workspace prop-type resource-kind type _evaluation-context)
          error (script-compilation/validate-value-against-edit-type _node-id :value name value edit-type)
          go-prop-type (script-compilation/script-property-type->go-prop-type type)
          overridden? (g/node-property-overridden? _this :value)
          read-only? (not (g/node-override? _this))
          visible? (not deleted?)]
      ;; NOTE: :assoc-original-value? here tells the node internals that it
      ;; needs to assoc in the :original-value from the overridden node when
      ;; evaluating :_properties or :_declared-properties. This happens
      ;; automatically when the overridden property is in the properties map of
      ;; the OverrideNode, but in our case the ScriptNode is presenting a
      ;; property that resides on the ScriptPropertyNode, so there won't be an
      ;; entry in the properties map of the ScriptNode OverrideNode.
      {prop-kw {:assoc-original-value? overridden?
                :edit-type edit-type
                :error error
                :go-prop-type go-prop-type
                :node-id _node-id
                :prop-kw :value
                :label name
                :read-only? read-only?
                :type prop-type
                :value value
                :visible visible?}})))

(g/deftype NameNodeIDPair [(s/one s/Str "name") (s/one s/Int "node-id")])

(g/deftype NameNodeIDMap {s/Str s/Int})

(g/deftype ResourceKind (apply s/enum (keys script-compilation/resource-kind->workspace->extensions)))

(g/deftype ScriptPropertyEntries
  {s/Keyword {:node-id s/Int
              :go-prop-type properties/TGoPropType
              :type s/Any
              :value s/Any
              s/Keyword s/Any}})

;; Every declared `go.property("name", 0.0)` in the script code gets a
;; corresponding ScriptPropertyNode. This started as a workaround for the fact
;; that dynamic properties couldn't host the property setter required for
;; resource properties, but it turns out to have other benefits. Like the fact
;; you can edit a property name in the script and have the rename propagate to
;; all usages of the script.
(g/defnode ScriptPropertyNode
  ;; The deleted? property is used instead of deleting the ScriptPropertyNode so
  ;; that overrides in collections and game objects survive cut-paste operations
  ;; on the go.property declarations in the script code.
  (property deleted? g/Bool)
  (property edit-type g/Any)
  (property name g/Str)
  (property resource-kind ResourceKind)
  (property type ScriptPropertyType)
  (property value g/Any
            (value (g/fnk [type resource value]
                     ;; For resource properties we use the Resource from the
                     ;; connected ResourceNode in order to track renames, etc.
                     (case type
                       :script-property-type-resource resource
                       value)))
            (set (fn [evaluation-context self _old-value new-value]
                   ;; When assigning a resource property, we must make sure the
                   ;; assigned resource is built and included in the game.
                   (let [{:keys [basis-ref]} evaluation-context
                         project (project/get-project @basis-ref)]
                     (concat
                       (g/disconnect-sources @basis-ref self :resource)
                       (g/disconnect-sources @basis-ref self :resource-build-targets)
                       (when (resource/resource? new-value)
                         (:tx-data (project/connect-resource-node
                                     evaluation-context project new-value self
                                     [[:resource :resource]
                                      [:build-targets :resource-build-targets]]))))))))

  (input resource resource/Resource)
  (input resource-build-targets g/Any)

  (output build-targets g/Any (g/fnk [deleted? resource-build-targets type]
                                (when (and (not deleted?)
                                           (= :script-property-type-resource type))
                                  resource-build-targets)))
  (output name+node-id NameNodeIDPair (g/fnk [_node-id name] [name _node-id]))
  (output property-entries ScriptPropertyEntries :cached produce-script-property-entries))

(defmethod g/node-key ::ScriptPropertyNode [node-id evaluation-context]
  ;; By implementing this multi-method, overridden property values will be
  ;; restored on OverrideNode ScriptPropertyNodes when a script is reloaded from
  ;; disk during resource-sync. The node-key must be unique within the script.
  (g/node-value node-id :name evaluation-context))

(defn- detect-edits [old-info-by-name new-info-by-name]
  (into {}
        (filter (fn [[name new-info]]
                  (when-some [old-info (old-info-by-name name)]
                    (not= old-info new-info))))
        new-info-by-name))

(defn- detect-renames [old-info-by-removed-name new-info-by-added-name]
  (let [added-name-by-new-info (into {} (map (juxt val key)) new-info-by-added-name)]
    (into {}
          (keep (fn [[old-name old-info]]
                  (when-some [renamed-name (added-name-by-new-info old-info)]
                    [old-name renamed-name])))
          old-info-by-removed-name)))

(def ^:private xform-to-name-info-pairs (map (juxt :name #(dissoc % :name))))

(defn- edit-script-property [node-id type resource-kind value]
  (g/set-properties node-id :type type :resource-kind resource-kind :value value))

(defn- create-script-property [script-node-id name type resource-kind value]
  (g/make-nodes [node-id [ScriptPropertyNode :name name]]
    (edit-script-property node-id type resource-kind value)
    (g/connect node-id :_node-id script-node-id :nodes)
    (g/connect node-id :build-targets script-node-id :resource-property-build-targets)
    (g/connect node-id :name+node-id script-node-id :script-property-name+node-ids)
    (g/connect node-id :property-entries script-node-id :script-property-entries)))

(defn- update-script-properties [evaluation-context script-node-id old-value new-value]
  (assert (or (nil? old-value) (vector? old-value)))
  (assert (or (nil? new-value) (vector? new-value)))
  (let [old-info-by-name (into {} xform-to-name-info-pairs old-value)
        new-info-by-name (into {} xform-to-name-info-pairs new-value)
        old-info-by-removed-name (into {} (remove (comp (partial contains? new-info-by-name) key)) old-info-by-name)
        new-info-by-added-name (into {} (remove (comp (partial contains? old-info-by-name) key)) new-info-by-name)
        renamed-name-by-old-name (detect-renames old-info-by-removed-name new-info-by-added-name)
        removed-names (into #{} (remove renamed-name-by-old-name) (keys old-info-by-removed-name))
        added-info-by-name (apply dissoc new-info-by-added-name (vals renamed-name-by-old-name))
        edited-info-by-name (detect-edits old-info-by-name new-info-by-name)
        node-ids-by-name (g/node-value script-node-id :script-property-node-ids-by-name evaluation-context)]
    (concat
      ;; Renamed properties.
      (for [[old-name new-name] renamed-name-by-old-name
            :let [node-id (node-ids-by-name old-name)]]
        (g/set-property node-id :name new-name))

      ;; Added properties.
      (for [[name {:keys [resource-kind type value]}] added-info-by-name]
        (if-some [node-id (node-ids-by-name name)]
          (concat
            (g/set-property node-id :deleted? false)
            (edit-script-property node-id type resource-kind value))
          (create-script-property script-node-id name type resource-kind value)))

      ;; Edited properties (i.e. the default value or property type changed).
      (for [[name {:keys [resource-kind type value]}] edited-info-by-name
            :let [node-id (node-ids-by-name name)]]
        (edit-script-property node-id type resource-kind value))

      ;; Removed properties.
      (for [name removed-names
            :let [node-id (node-ids-by-name name)]]
        (g/set-property node-id :deleted? true)))))

(defn- lift-error [node-id [prop-kw {:keys [error] :as prop} :as property-entry]]
  (if (nil? error)
    property-entry
    (let [lifted-error (g/error-aggregate [error] :_node-id node-id :_label prop-kw :message (:message error) :value (:value error))]
      [prop-kw (assoc prop :error lifted-error)])))

(g/defnk produce-properties [_declared-properties _node-id script-properties script-property-entries]
  (cond
    (g/error? _declared-properties) _declared-properties
    (g/error? script-property-entries) script-property-entries
    :else (-> _declared-properties
              (update :properties into (map (partial lift-error _node-id)) script-property-entries)
              (update :display-order into (map prop->key) script-properties))))

(g/defnk produce-script-build-targets [^:unsafe _evaluation-context _node-id resource lines lua-preprocessors script-properties original-resource-property-build-targets]
  (let [{:keys [basis-ref]} _evaluation-context
        project (project/get-project @basis-ref)]
    (script-compilation/build-targets
      _node-id
      resource
      lines
      true
      lua-preprocessors
      script-properties
      original-resource-property-build-targets
      #(project/get-resource-node project % _evaluation-context)
      _evaluation-context)))

(g/defnk produce-lua-build-targets [^:unsafe _evaluation-context _node-id resource lines lua-preprocessors]
  (let [{:keys [basis-ref]} _evaluation-context
        project (project/get-project @basis-ref)]
    (script-compilation/build-targets
      _node-id
      resource
      lines
      false
      lua-preprocessors
      []
      []
      #(project/get-resource-node project % _evaluation-context)
      _evaluation-context)))

(defn region->breakpoint [resource region]
  (let [condition (:condition region)]
    (cond-> {:resource resource
             :row (data/breakpoint-row region)
             :enabled (:enabled region)}
      condition
      (assoc :condition condition))))

(g/defnk produce-breakpoints [resource regions]
  (coll/into-> regions []
    (filter data/breakpoint-region?)
    (map (partial region->breakpoint resource))))

(def ^:private xform-required-modules-to-proj-paths
  (comp (remove lua/preinstalled-modules)
        (map lua/lua-module->path)))

(g/defnode LuaCodeNode
  (inherits r/CodeEditorResourceNode)

  (input lua-preprocessors g/Any)
  (input script-intelligence-completions script-intelligence/ScriptCompletions)

  ;; Breakpoints output only consumed by project (array input of all code files)
  ;; and already cached there. Changing breakpoints and pulling project breakpoints
  ;; does imply a pass over all code nodes to produce new breakpoints, but does
  ;; not seem to be much of a perf issue.
  (output breakpoints project/Breakpoints produce-breakpoints)

  (output completions g/Any :cached (gu/passthrough script-intelligence-completions))
  (output required-module-info script-intelligence/RequiredModuleInfo :cached
          (g/fnk [_node-id resource lines]
            [_node-id
             (resource/proj-path resource)
             (with-open [reader (data/lines-reader lines)]
               (coll/into-> (lua-parser/modules reader) []
                 xform-required-modules-to-proj-paths))]))
  (output resource-with-lines script-annotations/ResourceWithLines (g/fnk [resource lines :as ret] ret)))

(g/defnode LuaNode
  (inherits LuaCodeNode)

  (output build-targets g/Any :cached produce-lua-build-targets))

(g/defnode ScriptNode
  (inherits LuaCodeNode)

  (input script-property-name+node-ids NameNodeIDPair :array)
  (input script-property-entries ScriptPropertyEntries :array)

  (input resource-property-resources resource/Resource :array)
  (input resource-property-build-targets g/Any :array :substitute gu/array-subst-remove-errors)
  (input original-resource-property-build-targets g/Any :array :substitute gu/array-subst-remove-errors)

  ;; Override the inherited lines setter to update script properties.
  (property lines types/Lines
            (dynamic visible (g/constantly false))
            (set (fn [evaluation-context self _old-value new-value]
                   (let [resource (g/node-value self :resource evaluation-context)
                         {:keys [basis-ref]} evaluation-context
                         source-value (g/node-value self :source-value evaluation-context)
                         lsp (lsp/get-lsp @basis-ref)
                         workspace (resource/workspace resource)
                         proj-path->resource (workspace/make-proj-path->resource-fn workspace evaluation-context)
                         lua-info (with-open [reader (data/lines-reader new-value)]
                                    (lua-parser/lua-info reader script-compilation/valid-resource-kind?))
                         script-properties (script-compilation/lua-info->script-properties lua-info proj-path->resource)]
                     (lsp/notify-lines-modified! lsp resource source-value new-value)
                     (g/set-property self :script-properties script-properties)))))

  (property script-properties g/Any
            (default [])
            (dynamic visible (g/constantly false))
            (set (fn [evaluation-context self old-value new-value]
                   (let [{:keys [basis-ref]} evaluation-context
                         project (project/get-project @basis-ref)]
                     (concat
                       (update-script-properties evaluation-context self old-value new-value)
                       (g/disconnect-sources @basis-ref self :original-resource-property-build-targets)
                       (for [{:keys [type value]} new-value
                             :when (and (= :script-property-type-resource type) (some? value))]
                         (:tx-data (project/connect-resource-node
                                     evaluation-context project value self
                                     [[:build-targets :original-resource-property-build-targets]]))))))))

  (output _properties g/Properties :cached produce-properties)
  (output build-targets g/Any :cached produce-script-build-targets)
  (output resource-property-build-targets g/Any (gu/passthrough resource-property-build-targets))
  (output script-property-entries ScriptPropertyEntries (g/fnk [script-property-entries] (reduce into {} script-property-entries)))
  (output script-property-node-ids-by-name NameNodeIDMap (g/fnk [script-property-name+node-ids] (into {} script-property-name+node-ids))))

(def script-defs [{:ext "script"
                   :node-type ScriptNode
                   :label (localization/message "resource.type.script")
                   :icon "icons/32/Icons_12-Script-type.png"
                   :icon-class :script
                   :category (localization/message "resource.category.scripts")
                   :reference-completions true
                   :tags #{:component :debuggable :non-embeddable :overridable-properties}
                   :tag-opts {:component {:transform-properties #{}}}}
                  {:ext "render_script"
                   :node-type LuaNode
                   :label (localization/message "resource.type.render-script")
                   :icon "icons/32/Icons_12-Script-type.png"
                   :icon-class :script
                   :category (localization/message "resource.category.scripts")
                   :tags #{:debuggable}}
                  {:ext "gui_script"
                   :node-type LuaNode
                   :label (localization/message "resource.type.gui-script")
                   :icon "icons/32/Icons_12-Script-type.png"
                   :icon-class :script
                   :category (localization/message "resource.category.scripts")
                   :tags #{:debuggable}}
                  {:ext "lua"
                   :node-type LuaNode
                   :label (localization/message "resource.type.lua")
                   :icon "icons/32/Icons_11-Script-general.png"
                   :icon-class :script
                   :category (localization/message "resource.category.scripts")
                   :annotations true
                   :reference-completions true
                   :tags #{:debuggable}}])

(defn- connect-fn
  [annotations reference-completions project self resource]
  (g/expand-ec
    (fn connect-script [evaluation-context]
      (let [script-intelligence (project/script-intelligence project evaluation-context)
            script-annotations (project/script-annotations project evaluation-context)]
        (e/concat
          (when reference-completions
            (g/connect self :required-module-info script-intelligence :required-module-infos))
          (when (and annotations (resource/zip-resource? resource))
            (g/connect self :resource-with-lines script-annotations :script-annotations)))))))

(defn- script-dependencies [_read-opts _owner-resource lines]
  (let [lua-info
        (with-open [reader (data/lines-reader lines)]
          (lua-parser/lua-info reader script-compilation/valid-resource-kind?))

        script-property-resource-proj-paths
        (coll/into-> (:script-properties lua-info) :eduction
          (filter #(= :script-property-type-resource (:type %)))
          (map :value)
          (filter resource/proj-path?))

        required-module-proj-paths
        (coll/into-> (:modules lua-info) :eduction
          xform-required-modules-to-proj-paths)]

    (-> {}
        (dependency-classifications/add :dependency required-module-proj-paths)
        (dependency-classifications/add :dependency script-property-resource-proj-paths))))

(defn- additional-load-fn [{:keys [code-preprocessor script-intelligence]} {self :node-id}]
  (e/concat
    (g/connect code-preprocessor :lua-preprocessors self :lua-preprocessors)
    (g/connect script-intelligence :lua-completions self :script-intelligence-completions)))

(defn register-resource-types [workspace]
  (for [def script-defs
        :let [args (-> def
                       (dissoc :annotations :reference-completions)
                       (assoc
                         :built-pb-class script-compilation/built-pb-class
                         :potential-dependencies {:dependency (conj script-compilation/resource-property-exts "lua")}
                         :dependencies-fn script-dependencies
                         :language "lua"
                         :connect-fn (partial connect-fn (:annotations def) (:reference-completions def))
                         :additional-load-fn additional-load-fn
                         :view-types [:code :default]
                         :view-opts lua-code-opts))]]
    (apply r/register-code-resource-type workspace (mapcat identity args))))
