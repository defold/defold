# Defold Editor Systems Overview

## Startup

The Defold editor runs on the Java Virtual Machine. We bundle our own JVM with the editor and use a simple launcher executable to boot the JVM with a particular set of command-line arguments. The entry point is in `editor/src/java/com/defold/editor/Main.java`, which starts up a JavaFx `Application` subclass. A splash screen is displayed while a custom `ClassLoader` loads all the classes required to show the Welcome dialog. While it is shown, the custom `ClassLoader` keeps loading the classes required by the editor on all available background threads while the user ponders which project to open. Once that happens we await loading of all the remaining classes, then proceed to loading the project from disk.

We load the entire set of editable project data into memory, but non-editable resources such as images can be loaded on demand. From this, we populate the editor graph with nodes that represent the complete state of all editable resources in the project.

## Graphs, nodes and connections

The Defold editor uses a graph-based data model. A graph consists of nodes and connections between these nodes. Nodes can have inputs, outputs and properties. Inputs can be connected to outputs or properties on other nodes. Properties are used to store state in a node, whereas outputs are pure functions that may depend on other outputs, inputs and properties from the same node. Node types are declared using the `g/defnode` macro, and can inherit from one or more node types like in an object-oriented programming language.

When a node output is evaluated, the connections are followed upstream until all the dependencies are satisfied in a recursive manner. For example, the `:scene` output of a `ShapeNode` might depend on a `:texture-image` input in the same node that is connected to an `:image` output on a `PngImageNode`. In this case, evaluating `:scene` on the `ShapeNode` means that we'd first have to evaluate `:image` on the `PngImageNode`.

Doing all this evaluation can take time, so the editor makes extensive use of caching. The value produced from any output marked as `:cached` will be stored in a cache for fast retrieval the next time it is evaluated. Entries will be evicted from the cache if any of their upstream dependencies change.

The inputs and outputs are generally constrained to a particular data type, but any output can also produce a special type of value called an `ErrorValue`. Error values will be propagated and in a sense "infect" anything downstream of them in the graph. As the error propagates, its path in the graph is recorded until it eventually reaches an input that is able to handle it by specifying a `:substitute` function. Typically the error value reaches a some sort of view where the error can be presented in a meaningful way and allow the user to navigate to the source of the error. Beware that evaluating an output programmatically may return an unexpected `ErrorValue` as a result of a upstream connection in the graph.

## Transactions

The graph is modified by executing transactions using the `g/transact` function. It takes a (possibly nested) sequence of `transaction-steps` and ensures all of them or none of them are applied. Each `transaction-step` only performs a small operation like "Create Node", "Set Property" or "Add Connection". Larger operations like adding a component to a game object are composed of many small `transaction-steps`. It is possible to evaluate the graph on a background thread by obtaining an `evaluation-context`, which contains a snapshot of the graph state, and supplying it with all graph queries. However, running `g/transact` from a background thread is not allowed, so a background thread must post `g/transact` calls to the main thread using something like `ui/run-later`.

The editor has a global undo stack, which means that it keeps an ordered list of undo steps that we append to every time an undoable transaction with significant changes is performed. A `g/transact` call is undoable by default, but you can supply `{:undoable false}` as `opts` to make non-undoable changes. You can also include non-undoable changes in an undoable transaction by wrapping a (possibly nested) sequence of `transaction-steps` in `g/non-undoable`. Subsequent undoable transactions will be coalesced into the previous undo step if they specify the same `g/operation-sequence` value.

## One graph

The editor maintains a single graph containing project data, workspace state, and view nodes. Connections can freely link these areas. Closing a view deletes its view nodes while leaving the project and workspace nodes intact.

## The workspace

The workspace is represented by nodes in the graph alongside the project model. It is associated with the project directory on disk and keeps track of files in the project. It does not host editable state derived from those files; that belongs to project resource nodes. Instead, it keeps track of file-system changes and is responsible for notifying the project model about external modifications to project files. It also acts as a registry of the various `resource-types` (effectively based on file extensions) and the recipes for loading each type of resource into the graph.

