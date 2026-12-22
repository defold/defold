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

(ns editor.editor-extensions.docs
  (:require [clojure.string :as string]
            [editor.editor-extensions.prefs-docs :as prefs-docs]
            [editor.editor-extensions.ui-docs :as ui-docs]
            [util.eduction :as e]))

(defn editor-script-docs
  "Returns a vector with script doc maps covering the editor API"
  []
  (let [node-param {:name "node"
                    :types ["string" "userdata"]
                    :doc "Either resource path (e.g. <code>\"/main/game.script\"</code>), or internal node id passed to the script by the editor"}
        property-param {:name "property"
                        :types ["string"]
                        :doc "Either <code>\"path\"</code>, <code>\"text\"</code>, or a property from the Outline view (hover the label to see its editor script name)"}
        http-status-param {:name "[status]"
                           :types ["integer"]
                           :doc "HTTP status code, an integer, default 200"}
        http-headers-param {:name "[headers]"
                            :types ["table<string, string>"]
                            :doc "HTTP response headers, a table from lower-case header names to header values"}
        http-response-param {:name "response" :types ["http.response"] :doc "HTTP response value, userdata"}
        resource-path-param {:name "resource_path"
                             :types ["string"]
                             :doc "Resource path (starting with <code>/</code>)"}
        transaction-step-param {:name "tx"
                                :types ["editor.transaction_step"]
                                :doc "A transaction step"}
        boolean-ret-param {:name "value" :types ["boolean"] :doc ""}]
    (vec
      (e/concat
        [{:name "editor"
          :type :module
          :description "The editor module, only available when the Lua code is run as [editor script](https://defold.com/manuals/editor-scripts/)."}
         {:name "editor.get"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [{:name "value"
                          :types ["any"]
                          :doc "property value"}]
          :description "Get a value of a node property inside the editor.\n\nSome properties might be read-only, and some might be unavailable in different contexts, so you should use `editor.can_get()` before reading them and `editor.can_set()` before making the editor set them."}
         {:name "editor.can_get"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [boolean-ret-param]
          :description "Check whether this property is exposed for reading on the supplied node or resource."}
         {:name "editor.properties"
          :type :function
          :parameters [node-param]
          :returnvalues [{:name "properties"
                          :types ["string[]"]
                          :doc "sorted unique editor property names available in the current context"}]
          :description "List property names for a node.\n\nThe result is context-sensitive and can vary by node/resource type and editor state. Returned names are readable with <code>editor.get(node, property)</code>. Mutating capabilities are per-property; use <code>editor.can_set()</code>, <code>editor.can_reset()</code>, <code>editor.can_add()</code>, and <code>editor.can_reorder()</code> to check which operations are supported."}
         {:name "editor.can_add"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [boolean-ret-param]
          :description "Check whether this list property supports add, clear, and remove operations on the supplied node."}
         {:name "editor.can_set"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [boolean-ret-param]
          :description "Check whether this property is exposed for setting on the supplied node."}
         {:name "editor.can_reorder"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [boolean-ret-param]
          :description "Check whether this list property supports reordering on the supplied node."}
         {:name "editor.can_reset"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [boolean-ret-param]
          :description "Check whether this property supports reset on the supplied node."}
         {:name "editor.schema"
          :type :typedef
          :types ["userdata"]
          :description "Editor preference schema"}
         {:name "editor.component"
          :type :typedef
          :types ["userdata"]
          :description "Editor UI component"}
         {:name "editor.transaction_step"
          :type :typedef
          :types ["userdata"]
          :description "Editor transaction step"}
         {:name "editor.tiles"
          :type :typedef
          :types ["userdata"]
          :description "Unbounded two-dimensional grid of tiles"}
         {:name "editor.image"
          :type :typedef
          :types ["userdata"]
          :description "Image loaded for reading by an editor script"}
         {:name "editor.message"
          :type :typedef
          :types ["userdata"]
          :description "Localizable editor message"}
         {:name "editor.pane"
          :type :typedef
          :types ["userdata"]
          :description "A pane contributed by an editor script"}
         {:name "editor.pane.location"
          :type :typedef
          :types ["\"left-top\"" "\"left-bottom\"" "\"right-top\"" "\"right-bottom\"" "\"bottom\""]
          :description "A location where an editor pane can be placed"}
         {:name "editor.pane.query"
          :type :struct
          :description "Match editor context and pass the requested values to the pane"
          :members [{:name "selection?" :types ["editor.command.query.selection"] :doc "request a matching selection from the pane's enclosing editor contexts"}
                    {:name "active_view?" :types ["editor.command.query.active_view"] :doc "request the active resource view"}]}
         {:name "editor.pane.context"
          :type :struct
          :description "The values matched by the pane query"
          :members [{:name "selection?" :types ["string" "userdata" "(string|userdata)[]"] :doc "the matched selection"}
                    {:name "active_view?" :types ["userdata"] :doc "the matched active resource view"}]}
         {:name "editor.pane.options"
          :type :struct
          :description "Options for an editor script pane"
          :members [{:name "id" :types ["string"] :doc "stable, nonempty identifier such as <code>\"tools.inspector\"</code>, unique across all panes (including built-in panes) and containing only letters, digits, <code>.</code>, <code>-</code>, <code>_</code> and <code>+</code>"}
                    {:name "title" :types ["string" "editor.message"] :doc "visible pane title"}
                    {:name "location" :types ["editor.pane.location"] :doc "initial placement in the editor"}
                    {:name "query?" :types ["editor.pane.query"] :doc "show the pane while the query matches"}
                    {:name "render" :types ["fun(opts:editor.pane.context):editor.component|nil"] :doc "return an embeddable component such as <code>editor.ui.label</code> or <code>editor.ui.vertical</code> (excluding <code>editor.ui.tab</code> and <code>editor.ui.dialog</code>), or <code>nil</code> to remove the tab and unmount its content"}]}
         {:name "editor.pane"
          :type :function
          :description "Create a pane. Return an array of panes from get_panes() in an editor script. Panes without a query receive an empty table in render. When a query stops matching, its tab disappears."
          :parameters [{:name "options" :types ["editor.pane.options"] :doc "pane options"}]
          :returnvalues [{:name "pane" :types ["editor.pane"] :doc "pane definition"}]}
         {:name "editor.command"
          :type :typedef
          :types ["userdata"]
          :description "An editor command"}
         {:name "editor.command.location"
          :type :typedef
          :types ["\"Assets\"" "\"Bundle\"" "\"Code\"" "\"Debug\"" "\"Edit\"" "\"Help\"" "\"Outline\"" "\"Project\"" "\"Scene\"" "\"View\""]
          :description "A location where an editor command can be displayed"}
         {:name "editor.command.context"
          :type :struct
          :description "Context provided to editor command handler functions"
          :members [{:name "selection?"
                     :types ["string" "userdata" "(string|userdata)[]"]
                     :doc "current selection, populated when requested by the command query"}
                    {:name "active_view?"
                     :types ["userdata"]
                     :doc "current active editor view, populated when requested by the command query"}
                    {:name "argument?"
                     :types ["any"]
                     :doc "command argument, populated when requested by the command query"}]}
         {:name "editor.command.query.selection"
          :type :struct
          :description "Selection requested by an editor command"
          :members [{:name "type"
                     :types ["\"resource\"" "\"outline\"" "\"scene\""]
                     :doc "selection type"}
                    {:name "cardinality"
                     :types ["\"one\"" "\"many\""]
                     :doc "\"one\" requires exactly one selected item; \"many\" returns all selected items"}]}
         {:name "editor.command.query.active_view"
          :type :struct
          :description "Active editor view requested by an editor command"
          :members [{:name "type"
                     :types ["\"code\"" "\"scene\"" "\"html\"" "\"form\""]
                     :doc "active editor view type"}]}
         {:name "editor.command.query"
          :type :struct
          :description "A query that controls command availability and provides context to its handler functions"
          :members [{:name "selection?"
                     :types ["editor.command.query.selection"]
                     :doc "current selection request"}
                    {:name "active_view?"
                     :types ["editor.command.query.active_view"]
                     :doc "current active editor view request"}
                    {:name "argument?"
                     :types ["true"]
                     :doc "set to true to provide the command argument to the handler functions"}]}
         {:name "editor.command.options"
          :type :struct
          :description "Options used to create an editor command"
          :members [{:name "label"
                     :types ["string" "editor.message"]
                     :doc "user-visible command name, either a string or a localization message"}
                    {:name "locations"
                     :types ["editor.command.location[]"]
                     :doc "non-empty list of locations where the command is displayed"}
                    {:name "query?"
                     :types ["editor.command.query"]
                     :doc "query that controls command availability and provides context to its handler functions"}
                    {:name "id?"
                     :types ["string"]
                     :doc "use a dot-separated command identifier such as <code>\"my-extension.do-stuff\"</code> to let users assign a shortcut."}
                    {:name "active?"
                     :types ["fun(opts:editor.command.context):boolean"]
                     :doc "function that additionally checks if a command is active in the current context. Keep it fast since the editor checks availability during UI interactions. For a <code>resource</code> selection query, a graph read that would load a resource raises a Lua error. Check metadata such as <code>path</code> here and defer reads that need the resource contents to <code>run</code>."}
                    {:name "run?"
                     :types ["fun(opts:editor.command.context):any"]
                     :doc "function that is invoked when the user decides to execute the command"}]}
         {:name "editor.command"
          :type :function
          :description "Create an editor command"
          :parameters [{:name "opts"
                        :types ["editor.command.options"]
                        :doc "command options"}]
          :returnvalues [{:name "command"
                          :types ["editor.command"]
                          :doc ""}]
          :examples "Print Git history for a file:
```
editor.command({
  label = \"Git History\",
  query = {
    selection = {
      type = \"resource\",
      cardinality = \"one\"
    }
  },
  run = function(opts)
    editor.execute(
      \"git\",
      \"log\",
      \"--follow\",
      \".\" .. editor.get(opts.selection, \"path\"),
      {reload_resources=false})
  end
})
```"}
         {:name "editor.resource_attributes.result"
          :type :struct
          :description "Project resource attributes"
          :members [{:name "exists"
                     :types ["boolean"]
                     :doc "whether a resource identified by the path exists in the project"}
                    {:name "is_file"
                     :types ["boolean"]
                     :doc "whether the resource represents a file with some content"}
                    {:name "is_directory"
                     :types ["boolean"]
                     :doc "whether the resource represents a directory"}]}
         {:name "editor.resource_attributes"
          :type :function
          :description "Query information about a project resource"
          :parameters [resource-path-param]
          :returnvalues [{:name "value"
                          :types ["editor.resource_attributes.result"]
                          :doc "resource attributes"}]}
         {:name "editor.resource_children"
          :type :function
          :description "List resource paths directly inside a folder or file. For example, a glTF file can contain meshes, materials, and images. Call this function on each returned path to explore all contents.\n\nReturns an empty list if there are no children. Throws an error if the path does not exist."
          :parameters [resource-path-param]
          :returnvalues [{:name "children"
                          :types ["string[]"]
                          :doc "child resource paths, starting with <code>/</code>"}]
          :examples "```\nlocal function walk(path)\n    print(path)\n    for _, child in ipairs(editor.resource_children(path)) do\n        walk(child)\n    end\nend\nwalk(\"/assets\")\n```"}
         {:name "editor.create_directory"
          :type :function
          :parameters [resource-path-param]
          :description "Create a directory if it does not exist, and all non-existent parent directories.\n\nThrows an error if the directory can't be created."
          :examples "```\neditor.create_directory(\"/assets/gen\")\n```"}
         {:name "editor.create_resources.resource"
          :type :typedef
          :types ["{[1]:string, [2]?:string}"]
          :description "A resource definition used by editor.create_resources"}
         {:name "editor.create_resources"
          :type :function
          :parameters [{:name "resources"
                        :types ["(string|editor.create_resources.resource)[]"]
                        :doc "resource paths (strings starting with <code>/</code>) or pairs containing a resource path and optional content"}]
          :description "Create resources (including non-existent parent directories).\n\nThrows an error if any of the provided resource paths already exist"
          :examples "Create a single resource from template:
```
editor.create_resources({
  \"/npc.go\"
})
```
Create multiple resources:
```
editor.create_resources({
  \"/npc.go\",
  \"/levels/1.collection\",
  \"/levels/2.collection\",
})
```
Create a resource with custom content:
```
editor.create_resources({
  {\"/npc.script\", \"go.property('hp', 100)\"}
})
```"}
         {:name "editor.delete_directory"
          :type :function
          :parameters [resource-path-param]
          :description "Delete a directory if it exists, and all existent child directories and files.\n\nThrows an error if the directory can't be deleted."
          :examples "```\neditor.delete_directory(\"/assets/gen\")\n```"}
         {:name "editor.external_file_attributes.result"
          :type :struct
          :description "External file attributes"
          :members [{:name "path"
                     :types ["string"]
                     :doc "resolved file path"}
                    {:name "exists"
                     :types ["boolean"]
                     :doc "whether there is a file system entry at the path"}
                    {:name "is_file"
                     :types ["boolean"]
                     :doc "whether the path corresponds to a file"}
                    {:name "is_directory"
                     :types ["boolean"]
                     :doc "whether the path corresponds to a directory"}]}
         {:name "editor.external_file_attributes"
          :type :function
          :description "Query information about file system path"
          :parameters [{:name "path"
                        :types ["string"]
                        :doc "External file path, resolved against project root if relative"}]
          :returnvalues [{:name "attributes"
                          :types ["editor.external_file_attributes.result"]
                          :doc "external file attributes"}]}
         {:name "editor.execute.options"
          :type :struct
          :description "Options for editor.execute"
          :members [{:name "reload_resources?"
                     :types ["boolean"]
                     :doc "whether the editor reloads resources from disk after the command is executed; defaults to true"}
                    {:name "out?"
                     :types ["\"pipe\"" "\"capture\"" "\"discard\""]
                     :doc "standard output mode; defaults to <code>\"pipe\"</code>"}
                    {:name "err?"
                     :types ["\"pipe\"" "\"stdout\"" "\"discard\""]
                     :doc "standard error output mode; defaults to <code>\"pipe\"</code>"}]}
         {:name "editor.execute"
          :type :function
          :parameters [{:name "command"
                        :types ["string"]
                        :doc "Shell command name to execute"}
                       {:name "[...]"
                        :types ["string"]
                        :doc "Optional shell command arguments"}
                       {:name "[options]"
                        :types ["editor.execute.options"]
                        :doc "execution options"}]
          :returnvalues [{:name "result"
                          :types ["nil" "string"]
                          :doc "If <code>out</code> option is set to <code>\"capture\"</code>, returns the output as string with trimmed trailing newlines. Otherwise, returns <code>nil</code>."}]
          :description "Execute a shell command.\n\nAny shell command arguments should be provided as separate argument strings to this function. If the exit code of the process is not zero, this function throws error. By default, the function returns `nil`, but it can be configured to capture the output of the shell command as string and return it — set `out` option to `\"capture\"` to do it.<br>By default, after this shell command is executed, the editor will reload resources from disk."
          :examples "Make a directory with spaces in it:\n```\neditor.execute(\"mkdir\", \"new dir\")\n```\nRead the git status:\n```\nlocal status = editor.execute(\"git\", \"status\", \"--porcelain\", {\n  reload_resources = false,\n  out = \"capture\"\n})\n```"}
         {:name "editor.bob"
          :type :function
          :parameters [{:name "[options]"
                        :types ["table<string, string|integer|boolean|(string|integer|boolean)[]>"]
                        :doc "table of command line options for bob, without the leading dashes (<code>--</code>). You can use snake_case instead of kebab-case for option keys. Only long option names are supported (i.e. <code>output</code>, not <code>o</code>). Supported value types are strings, integers and booleans. If an option takes no arguments, use a boolean (i.e. <code>true</code>). If an option may be repeated, you can use an array of values."}
                       {:name "[...]"
                        :types ["string"]
                        :doc "bob commands, e.g. <code>\"resolve\"</code> or <code>\"build\"</code>"}]
          :returnvalues []
          :description "Run bob the builder program\n\nFor the full documentation of the available commands and options, see [the bob manual](https://defold.com/manuals/bob/)."
          :examples "Print help in the console:\n```\neditor.bob({help = true})\n```\n\nBundle the game for the host platform:\n```\nlocal opts = {\n    archive = true,\n    platform = editor.platform\n}\neditor.bob(opts, \"distclean\", \"resolve\", \"build\", \"bundle\")\n```\nUsing snake_cased and repeated options:\n```\nlocal opts = {\n    archive = true,\n    platform = editor.platform,\n    build_server = \"https://build.my-company.com\",\n    settings = {\"test.ini\", \"headless.ini\"}\n}\neditor.bob(opts, \"distclean\", \"resolve\", \"build\")\n```\n"}
         {:name "editor.browse"
          :type :function
          :parameters [{:name "url"
                        :types ["string"]
                        :doc "http(s) or file URL"}]
          :description "Open a URL in the default browser or a registered application"}
         {:name "editor.open_external_file"
          :type :function
          :parameters [{:name "path"
                        :types ["string"]
                        :doc "file path"}]
          :description "Open a file in a registered application"}
         {:name "editor.platform"
          :type :variable
          :description "Editor platform id.\n\nA `string`, either:\n- `\"x86_64-win32\"`\n- `\"x86_64-macos\"`\n- `\"arm64-macos\"`\n- `\"x86_64-linux\"`"}
         {:name "editor.save"
          :type :function
          :parameters []
          :description "Persist any unsaved changes to disk"}
         {:name "editor.fetch_libraries"
          :type :function
          :parameters []
          :description "Download the latest version of the project library dependencies and reload library-provided editor scripts.\n\nThis function may replace library-provided editor commands, hooks, routes, and UI contributed by editor scripts, so it should typically be the last operation performed by a command."}
         {:name "editor.transact"
          :type :function
          :parameters [{:name "txs"
                        :types ["editor.transaction_step[]"]
                        :doc "An array of transaction steps created using <code>editor.tx.*</code> functions"}]
          :description "Change the editor state in a single, undoable transaction"}
         {:name "editor.tx"
          :type :module
          :description "The editor module that defines function for creating transaction steps for `editor.transact()` function."}
         {:name "editor.tx.set"
          :type :function
          :parameters [node-param
                       property-param
                       {:name "value"
                        :types ["any"]
                        :doc "A new value for the property"}]
          :returnvalues [transaction-step-param]
          :description "Create transaction step that will set the node's property to a supplied value when transacted with `editor.transact()`."}
         {:name "editor.tx.add"
          :type :function
          :parameters [node-param
                       property-param
                       {:name "value"
                        :types ["table<string, any>"]
                        :doc "Added item for the property, a table from property key to either a valid <code>editor.tx.set()</code>-able value, or an array of valid <code>editor.tx.add()</code>-able values"}]
          :returnvalues [transaction-step-param]
          :description "Create a transaction step that will add a child item to a node's list property when transacted with `editor.transact()`."}
         {:name "editor.tx.clear"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [transaction-step-param]
          :description "Create a transaction step that will remove all items from node's list property when transacted with `editor.transact()`."}
         {:name "editor.tx.remove"
          :type :function
          :parameters [node-param property-param (assoc node-param :name "child_node")]
          :returnvalues [transaction-step-param]
          :description "Create a transaction step that will remove a child node from the node's list property when transacted with `editor.transact()`."}
         {:name "editor.tx.reorder"
          :type :function
          :parameters [node-param property-param {:name "child_nodes" :types ["any[]"] :doc "array of child nodes (the same as returned by <code>editor.get(node, property)</code>) in new order"}]
          :returnvalues [transaction-step-param]
          :description "Create a transaction step that reorders child nodes in a node list defined by the property if supported (see <code>editor.can_reorder()</code>)"}
         {:name "editor.tx.reset"
          :type :function
          :parameters [node-param property-param]
          :returnvalues [transaction-step-param]
          :description "Create a transaction step that will reset an overridden property to its default value when transacted with `editor.transact()`."}
         {:name "editor.version"
          :type :variable
          :description "A string, version name of Defold"}
         {:name "editor.engine_sha1"
          :type :variable
          :description "A string, SHA1 of Defold engine"}
         {:name "editor.editor_sha1"
          :type :variable
          :description "A string, SHA1 of Defold editor"}
         {:name "editor.ui"
          :type :module
          :description "Module with functions for creating UI elements in the editor"}
         {:name "editor.ui.open_resource"
          :type :function
          :description "Open a resource using its primary or selected view, either in the editor or in a third-party app. Code and Text views accept a one-based cursor or range in <code>args</code>: <code>{line = 42}</code>, <code>{line = 42, column = 12}</code>, or <code>{from = {line = 42, column = 12}, to = {line = 43, column = 4}}</code>"
          :parameters [resource-path-param
                       {:name "[view]"
                        :types ["string"]
                        :doc "View to open: <code>\"code\"</code>, <code>\"text\"</code>, <code>\"scene\"</code>, <code>\"html\"</code>, or <code>\"form\"</code>"}
                       {:name "[args]"
                        :types ["any"]
                        :doc "View-specific open arguments; requires <code>view</code>. Currently supported by Code and Text views."}]}]
        (e/map
          (fn [[enum-id enum-values]]
            (let [id (ui-docs/->screaming-snake-case enum-id)]
              {:name (str "editor.ui." id)
               :type :enum
               :types ["string"]
               :members (into []
                              (map (fn [enum-value]
                                     {:name (str "editor.ui."
                                                 id
                                                 "."
                                                 (ui-docs/->screaming-snake-case enum-value))
                                      :doc (format "`\"%s\"`" (name enum-value))}))
                              enum-values)
               :description (str "Constants for "
                                 (string/replace (name enum-id) \- \space)
                                 " enums")}))
          ui-docs/enums)
        (ui-docs/script-docs)
        (prefs-docs/script-docs)
        [{:name "http"
          :type :module
          :description "HTTP client and editor's HTTP server-related functionality"}
         {:name "http.response"
          :type :typedef
          :types ["userdata"]
          :description "HTTP server response"}
         {:name "http.route"
          :type :typedef
          :types ["userdata"]
          :description "HTTP server route"}
         {:name "http.server.request"
          :type :struct
          :description "HTTP server request"
          :members [{:name "[string]"
                     :types ["any"]
                     :doc "route path parameter extracted from a path pattern"}
                    {:name "path"
                     :types ["string"]
                     :doc "full matched path, starting with <code>/</code>"}
                    {:name "method"
                     :types ["string"]
                     :doc "HTTP request method, e.g. <code>\"POST\"</code>"}
                    {:name "headers"
                     :types ["table<string, string|string[]>"]
                     :doc "request headers, keyed by lowercase header name"}
                    {:name "query?"
                     :types ["string"]
                     :doc "query string"}
                    {:name "body?"
                     :types ["any"]
                     :doc "request body, whose type depends on the route's <code>as</code> argument"}]}
         {:name "http.server.handler"
          :type :typedef
          :types ["fun(request:http.server.request):(http.response|integer|nil, table<string, string>|nil, string|nil)"]
          :description "HTTP server request handler"}
         {:name "http.request.method"
          :type :typedef
          :types ["\"GET\"" "\"POST\"" "\"PUT\"" "\"PATCH\"" "\"DELETE\"" "\"HEAD\"" "\"OPTIONS\"" "string"]
          :description "HTTP request method, either a common method or a custom method string"}
         {:name "http.request.options"
          :type :struct
          :description "Options for http.request"
          :members [{:name "method?"
                     :types ["http.request.method"]
                     :doc "request method, defaults to <code>\"GET\"</code>"}
                    {:name "headers?"
                     :types ["table<string, string>"]
                     :doc "request headers"}
                    {:name "body?"
                     :types ["string"]
                     :doc "request body"}
                    {:name "as?"
                     :types ["\"string\"" "\"json\""]
                     :doc "response body converter; mutually exclusive with <code>path</code>"}
                    {:name "path?"
                     :types ["string"]
                     :doc "destination file path, resolved against project root if relative; mutually exclusive with <code>as</code>"}]}
         {:name "http.request.response"
          :type :struct
          :description "Response returned by http.request"
          :members [{:name "status"
                     :types ["integer"]
                     :doc "response code"}
                    {:name "headers"
                     :types ["table<string, string|string[]>"]
                     :doc "response headers, where keys are lowercase and repeated headers have arrays of values"}
                    {:name "body?"
                     :types ["any"]
                     :doc "response body, present only when the <code>as</code> option was provided"}
                    {:name "path?"
                     :types ["string"]
                     :doc "resolved absolute destination path, present after a successful response was written using the <code>path</code> option"}]}
         {:name "http.request"
          :type :function
          :description "Perform an HTTP request"
          :parameters [{:name "url"
                        :types ["string"]
                        :doc "request URL"}
                       {:name "[opts]"
                        :types ["http.request.options"]
                        :doc "request options"}]
          :returnvalues [{:name "response"
                          :types ["http.request.response"]
                          :doc "HTTP response"}]}
         {:name "http.server"
          :type :module
          :description "Editor's HTTP server-related functionality"}
         {:name "http.server.local_url"
          :type :constant
          :types ["string"]
          :description "Editor's HTTP server local url"}
         {:name "http.server.port"
          :type :constant
          :types ["integer"]
          :description "Editor's HTTP server port"}
         {:name "http.server.url"
          :type :constant
          :types ["string"]
          :description "Editor's HTTP server url"}
         {:name "http.server.external_file_response"
          :type :function
          :description "Create HTTP response that will stream the content of a file defined by the path"
          :parameters [{:name "path"
                        :types ["string"]
                        :doc "External file path, resolved against project root if relative"}
                       http-status-param
                       http-headers-param]
          :returnvalues [http-response-param]}
         {:name "http.server.json_response"
          :type :function
          :description "Create HTTP response with a JSON value"
          :parameters [{:name "value"
                        :types ["any"]
                        :doc "Any Lua value that may be represented as JSON"}
                       http-status-param
                       http-headers-param]
          :returnvalues [http-response-param]}
         {:name "http.server.resource_response"
          :type :function
          :description "Create HTTP response that will stream the content of a resource defined by the resource path"
          :parameters [resource-path-param
                       http-status-param
                       http-headers-param]
          :returnvalues [http-response-param]}
         {:name "http.server.response"
          :type :function
          :description "Create HTTP response"
          :parameters [http-status-param
                       http-headers-param
                       {:name "[body]"
                        :types ["string"]
                        :doc "HTTP response body"}]
          :returnvalues [http-response-param]}
         {:name "http.server.route"
          :type :function
          :description "Create route definition for the editor's HTTP server"
          :parameters [{:name "path"
                        :types ["string"]
                        :doc "HTTP URI path, starts with <code>/</code>; may include path patterns (<code>{name}</code> for a single segment and <code>{*name}</code> for the rest of the request path) that will be extracted from the path and provided to the handler as a part of the request"}
                       {:name "[method]"
                        :types ["string"]
                        :doc "HTTP request method, default <code>\"GET\"</code>"}
                       {:name "[as]"
                        :types ["\"string\"" "\"json\""]
                        :doc "Request body converter, either <code>\"string\"</code> or <code>\"json\"</code>; the body will be discarded if not specified"}
                       {:name "[openapi]"
                        :types ["table<string, any>"]
                        :doc "Optional OpenAPI Operation Object for this route method, exposed from <code>/openapi.json</code>. Must follow <code>https://spec.openapis.org/oas/v3.0.3.html#operation-object</code>."}
                       {:name "handler"
                        :types ["http.server.handler"]
                        :doc "Request handler. Return either a single response value or arguments accepted by <code>http.server.response()</code>."}]
          :returnvalues [{:name "route" :types ["http.route"] :doc "HTTP server route"}]
          :examples "Receive JSON and respond with JSON:
```
http.server.route(
  \"/json\", \"POST\", \"json\",
  function(request)
    pprint(request.body)
    return 200
  end
)
```
Extract parts of the path:
```
http.server.route(
  \"/users/{user}/orders\",
  function(request)
    print(request.user)
  end
)
```
Simple file server:
```
http.server.route(
  \"/files/{*file}\",
  function(request)
    local attrs = editor.external_file_attributes(request.file)
    if attrs.is_file then
      return http.server.external_file_response(request.file)
    elseif attrs.is_directory then
      return 400
    else
      return 404
    end
  end
)
```"}
         {:name "image"
          :type :module
          :description "Module for reading image files from editor scripts"}
         {:name "image.load_file"
          :type :function
          :description "Load an image file for reading"
          :parameters [{:name "path"
                        :types ["string"]
                        :doc "External file path, resolved against project root if relative"}]
          :returnvalues [{:name "image"
                          :types ["editor.image"]
                          :doc "image userdata"}]}
         {:name "image.size"
          :type :function
          :description "Return the width and height of a loaded image."
          :parameters [{:name "image"
                        :types ["editor.image"]
                        :doc "image userdata returned by <code>image.load_file()</code>"}]
          :returnvalues [{:name "width"
                          :types ["integer"]
                          :doc "image width in pixels"}
                         {:name "height"
                          :types ["integer"]
                          :doc "image height in pixels"}]}
         {:name "image.pixel"
          :type :function
          :description "Return the color of a pixel from a loaded image.\n\nCoordinates are 1-based, with <code>1, 1</code> at the top-left corner."
          :parameters [{:name "image"
                        :types ["editor.image"]
                        :doc "image userdata returned by <code>image.load_file()</code>"}
                       {:name "x"
                        :types ["integer"]
                        :doc "1-based horizontal pixel coordinate"}
                       {:name "y"
                        :types ["integer"]
                        :doc "1-based vertical pixel coordinate"}]
          :returnvalues [{:name "r"
                          :types ["integer"]
                          :doc "red channel, 0-255"}
                         {:name "g"
                          :types ["integer"]
                          :doc "green channel, 0-255"}
                         {:name "b"
                          :types ["integer"]
                          :doc "blue channel, 0-255"}
                         {:name "a"
                          :types ["integer"]
                          :doc "alpha channel, 0-255"}]}
         {:name "image.pixels"
          :type :function
          :description "Iterate over pixels in a loaded image.\n\nThe iterator returns pixels row by row from top-left to bottom-right. Coordinates are 1-based."
          :parameters [{:name "image"
                        :types ["editor.image"]
                        :doc "image userdata returned by <code>image.load_file()</code>"}]
          :returnvalues [{:name "iterator"
                          :types ["function"]
                          :doc "iterator function returning <code>x, y, r, g, b, a</code> for each pixel"}]
          :examples "```
local img = image.load_file(\"assets/source.png\")
local width, height = image.size(img)
for x, y, r, g, b, a in image.pixels(img) do
  print(x, y, r, g, b, a)
end
```"}
         {:name "json"
          :type :module
          :description "Module for encoding or decoding values in JSON format"}
         {:name "json.decode.options"
          :type :struct
          :description "Options for json.decode"
          :members [{:name "all?"
                     :types ["boolean"]
                     :doc "if true, decodes all JSON values in a string and returns an array"}]}
         {:name "json.decode"
          :type :function
          :description "Decode JSON string to Lua value"
          :parameters [{:name "json"
                        :types ["string"]
                        :doc "json data"}
                       {:name "[options]"
                        :types ["json.decode.options"]
                        :doc "decoding options"}]}
         {:name "json.encode"
          :type :function
          :description "Encode Lua value to JSON string"
          :parameters [{:name "value"
                        :types ["any"]
                        :doc "any Lua value that may be represented as JSON"}]}
         {:name "pprint"
          :type :function
          :description "Pretty-print Lua values"
          :parameters [{:name "..."
                        :types ["any"]
                        :doc "Lua values to pretty-print"}]}]
        (let [message-pattern-ret {:name "message"
                                   :types ["editor.message"]
                                   :doc "a userdata value that, when stringified with <code>tostring()</code>, will produce a localized text according to the currently selected language in the editor"}
              localizable-value-doc "<code>nil</code>, <code>boolean</code>, <code>number</code>, <code>string</code>, or another <code>message</code> instance"
              localizable-items-doc (str "array of values; each value may be " localizable-value-doc)]
          [{:name "localization"
            :type :module
            :description "Module for producing localizable messages for editor localization"}
           {:name "localization.message"
            :type :function
            :description "Create a message pattern for a localization key defined in an `.editor_localization` file; the actual localization happens when the returned value is stringified"
            :parameters [{:name "key"
                          :types ["string"]
                          :doc "localization key defined in an <code>.editor_localization</code> file"}
                         {:name "[vars]"
                          :types ["table<string, nil|boolean|number|string|editor.message>"]
                          :doc (str "optional table with variables to be substituted in the localized string that uses <a href=\"https://unicode-org.github.io/icu/userguide/format_parse/messages/\">ICU Message Format</a> syntax; keys must be strings; values must be either " localizable-value-doc)}]
            :returnvalues [message-pattern-ret]}
           {:name "localization.and_list"
            :type :function
            :description "Create a message pattern that renders a list with the \"and\" conjunction (for example: a, b, and c) once it is stringified"
            :parameters [{:name "items"
                          :types ["(nil|boolean|number|string|editor.message)[]"]
                          :doc localizable-items-doc}]
            :returnvalues [message-pattern-ret]}
           {:name "localization.or_list"
            :type :function
            :description "Create a message pattern that renders a list with the \"or\" conjunction (for example: a, b, or c) once it is stringified"
            :parameters [{:name "items"
                          :types ["(nil|boolean|number|string|editor.message)[]"]
                          :doc localizable-items-doc}]
            :returnvalues [message-pattern-ret]}
           {:name "localization.concat"
            :type :function
            :description "Create a message pattern that concatenates values (similar to <code>table.concat</code>) and performs the actual concatenation when stringified"
            :parameters [{:name "items"
                          :types ["(nil|boolean|number|string|editor.message)[]"]
                          :doc localizable-items-doc}
                         {:name "[separator]"
                          :types ["nil" "boolean" "number" "string" "editor.message"]
                          :doc "optional separator inserted between values; defaults to an empty string"}]
            :returnvalues [message-pattern-ret]}])
        (when (System/getProperty "defold.dev")
          ;; Dev-only docs
          [{:name "editor.bundle.abort_message"
            :type :variable
            :description "Error message the signifies bundle abort that is not an error"}
           {:name "editor.bundle.assoc"
            :type :function
            :description "Immutably set a key to value in a table"
            :parameters [{:name "table"
                          :types ["table<any, any>"]
                          :doc "the table"}
                         {:name "key"
                          :types ["any"]
                          :doc "the key"}
                         {:name "value"
                          :types ["any"]
                          :doc "the value"}]
            :returnvalues [{:name "table"
                            :types ["table<any, any>"]
                            :doc "New table if it should be changed by assoc, or the input table otherwise"}]}
           {:name "editor.bundle.assoc_in"
            :type :function
            :description "Immutably set a value to a nested path in a table"
            :parameters [{:name "table"
                          :types ["table<any, any>"]
                          :doc "the table"}
                         {:name "keys"
                          :types ["any[]"]
                          :doc "the keys"}
                         {:name "value"
                          :types ["any"]
                          :doc "the value"}]
            :returnvalues [{:name "table"
                            :types ["table<any, any>"]
                            :doc "New table if it should be changed by assoc_in, or the input table otherwise"}]}
           {:name "editor.bundle.make_to_string_lookup"
            :type :function
            :description "Make stringifier function that first performs the label lookup in a provided table"
            :parameters [{:name "table"
                          :types ["table<any, string|editor.message>"]
                          :doc "table from values to their corresponding string or localization message representation"}]
            :returnvalues [{:name "to_string"
                            :types ["fun(value:any):string|editor.message"]
                            :doc "stringifier function"}]}
           {:name "editor.bundle.select_box"
            :type :function
            :description "Helper function for creating a select box component"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "config table"}
                         {:name "set_config" :types ["function"] :doc "config setter"}
                         {:name "key" :types ["string"] :doc "config key for the selected value"}
                         {:name "options" :types ["any[]"] :doc "select box options"}
                         {:name "to_string" :types ["function"] :doc "option stringifier"}
                         {:name "[rest_props]" :types ["table<string, any>"] :doc "extra props for <code>editor.ui.select_box</code>"}]
            :returnvalues [{:name "select_box" :types ["editor.component"] :doc "UI component"}]}
           {:name "editor.bundle.check_box"
            :type :function
            :description "Helper function for creating a check box component"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "config table"}
                         {:name "set_config" :types ["function"] :doc "config setter"}
                         {:name "key" :types ["string"] :doc "config key for the selected value"}
                         {:name "text" :types ["string"] :doc "check box label text"}
                         {:name "[rest_props]" :types ["table<string, any>"] :doc "extra props for <code>editor.ui.check_box</code>"}]
            :returnvalues [{:name "check_box" :types ["editor.component"] :doc "UI component"}]}
           {:name "editor.bundle.set_element_check_box"
            :type :function
            :description "Helper function for creating a check box for an enum value of set config key"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "bundle config"}
                         {:name "set_config" :types ["function"] :doc "config setter"}
                         {:name "key" :types ["string"] :doc "config key for the set"}
                         {:name "element" :types ["string"] :doc "enum value in the set"}
                         {:name "text" :types ["string"] :doc "check box label text"}
                         {:name "[error]" :types ["string"] :doc "error message"}]
            :returnvalues [{:name "check_box" :types ["editor.component"] :doc "UI component"}]}
           {:name "editor.bundle.external_file_field"
            :type :function
            :description "Helper function for creating an external file field component"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "bundle config"}
                         {:name "set_config" :types ["function"] :doc "config setter"}
                         {:name "key" :types ["string"] :doc "config key for the set"}
                         {:name "[error]" :types ["string"] :doc "error message"}
                         {:name "[rest_props]" :types ["table<string, any>"] :doc "extra props for <code>editor.ui.external_file_field</code>"}]
            :returnvalues [{:name "external_file_field" :types ["editor.component"] :doc "UI component"}]}
           {:name "editor.bundle.dialog"
            :type :function
            :description "Helper function for creating a bundle dialog component"
            :parameters [{:name "heading" :types ["string"] :doc "dialog heading text"}
                         {:name "config" :types ["table<string, any>"] :doc "bundle config"}
                         {:name "hint" :types ["string" "nil"] :doc "dialog hint text"}
                         {:name "error" :types ["string" "nil"] :doc "dialog error text"}
                         {:name "rows" :types ["(editor.component|false)[][]"] :doc "grid rows of UI elements, dialog content"}]
            :returnvalues [{:name "dialog" :types ["editor.component"] :doc "UI component"}]}
           {:name "editor.bundle.grid_row"
            :type :function
            :description "Return a 2-element array that represents a single grid row in a bundle dialog"
            :parameters [{:name "text"
                          :types ["string" "nil"]
                          :doc "optional string label"}
                         {:name "content"
                          :types ["editor.component" "editor.component[]"]
                          :doc "either a single UI component, or an array of components (will be laid out vertically)"}]
            :returnvalues [{:name "row"
                            :types ["(editor.component|false)[]"]
                            :doc "a single grid row"}]}
           {:name "editor.bundle.desktop_variant_grid_row"
            :type :function
            :description "Create a grid row for the desktop variant setting"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "config table with <code>variant</code> key"}
                         {:name "set_config" :types ["function"] :doc "config setter"}]
            :returnvalues [{:name "row" :types ["(editor.component|false)[]"] :doc "grid row"}]}
           {:name "editor.bundle.common_variant_grid_row"
            :type :function
            :description "Create a grid row for the common variant setting"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "config map with <code>variant</code> key"}
                         {:name "set_config" :types ["function"] :doc "config setter"}]
            :returnvalues [{:name "row" :types ["(editor.component|false)[]"] :doc "grid row"}]}
           {:name "editor.bundle.texture_compression_grid_row"
            :type :function
            :description "Create a grid row for the texture compression setting"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "config map with <code>texture_compression</code> key"}
                         {:name "set_config" :types ["function"] :doc "config setter"}]
            :returnvalues [{:name "row" :types ["(editor.component|false)[]"] :doc "grid row"}]}
           {:name "editor.bundle.check_boxes_grid_row"
            :type :function
            :description "Create a grid row for the common boolean settings"
            :parameters [{:name "config" :types ["table<string, any>"] :doc "bundle config"}
                         {:name "set_config" :types ["function"] :doc "config setter"}]
            :returnvalues [{:name "row" :types ["(editor.component|false)[]"] :doc "grid row"}]}
           {:name "editor.bundle.config"
            :type :function
            :description "Get bundle config, optionally showing a dialog to edit the config"
            :parameters [{:name "requested_dialog"
                          :types ["boolean"]
                          :doc "whether the user explicitly requested a dialog"}
                         {:name "prefs_key"
                          :types ["string"]
                          :doc "preference key used for loading the bundle config"}
                         {:name "dialog_component"
                          :types ["editor.component"]
                          :doc "UI component for the dialog, will receive <code>config</code> and (optional) <code>errors</code> props"}
                         {:name "[errors_fn]"
                          :types ["function"]
                          :doc "error checking predicate, takes config as an argument; if returns truthy value, it will be passed as a prop to <code>dialog_component</code>"}]
            :returnvalues [{:name "config"
                            :types ["any"]}]}
           {:name "editor.bundle.output_directory"
            :type :function
            :description "Get bundle output directory, optionally showing a directory selection dialog"
            :parameters [{:name "requested_dialog"
                          :types ["boolean"]
                          :doc "whether the user explicitly requested a dialog"}
                         {:name "output_subdir"
                          :types ["string"]
                          :doc "output subdir, usually a platform name"}]}
           {:name "editor.bundle.create"
            :type :function
            :description "Create bob bundle"
            :parameters [{:name "config"
                          :types ["table<string, any>"]
                          :doc "bundle config"}
                         {:name "output_directory"
                          :types ["string"]
                          :doc "bundle output directory"}
                         {:name "extra_bob_opts"
                          :types ["table<string, string|integer|boolean|(string|integer|boolean)[]>"]
                          :doc "extra bob opts, presumably produced from config"}]}
           {:name "editor.bundle.command"
            :type :function
            :description "Create bundle command definition"
            :parameters [{:name "label"
                          :types ["string"]
                          :doc "Command label, as presented in the UI"}
                         {:name "id"
                          :types ["string"]
                          :doc "Command id, e.g. <code>\"bundle-my-platform\"</code>, used for re-bundling"}
                         {:name "fn"
                          :types ["function"]
                          :doc "bundle function, will receive a <code>requested_dialog</code> boolean argument"}
                         {:name "[rest]"
                          :types ["table<string, any>"]
                          :doc "extra keys for the command definition, e.g. <code>active</code>"}]}
           {:name "editor.bundle.desktop_variant_schema"
            :type :variable
            :description "prefs schema for desktop bundle variants"}
           {:name "editor.bundle.common_variant_schema"
            :type :variable
            :description "prefs schema for common bundle variants"}
           {:name "editor.bundle.config_schema"
            :type :function
            :description "Helper function for constructing prefs schema for new bundle dialogs"
            :parameters [{:name "variant_schema" :types ["editor.schema"] :doc "bundle variant schema"}
                         {:name "[properties]" :types ["table<string, editor.schema>" "nil"] :doc "extra config properties"}]
            :returnvalues [{:name "schema" :types ["editor.schema"] :doc "full project-scoped bundle schema, combining the supplied variant schema with the standard bundle properties"}]}])
        (let [tiles-param {:name "tiles" :types ["editor.tiles"] :doc "unbounded 2d grid of tiles"}
              x-param {:name "x" :types ["integer"] :doc "x coordinate of a tile"}
              y-param {:name "y" :types ["integer"] :doc "y coordinate of a tile"}
              tile-doc "1-indexed tile index of a tilemap's tilesource"
              tile-param {:name "tile_index" :types ["integer"] :doc tile-doc}]
          [{:name "tilemap"
            :type :module
            :description "Module for manipulating tilemaps"}
           {:name "tilemap.tiles"
            :type :module
            :description "Module for manipulating tiles on a tilemap layer"}
           {:name "tilemap.tiles.get_info.result"
            :type :struct
            :description "Full tile information returned by tilemap.tiles.get_info"
            :members [{:name "index" :types ["integer"] :doc tile-doc}
                      {:name "h_flip" :types ["boolean"] :doc "horizontal flip"}
                      {:name "v_flip" :types ["boolean"] :doc "vertical flip"}
                      {:name "rotate_90" :types ["boolean"] :doc "whether the tile is rotated 90 degrees clockwise"}]}
           {:name "tilemap.tiles.set.info"
            :type :struct
            :description "Tile information accepted by tilemap.tiles.set"
            :members [{:name "index" :types ["integer"] :doc tile-doc}
                      {:name "h_flip?" :types ["boolean"] :doc "horizontal flip"}
                      {:name "v_flip?" :types ["boolean"] :doc "vertical flip"}
                      {:name "rotate_90?" :types ["boolean"] :doc "whether the tile is rotated 90 degrees clockwise"}]}
           {:name "tilemap.tiles.new"
            :type :function
            :description "Create a new unbounded 2d grid data structure for storing tilemap layer tiles"
            :parameters []
            :returnvalues [tiles-param]}
           {:name "tilemap.tiles.get_tile"
            :type :function
            :description "Get a tile index at a particular coordinate"
            :parameters [tiles-param x-param y-param]
            :returnvalues [tile-param]}
           {:name "tilemap.tiles.get_info"
            :type :function
            :description "Get full information from a tile at a particular coordinate"
            :parameters [tiles-param x-param y-param]
            :returnvalues [{:name "info"
                            :types ["tilemap.tiles.get_info.result" "nil"]
                            :doc "full tile information, or nil if no tile is set at the coordinate"}]}
           {:name "tilemap.tiles.iterator"
            :type :function
            :description "Create an iterator over all tiles in a tiles data structure\n\nWhen iterating using for loop, each iteration returns x, y and tile index of a tile in a tile map"
            :parameters [tiles-param]
            :returnvalues [{:name "iter" :types ["function"] :doc "iterator"}]
            :examples "Iterate over all tiles in a tile map:
```
local layers = editor.get(\"/level.tilemap\", \"layers\")
for i = 1, #layers do
  local tiles = editor.get(layers[i], \"tiles\")
  for x, y, i in tilemap.tiles.iterator(tiles) do
    print(x, y, i)
  end
end
```"}
           {:name "tilemap.tiles.clear"
            :type :function
            :description "Remove all tiles"
            :parameters [tiles-param]
            :returnvalues [tiles-param]}
           {:name "tilemap.tiles.set"
            :type :function
            :description "Set a tile at a particular coordinate"
            :parameters [tiles-param
                         x-param
                         y-param
                         {:name "tile_or_info"
                          :types ["integer" "tilemap.tiles.set.info"]
                          :doc (str "Either " tile-doc " or full tile information")}]
            :returnvalues [tiles-param]}
           {:name "tilemap.tiles.remove"
            :type :function
            :description "Remove a tile at a particular coordinate"
            :parameters [tiles-param x-param y-param]
            :returnvalues [tiles-param]}])
        [{:name "zip"
          :type :module
          :description "Module for manipulating zip archives"}
         {:name "zip.pack.entry"
          :type :typedef
          :types ["{[1]:string, [2]?:string, method?:zip.METHOD, level?:integer}"]
          :description "ZIP entry containing a source path, optional archive target path, and optional compression settings"}
         {:name "zip.pack.entries"
          :type :typedef
          :types ["(string|zip.pack.entry)[]"]
          :description "Entries included in a ZIP archive"}
         {:name "zip.pack.options"
          :type :struct
          :description "Options for zip.pack"
          :members [{:name "method?"
                     :types ["zip.METHOD"]
                     :doc "compression method, defaults to <code>zip.METHOD.DEFLATED</code>"}
                    {:name "level?"
                     :types ["integer"]
                     :doc "compression level from 0 to 9 for deflated entries; defaults to 6"}]}
         {:name "zip.unpack.options"
          :type :struct
          :description "Options for zip.unpack"
          :members [{:name "on_conflict"
                     :types ["zip.ON_CONFLICT"]
                     :doc "conflict resolution strategy"}]}
         {:name "zip.pack"
          :type :function
          :parameters [{:name "output_path"
                        :types ["string"]
                        :doc "output zip file path, resolved against project root if relative"}
                       {:name "[opts]"
                        :types ["zip.pack.options"]
                        :doc "compression options"}
                       {:name "entries"
                        :types ["zip.pack.entries"]
                        :doc "files and folders to include in the archive"}]
          :description "Create a ZIP archive"
          :examples "Archive a file and a folder:
```
zip.pack(\"build.zip\", {\"build\", \"game.project\"})
```
Change the location of the files within the archive:
```
zip.pack(\"build.zip\", {
  {\"build/wasm-web\", \".\"},
  {\"configs/prod.json\", \"config.json\"}
})
```
Create archive without compression (much faster to create the archive, bigger archive file size, allows mmap access):
```
zip.pack(\"build.zip\", {method = zip.METHOD.STORED}, {
  \"build\",
  \"resources\"
})
```
Don't compress one of the folders:
```
zip.pack(\"build.zip\", {
  {\"assets\", method = zip.METHOD.STORED},
  \"build/wasm-web\"
})
```
Include files from outside the project:
```
zip.pack(\"build.zip\", {
  \"build\",
  {\"../secrets/auth-key.txt\", \"auth-key.txt\"}
})
```"}
         {:name "zip.unpack"
          :type :function
          :parameters [{:name "archive_path"
                        :types ["string"]
                        :doc "zip file path, resolved against project root if relative"}
                       {:name "[target_path]"
                        :types ["string"]
                        :doc "target path for extraction, defaults to parent of <code>archive_path</code> if omitted"}
                       {:name "[opts]"
                        :types ["zip.unpack.options"]
                        :doc "extraction options; conflict handling defaults to <code>zip.ON_CONFLICT.ERROR</code>"}
                       {:name "[paths]"
                        :types ["string[]"]
                        :doc "entries to extract, relative string paths"}]
          :description "Extract a ZIP archive"
          :examples "Extract everything to a build dir:
```lua
zip.unpack(\"build/dev/resources.zip\")
```
Extract to a different directory:
```lua
zip.unpack(
  \"build/dev/resources.zip\",
  \"build/dev/tmp\",
)
```
Extract while overwriting existing files on conflict:
```lua
zip.unpack(
  \"build/dev/resources.zip\",
  {on_conflict = zip.ON_CONFLICT.OVERWRITE}
)
```
Extract a single file:
```lua
zip.unpack(
  \"build/dev/resources.zip\",
  {\"config.json\"}
)
```"}
         {:name "zip.METHOD"
          :type :enum
          :types ["string"]
          :members [{:name "zip.METHOD.DEFLATED"
                     :doc "<code>\"deflated\"</code> compression method"}
                    {:name "zip.METHOD.STORED"
                     :doc "<code>\"stored\"</code> compression method, i.e. no compression"}]
          :description "Constants for zip compression methods"}
         {:name "zip.ON_CONFLICT"
          :type :enum
          :types ["string"]
          :members [{:name "zip.ON_CONFLICT.ERROR"
                     :doc "`\"error\"`, any conflict aborts extraction"}
                    {:name "zip.ON_CONFLICT.SKIP"
                     :doc "`\"skip\"`, existing file is preserved"}
                    {:name "zip.ON_CONFLICT.OVERWRITE"
                     :doc "`\"overwrite\"`, existing file is overwritten"}]
          :description "Constants defining conflict resolution strategies for zip archive extraction"}
         {:name "zlib"
          :type :module
          :description "Module for compressing and decompressing string buffers"}
         {:name "zlib.deflate"
          :type :function
          :parameters [{:name "buf" :types ["string"] :doc "buffer to deflate"}]
          :returnvalues [{:name "buf" :types ["string"] :doc "deflated buffer"}]
          :description "Deflate (compress) a buffer"}
         {:name "zlib.inflate"
          :type :function
          :parameters [{:name "buf" :types ["string"] :doc "buffer to inflate"}]
          :returnvalues [{:name "buf" :types ["string"] :doc "inflated buffer"}]
          :description "Inflate (decompress) a buffer"}]))))