## Resource sync

Whenever an operation may have modified the files in the project folder, we trigger what is known as a `resource-sync`. During a `resource-sync`, the workspace figures out what has happened and updates the project model in the graph to reflect the new state. Files may have been added or deleted, moved to new locations, or changed their contents entirely. In response to this we might re-create parts of the graph related to the modified resources from scratch.

Every file in the project has a corresponding `ResourceNode` in the graph. The editor creates a shell for each new or modified resource using the `:node-type` registered for its file extension. When the editor needs the file contents, it calls the resource type's `:read-fn` to obtain the `source-value`.

It is possible to register fully custom `resource-types`, but for most cases you would use one of the helper functions to register either a Protobuf-based, `ini`-style settings-based, or code-style text-based `resource-type`.

The `source-value` representation varies by resource type. Protobuf resources typically use Clojure maps, while code resources use vectors of lines. The node's `save-value` output uses the same representation and includes any unsaved edits.

When the project is saved, we compare the value produced by the `save-value` output to the value that was returned by the `:read-fn` at load time. If they differ, the file is considered dirty, and we will feed the updated `save-value` into the `:write-fn` associated with the `resource-type` to obtain a textual representation of the edited data, and write it to disk.

As you can gather, it is imperative that the value produced by the `:read-fn` exactly matches the value produced by the `save-value` output. If they do not, you will appear to have unsaved changes immediately after loading the project. To complicate matters, our project file formats have changed over time as new features were introduced. For Protobuf-based resources, this data migration is handled by the `:sanitize-fn` associated with the resource-type. If supplied, the `:sanitize-fn` will wrap the raw Protobuf `:read-fn` so that any silent data migrations can be applied to the read Clojure map before it is passed on to other systems. The `:sanitize-fn` should take the unmigrated Clojure map read from disk, and return a migrated Clojure map in the migrated format. The result is that our `:read-fn` will always return the latest data format.

Specifically for Protobuf-based `resource-types`, you can specify whether or not the Clojure map returned by the `:read-fn` should include default values for fields marked `optional`. In previous versions of Defold, all `optional` field values would be present in the returned map, and consistently saved in the project files. This lead to the project files containing a lot of redundant information. Nowadays, we strip default values from the Protobuf-based `resource-types` included in the editor and any editor extensions we develop ourselves. There are however situations where it is convenient for the `:read-fn` to return a map that includes defaults for all `optional` fields. If that is desired, you can specify `:read-defaults false` when registering your Protobuf-based `resource-type`.

If your Protobuf-based `resource-type` reads defaults, the `save-value` output of its associated `:node-type` must include defaults, and conversely exclude defaults if it does not. To help with this, you should use `protobuf/make-map-with-defaults` or `protobuf/make-map-without-defaults` respectively in your `save-value` output. You must also ensure your `:load-fn` produces a fully-formed graph node in the absence of `optional` field values, typically by declaring `(default (protobuf/default PbClass :pb-field))` for any node `properties` backed by `optional` Protobuf fields. The node property default must match the Protobuf backing field default, because the property will not be written to disk when it is set to the default value, so your `:load-fn` will never see it.

Some resources need data from other nodes before they can load. The editor discovers these references when it reads a batch of files or materializes a shell.

The resource type's `:dependencies-fn` takes `read-opts`, the owning resource and the source value. It returns a map from each referenced `proj-path` to a non-empty set of classifications. A resource with no references returns `{}`. A `proj-path` starts with `/` at the project root. For example, if `/levels/main.collection` references `player.go`, the scanner resolves that relative reference against the owning collection and reports `{"/levels/player.go" #{:dependency :editor-prerequisite}}`.

The default Protobuf scanner finds dependencies in fields tagged `[(resource) = true]`. Scanners for resources with embedded content merge the classifications for each `proj-path`.

Mark game references with `:dependency`. Add `:editor-dependency` when the editor needs to materialize the referenced resource to prepare the scene or its outline. For example, a sprite needs its material in both the game and the editor. A game object needs its collection proxy for the outline, but the proxy only needs a link to the target collection. The proxy reports the collection as `#{:dependency}`. A mesh can read vertex streams directly from a buffer shell, so the buffer also only needs `:dependency`.

Editor dependencies can also exist independently of game dependencies. The default font is an `:editor-dependency` of every `.gui` resource because the editor assigns it to newly created Text objects. Resource types can register a vector of fixed `proj-paths` in `:editor-dependencies`.

An `:editor-prerequisite` must load before its consumer, even if it would otherwise remain a shell. This classification is independent of the other two. For example, `/game.project` needs the metadata from `.properties` files to load, so it classifies them as `#{:editor-prerequisite}`.

Scene tab preparation follows `:editor-dependency` and `:editor-prerequisite` references and materializes the reachable shells in dependency order. This includes resources without a `:scene` output, such as shader programs. Build preparation follows all classifications and retains its `:build-targets` output filter. Both paths also check graph connections for required outputs after materialization. Resource sync uses both game and editor dependencies to order resources already selected for reloading.

Batch reads store the map in `:dependency-classifications` on the `node-load-info`. The cached `:dependency-classifications` output on a `ResourceNode` uses its current `save-value` or reads the `source-value` of an unloaded node without materializing it. The `editor.dependency-classifications` namespace provides helpers for working with these maps.

When registering a resource type, declare the kinds of references its `:dependencies-fn` or custom `:dependency-classifications` output can report. The editor uses the file extensions listed among the `:potential-dependencies` to find possible direct and transitive referencers before reading any files. An undeclared reference can therefore be missed when moving files or pushing down overrides.

By default, `resource-node/register-ddf-resource-type` reports every Protobuf resource field as both a game and an editor dependency. It also copies the potential game dependency extensions into the editor declaration. For example, a sprite only needs to declare its potential game dependencies.

```clojure
:potential-dependencies {:dependency #{:atlas "material" "tileset"}}
```

To limit which references the editor materializes, supply `:editor-resource-field-value-paths` and declare the corresponding editor extensions separately. For example, a mesh needs its material and textures in the editor and can leave its vertex buffer unloaded.

```clojure
:potential-dependencies {:dependency (into #{"material" "buffer"} image/texture-exts)
                         :editor-dependency (into #{"material"} image/texture-exts)}
:editor-resource-field-value-paths #{[:material] [:textures :*]}
```

Each vector is a full path from `protobuf/resource-field-value-paths`. A literal index or map key selects one entry. Use `:*` for any index or key at that position. For example, `[:fonts :* :font]` selects the font in each GUI font entry. Use `#{}` to keep every Protobuf reference game-only, as in a collection proxy. A custom scanner can pass the same option to `resource-node/make-ddf-dependencies-fn` and must declare its own potential dependencies.

Strings are lowercase source file extensions without the leading dot. A keyword such as `:atlas` expands to all extensions registered for that resource kind in the current workspace, including plugin extensions such as `"tpatlas"`.

For resource types tagged `:component`, `:overridable-component` selects those with the `:overridable-properties` tag and `:non-overridable-component` selects those without it. Game objects can depend on both groups. Only overridable components and components with an `:alter-referenced-component-fn` (`:component-with-reference-hook`) are prerequisites when referenced directly. For example, a label's hook can transfer its legacy scale to the game object.

The editor adds the extensions of fixed `:editor-dependencies` automatically. If a scanner merges references from embedded resources, declare their types in `:embedded-resource-types`. Game objects use `#{:embeddable-component}` to exclude components tagged `:non-embeddable`, and collections use `#{"go"}`. Each container inherits the possible targets of those scanners for every classification. This keeps GUI template prerequisites local to GUI scenes.

The `dependency-rule-violations-test` in `integration.save-data-test` checks the reported classifications and the choices offered by resource properties throughout the outline. Include examples of new properties and substructures in the save-data project to exercise their declarations.

The editor calls each resource type's `:load-fn` in load order, passing the shared `load-opts` and that resource's `node-load-info`. The loader returns transaction steps that can set properties, establish connections and create sub-nodes owned by the `ResourceNode`. If dependency discovery fails, the editor records a `:dependency-error` and skips the loader because its prerequisites are unknown.

In addition to the `transaction-steps` returned by the `:load-fn`, the editor will add a `transaction-step` to connect the populated node to the `save-data` input on the `Project` node if it represents a file in the project and provides a `:write-fn`.

It is important to understand that the `:load-fn` does not perform these changes to the graph directly. Rather, it returns a sequence of `transaction-steps` that will be applied alongside the changes from other `Resources` that are loaded at the same time. The editor will also include `transaction-steps` from other file system changes such as deleted or renamed files.

When a project `Resource` has been externally modified, the loading process is performed on a new replacement `ResourceNode` that is separate from the existing `ResourceNode` that used to represent the `Resource`. We then update any existing connections to the old `ResourceNode` to instead refer to its replacement. Finally, we delete the old `ResourceNode` and any nodes connected to a `:cascade-delete`-marked input, recursively.

When a `Resource` is moved or renamed, the editor adds `transaction-steps` to set the `resource` property on the corresponding `ResourceNode` to the updated `Resource` location. This ensures any references to the path will be updated in the project files, as long as they use the value from the `resource` property.

Deleted `Resources` are handled in a different fashion. Here the old `ResourceNode` remains in the graph along with all its connections to other nodes, but the `ResourceNode` is marked as defective. In this state, its outputs are jammed with an `ErrorValue` denoting the file as missing. Anything that depends on the deleted `Resource` will produce an `ErrorValue` with information about the missing `Resource`. If the deleted `Resource` reappears on disk, the defective `ResourceNode` will be replaced with a non-defective one during `resource-sync`.

At present, the `node-ids` of the recreated substructure will not match up to the `node-ids` from the old, deleted `ResourceNodes`. Objects might have been removed or added in a different order to the modified file, so it is difficult to retain the structure. Because of this, we must clear undo whenever we perform these changes during a `resource-sync`.

Once the editor has collected all the `transaction-steps` that describe the changes to the project model, they are executed in an isolated transaction. To the outside world, it appears as if all the loaded nodes were suddenly populated and connected to the graph in one go.

## View types

Along with resource types, view types are also registered with the workspace. Current examples of view types include a code editor used for textual editing and a scene view used to arrange visual elements. The same scene view component is used to edit collections, tile maps and texture atlases. It is also used to preview assets such as meshes and cube map textures.

Every resource type can support editing through one or more view types, specified when registering the resource type. The actual contract required to edit a resource using a particular view type is loosely defined by an expected set of properties and outputs on the edited `ResourceNode`. The `:make-view-fn` provided when registering a view type is responsible for connecting the view node to the edited resource. For example, a resource can be opened in the scene view if it includes the `:scene` type among its supported `:view-types` when the resource type is registered. When the view is created, the `:make-view-fn` connects the `:scene` output of the `ResourceNode` to the `:scene` input on the `SceneView` node. The scene is described as data, and the `ResourceNode` simply needs to provide the data required to render its scene.

## Scene view scenes

A scene is a map that typically contains a local transform, a local-space axis-aligned bounding box, a renderable, and optionally a vector of child scenes in the same vein. Each renderable specifies a render function and some user data that will be supplied to the render function along with render-args that include the world-space matrices and so on. Rendering is split into passes so that transparent elements can be blended correctly onto opaque elements, among other things. The renderables specify which passes it should be rendered to.

When rendered, the scene hierarchy is flattened so that each renderable obtains a world-space transform. The axis-aligned bounding boxes of parent scenes are expanded to include the transformed bounding boxes of child scenes. Similar renderables are batched together, and the render function is called with all the similar renderables in one go. Renderables can specify a `:batch-key` to control which renderables are batched together.

## The scene cache

Frequently there is a need to create an object that is managed by the OpenGL context. This can be done directly in the render function call if you've previously registered an object type with the scene cache system. You provide functions for creating, updating and destroying the OpenGL-managed objects, and can then request an object from the scene cache from directly within a render function. The scene cache will create an instance of the requested object if it had not been requested before, return the existing one if the parameters match, or update the existing one if they differ. If the render function does not request the object during a render call, it is pruned from the cache automatically. This way, users do not have to worry about explicitly creating or destroying OpenGL resources in response to scene changes.

## Save data

Any `ResourceNode` that connects to the `:save-data` array input of the project node may be saved when the user invokes the Save command. Each save data entry is a map with a `:node-id`, `:resource`, `:save-value`, and `:dirty` fields. Saving will write the serialized form of the `:save-value` to disk for every save data entry that is marked `:dirty`. Every savable `resource-type` specifies a `:write-fn` that takes the `:save-value` and returns a string that is then written to the `:resource`.

Unless explicitly prevented from doing so, all resource nodes that correspond to editable project files will be automatically connected to the `:save-data` input of the project node when loaded, as long as their resource-type specifies a `:write-fn`. 

The resource nodes are not supposed to implement the `:save-data` output themselves. Instead, they implement the `:save-value` output. The base `ResourceNode` `:save-data` output takes the `:save-value` and compares it against the value that was loaded using the `resource-types` `:read-fn`, and returns a populated save data entry with the `:dirty` flag set accordingly.

A resource type can declare a `:migration-info-fn` if saving it can move data into other files. During save preparation the editor passes the resource's `:source-value` and proposed `:save-value` to this function. It returns `nil` if no cross-resource migration is needed. Otherwise it returns a `migration-info` map. Checking for unsaved changes alone does not trigger a scan.

An empty `migration-info` map selects all direct referencers that classify the resource as an `:editor-prerequisite`. The map can include a `:referencer-needs-migration?` predicate to narrow the selection. The editor calls it with `read-opts`, the referencer resource, the referencer's `:source-value` and the referenced proj-path. A localized `:description` can supply recovery information for the failure report.

For example, before removing a legacy scale from a label, the editor loads game objects and collections that use the label as an `:editor-prerequisite` and still need its scale. It repeats the check for any further migrations discovered while loading these files. A matching editable file excluded by `.defunload` can be loaded for this save without connecting it to subsequent saves or adding it to `defunload-issues.txt`.

If a known referencer cannot be migrated, the editor continues saving and lists the source, original migration data and affected proj-paths in `failed-migrations-<timestamp>.txt` in the editor log directory. A warning offers to open that directory. Unreadable candidates whose references cannot be determined are skipped.

## Build targets

In order to run the game, the project resources must be compiled into a binary format for the engine runtime. In the graph, the "recipe" for such a binary output file is called a build target.

Build targets are maps containing all the necessary information to produce a binary from a particular resource that can be loaded by the engine runtime. Build targets specify an output build `:resource` (i.e. an output file below the build output folder for the resulting binary), a `:build-fn` that will be called to produce the resulting binary, and `:user-data` that will be given to the `:build-fn` as an argument. The build function is expected to return a map with the above build `:resource` and a `:content` field. The content is an array of bytes that should be written to disk at the location denoted by the build resource. The contents of the `:user-data` is hashed along with the build function and later used as a key in a disk-based build cache to speed up subsequent builds.

A build target can optionally specify a list of `:deps` - build targets that it depends on. The build functions of all dependent build targets will be run before the depending build target is built. The build system will also attempt to fuse equivalent build targets into a single build output file if possible in order to save memory in the running game. Each build function must update any internal references to the fused build resources from its dependent build targets by looking up the original resource in the `dep-resources` mapping provided to the build function as an argument.
