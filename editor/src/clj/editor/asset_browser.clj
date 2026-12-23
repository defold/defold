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

(ns editor.asset-browser
  (:require [cljfx.api :as fx]
            [cljfx.composite :as fx.composite]
            [cljfx.fx.tree-item :as fx.tree-item]
            [cljfx.lifecycle :as fx.lifecycle]
            [cljfx.mutator :as fx.mutator]
            [clojure.java.io :as io]
            [clojure.string :as string]
            [dynamo.graph :as g]
            [editor.app-view :as app-view]
            [editor.dialogs :as dialogs]
            [editor.disk-availability :as disk-availability]
            [editor.error-reporting :as error-reporting]
            [editor.fs :as fs]
            [editor.fxui :as fxui]
            [editor.fxui.tree-view :as fxui.tree-view]
            [editor.handler :as handler]
            [editor.icons :as icons]
            [editor.localization :as localization]
            [editor.menu-items :as menu-items]
            [editor.notifications :as notifications]
            [editor.prefs :as prefs]
            [editor.resource :as resource]
            [editor.resource-watch :as resource-watch]
            [editor.ui :as ui]
            [editor.workspace :as workspace]
            [util.coll :as coll :refer [pair]]
            [util.defonce :as defonce]
            [util.eduction :as e]
            [util.fn :as fn]
            [util.path :as path])
  (:import [com.defold.control LazyTreeItem]
           [editor.resource EmbeddedResource FileResource]
           [java.io File]
           [java.nio.file Path Paths]
           [javafx.application Platform]
           [javafx.event EventHandler]
           [javafx.scene Node]
           [javafx.scene.control TreeCell TreeItem TreeItem$TreeModificationEvent TreeView]
           [javafx.scene.input Clipboard ClipboardContent ContextMenuEvent DragEvent KeyCode KeyCombination KeyEvent MouseEvent TransferMode]
           [javafx.stage Stage]
           [org.apache.commons.io FilenameUtils]))

;; Implementation note: tree item values are either:
;; - AssetGroup instances: grouping folders that are not implied to be resources
;; - Resource instances: resources
;; This means the selection is not guaranteed to only contain resources.

(set! *warn-on-reflection* true)

(def ^:private empty-string-array (into-array String []))

(defn- ->path [s]
  (Paths/get s empty-string-array))

(defonce/record AssetGroup [message children])

(defn- asset-group? [x]
  (instance? AssetGroup x))

(defn- list-children [asset-group-or-resource]
  (e/filter
    #(or (asset-group? %)
         (and (resource/loaded? %)
              (not (resource/internal? %))))
    (if (asset-group? asset-group-or-resource)
      (:children asset-group-or-resource)
      (resource/children asset-group-or-resource))))

(defn tree-item
  ^TreeItem [asset-group-or-resource initially-expanded?]
  (LazyTreeItem. asset-group-or-resource list-children initially-expanded?))

(handler/register-menu! ::resource-menu
  [menu-items/open-selected
   menu-items/open-as
   menu-items/separator
   {:label (localization/message "command.edit.copy-resource-path")
    :command :edit.copy-resource-path}
   {:label (localization/message "command.edit.copy-absolute-path")
    :command :edit.copy-absolute-path}
   {:label (localization/message "command.edit.copy-require-path")
    :command :edit.copy-require-path}
   menu-items/separator
   {:label (localization/message "command.file.show-in-desktop")
    :icon "icons/32/Icons_S_14_linkarrow.png"
    :command :file.show-in-desktop}
   {:label (localization/message "command.file.show-references")
    :command :file.show-references}
   {:label (localization/message "command.file.show-dependencies")
    :command :file.show-dependencies}
   menu-items/separator
   menu-items/show-overrides
   menu-items/pull-up-overrides
   menu-items/push-down-overrides
   menu-items/separator
   {:label (localization/message "command.file.new")
    :command :file.new
    :expand true
    :icon "icons/64/Icons_29-AT-Unknown.png"}
   {:label (localization/message "command.file.new.any-file")
    :command :file.new
    :user-data {:any-file true}
    :icon "icons/64/Icons_29-AT-Unknown.png"}
   {:label (localization/message "command.file.new-folder")
    :command :file.new-folder
    :icon "icons/32/Icons_01-Folder-closed.png"}
   menu-items/separator
   {:label (localization/message "command.edit.cut")
    :command :edit.cut}
   {:label (localization/message "command.edit.copy")
    :command :edit.copy}
   {:label (localization/message "command.edit.paste")
    :command :edit.paste}
   {:label (localization/message "command.edit.delete")
    :command :edit.delete
    :icon "icons/32/Icons_M_06_trash.png"}
   menu-items/separator
   {:label (localization/message "command.edit.rename")
    :command :edit.rename}
   (menu-items/separator-with-id ::context-menu-end)])

(def fixed-resource-paths #{"/" "/game.project"})

(defn deletable-resource? [x]
  (and (resource/resource? x)
       (resource/editable? x)
       (not (resource/read-only? x))
       (not (fixed-resource-paths (resource/proj-path x)))))

(defn- roots [resources]
  {:pre [(coll/every? resource/resource? resources)]}
  (let [path->resource (coll/pair-map-by (comp ->path resource/proj-path) identity resources)
        roots (loop [paths (keys path->resource)
                     roots []]
                (if-let [^Path path (first paths)]
                  (let [roots (if (empty? (filter (fn [^Path p] (.startsWith path p)) roots))
                                (conj roots path)
                                roots)]
                    (recur (rest paths) roots))
                  roots))]
    (mapv path->resource roots)))

(defn- temp-resource-file! [^File dir resource]
  (let [resource-type (resource/resource-type resource)
        export-name-fn (:export-name-fn resource-type)
        ^String export-name (export-name-fn resource)
        target (File. dir export-name)]
    (if (= :file (resource/source-type resource))
      (with-open [in (io/input-stream resource)
                  out (io/output-stream target)]
        (io/copy in out))
      (do
        (fs/create-directories! target)
        (doseq [c (:children resource)]
          (temp-resource-file! target c))))
    target))

(defn- fileify-resources! [resources]
  (let [dnd-directory (fs/create-temp-directory! "asset-dnd")]
    (mapv (fn [r]
            (if (resource/file-resource? r)
              (io/file r)
              (temp-resource-file! dnd-directory r)))
          resources)))

(defn delete [resources]
  (when (not (empty? resources))
    (let [workspace (resource/workspace (first resources))]
      (doseq [resource resources]
        (let [f (File. (resource/abs-path resource))]
          (fs/move-to-trash! f {:fail :silently})))
      (workspace/resource-sync! workspace))))

(defn- copy [files]
  (let [cb (Clipboard/getSystemClipboard)
        content (ClipboardContent.)]
    (.putFiles content files)
    (.setContent cb content)))

(handler/defhandler :edit.copy :asset-browser
  (enabled? [selection]
    (coll/any? resource/resource? selection))
  (run [selection]
    (copy (fileify-resources! (roots (filterv resource/resource? selection))))))

(defn- asset-group-or-resource->id [asset-group-or-resource]
  {:post [(some? %)]}
  (if (asset-group? asset-group-or-resource)
    (:message asset-group-or-resource)
    (resource/proj-path asset-group-or-resource)))

(defn- tree-item->id [^TreeItem tree-item]
  (-> tree-item .getValue asset-group-or-resource->id))

(defn- add-ancestor-paths [paths id]
  (if-not (string? id)
    paths
    (loop [paths paths
           path (resource/parent-proj-path id)]
      (if (or (coll/empty? path) (contains? paths path))
        paths
        (recur (conj paths path) (resource/parent-proj-path path))))))

(defn- collect-selection [items ^TreeItem item ids ancestor-paths]
  (let [id (tree-item->id item)
        items (cond-> items (contains? ids id) (conj item))]
    ;; Project paths omit the Assets and Dependencies groups.
    (if (and (string? id) (not= "/" id) (not (contains? ancestor-paths id)))
      items
      (reduce (fn collect-child [items child]
                (collect-selection items child ids ancestor-paths))
              items
              (.getChildren item)))))

(defn- select-ids! [^TreeView tree-view ids focused-id]
  (when (coll/not-empty ids)
    (let [ancestor-paths (reduce add-ancestor-paths #{} ids)
          items (collect-selection [] (.getRoot tree-view) ids ancestor-paths)]
      (when (coll/not-empty items)
        (let [focused-index
              (when focused-id
                (coll/first-index-where #(= focused-id (tree-item->id %)) items))]
          (fxui.tree-view/select-items! tree-view items (or focused-index (dec (count items))))
          true)))))

(defn- request-selection! [asset-browser ids]
  (when-let [^TreeView tree-view (g/user-data asset-browser ::tree-view)]
    ;; File commands can finish before the refreshed root is installed.
    (if (not= (some-> tree-view .getRoot .getValue) (g/node-value asset-browser :asset-tree))
      (ui/user-data! tree-view ::pending-selection ids)
      (when (select-ids! tree-view ids nil)
        (ui/scroll-tree-view-to-encompass-selection! tree-view)))))

(defn- select-resource! [asset-browser resource]
  ;; A folder's children can change during a workspace refresh, but its
  ;; project path still identifies the same row.
  (when-let [path (resource/proj-path resource)]
    (request-selection! asset-browser #{path})))

(defn delete? [selection]
  (and (disk-availability/available?)
       (coll/any? deletable-resource? selection)))

(handler/defhandler :edit.cut :asset-browser
  (enabled? [selection] (delete? selection))
  (run [selection selection-provider asset-browser]
    (let [next (g/with-auto-evaluation-context evaluation-context
                 (-> (handler/succeeding-selection selection-provider evaluation-context)
                     (handler/adapt-single resource/Resource evaluation-context)))
          cut-files-directory (fs/create-temp-directory! "asset-cut")
          resources (roots (filterv deletable-resource? selection))]
      (copy (mapv #(temp-resource-file! cut-files-directory %) resources))
      (delete resources)
      (when next
        (select-resource! asset-browser next)))))

(defn- unique
  [^File original exists-fn name-fn]
  (let [original-basename (FilenameUtils/getBaseName (.getAbsolutePath original))]
    (loop [^File f original]
      (if (exists-fn f)
        (let [path (.getAbsolutePath f)
              ext (FilenameUtils/getExtension path)
              new-path (str (FilenameUtils/getFullPath path)
                            (name-fn original-basename (FilenameUtils/getBaseName path))
                            (when (seq ext) (str "." ext)))]
          (recur (File. new-path)))
        f))))

(defn- taken-file-system-entry?
  [^File file]
  ;; This function is used to resolve conflicts when new files or folders are
  ;; introduced to the project. When a file is a symlink, the .exists method
  ;; will return false if the symlink target cannot be located. However, in this
  ;; case we also want to prevent the user from overwriting the symlink itself
  ;; if it refers to a non-existing path.
  (or (.exists file)
      (path/symlink? file)))

(defn- ensure-unique-dest-files
  [name-fn src-dest-pairs]
  (loop [[[src dest :as pair] & rest] src-dest-pairs
         new-names #{}
         ret []]
    (if pair
      (let [new-dest (unique dest #(or (taken-file-system-entry? %) (new-names %)) name-fn)]
        (recur rest (conj new-names new-dest) (conj ret [src new-dest])))
      ret)))

(defn- numbering-name-fn
  [original-basename basename]
  (let [suffix (string/replace basename original-basename "")]
    (if (.isEmpty suffix)
      (str original-basename "1")
      (str original-basename (inc (bigint suffix))))))

(defmulti resolve-conflicts (fn [strategy src-dest-pairs] strategy))

(defmethod resolve-conflicts :overwrite
  [_ src-dest-pairs]
  src-dest-pairs)

(defmethod resolve-conflicts :rename
  [_ src-dest-pairs]
  (ensure-unique-dest-files numbering-name-fn src-dest-pairs))

(defn- resolve-any-conflicts
  [localization src-dest-pairs]
  (let [files-by-existence (group-by (fn [[_src ^File dest]]
                                       (taken-file-system-entry? dest))
                                     src-dest-pairs)
        conflicts (get files-by-existence true)
        non-conflicts (get files-by-existence false [])]

    (if (coll/empty? conflicts)
      non-conflicts
      (when-let [strategy (dialogs/make-resolve-file-conflicts-dialog conflicts localization)]
        (into non-conflicts (resolve-conflicts strategy conflicts))))))

(defn- select-files! [workspace asset-browser files]
  (let [directory (workspace/project-directory workspace)

        paths
        (coll/into-> files #{} (map #(resource/file->proj-path directory %)))]
    (request-selection! asset-browser paths)))

(defn- reserved-project-file [^File project-path ^File f]
  ;; The project-path is assumed to be canonical.
  (resource-watch/reserved-proj-path? project-path (resource/file->proj-path project-path f)))

(defn- illegal-copy-move-pairs [^File project-path prospect-pairs]
  ;; The project-path is assumed to be canonical.
  (seq (filter (comp (partial reserved-project-file project-path) second) prospect-pairs)))

(defn allow-resource-move?
  "Returns true if it is legal to move all the supplied source files
  to the specified target resource. Disallows moves that would place a
  parent below one of its own children, moves to a readonly
  destination, moves to the same path the file already resides in, and
  moves to reserved directories."
  [tgt-resource src-files]
  (and (disk-availability/available?)
       (resource/editable? tgt-resource)
       (not (resource/read-only? tgt-resource))
       (let [^Path tgt-path (-> tgt-resource resource/abs-path File. fs/to-folder .getAbsolutePath ->path)
             src-paths (map (fn [^File f] (-> f .getAbsolutePath ->path))
                            src-files)
             descendant (some (fn [^Path p] (or (.equals tgt-path (.getParent p))
                                                (.startsWith tgt-path p)))
                              src-paths)
             ;; Below is a bit of a hack to only perform the reserved paths check if the target
             ;; is the project root.
             possibly-reserved-tgt-files (when (= (resource/proj-path tgt-resource) "/")
                                           (map #(.toFile (.resolve tgt-path (.getName ^File %))) src-files))
             project-directory (workspace/project-directory (resource/workspace tgt-resource))]
         (and (nil? descendant)
              (nil? (some (partial reserved-project-file project-directory) possibly-reserved-tgt-files))))))

(defn paste? [files-on-clipboard? selection]
  (and files-on-clipboard?
       (disk-availability/available?)
       (= 1 (count selection))
       (let [selected-item (first selection)]
         (and (resource/resource? selected-item)
              (resource/editable? selected-item)
              (not (resource/read-only? selected-item))))))

(defn paste! [workspace target-resource src-files select-files! localization]
  (let [^File tgt-dir (reduce (fn [^File tgt ^File src]
                                (if (= tgt src)
                                  (.getParentFile ^File tgt)
                                  tgt))
                              (fs/to-folder (File. (resource/abs-path target-resource))) src-files)
        ;; We call File/.exists on each source file because they might have been
        ;; put on the clipboard and then deleted. We also rely on this to stop
        ;; ourselves from trying to read the target file from a broken symlink.
        ;; TODO: Maybe we should make a copy of the broken symlink instead?
        prospect-pairs (coll/into-> src-files []
                         (filter File/.exists)
                         (map (fn [^File src-file]
                                (let [tgt-file (File. tgt-dir (FilenameUtils/getName (.toString src-file)))]
                                  (pair src-file tgt-file)))))
        project-directory (workspace/project-directory workspace)]
    (when-not (coll/empty? prospect-pairs)
      (if-let [illegal (illegal-copy-move-pairs project-directory prospect-pairs)]
        (dialogs/make-info-dialog
          localization
          {:title (localization/message "dialog.asset-paste-reserved.title")
           :icon :icon/triangle-error
           :header (localization/message "dialog.asset-paste-reserved.header")
           :content (localization/message "dialog.asset-paste-reserved.content"
                                          {"directories" (string/join "\n" (map (comp (partial resource/file->proj-path project-directory) second) illegal))})})
        (let [pairs (ensure-unique-dest-files (fn [_ basename] (str basename "_copy")) prospect-pairs)]
          (doseq [[^File src-file ^File tgt-file] pairs]
            (fs/copy! src-file tgt-file {:target :merge}))
          (workspace/resource-sync! workspace)
          (select-files! (mapv second pairs)))))))

(handler/defhandler :edit.paste :asset-browser
  (enabled? [selection] (paste? (.hasFiles (Clipboard/getSystemClipboard)) selection))
  (run [selection workspace asset-browser localization]
    (let [resource (first selection)
          src-files (.getFiles (Clipboard/getSystemClipboard))
          dest-path (.toPath (io/file (resource/abs-path resource)))]
      (if-let [conflicting-file (coll/first-where
                                  (fn [^File src-file]
                                    (let [src-path (.toPath src-file)]
                                      (and (.startsWith dest-path src-path)
                                           (not= dest-path src-path))))
                                  src-files)]
        (let [res-proj-path (resource/proj-path resource)
              dest-proj-path (resource/file->proj-path (workspace/project-directory workspace) conflicting-file)]
          (notifications/show!
            (workspace/notifications workspace)
            {:type :error
             :id ::asset-circular-paste
             :message (localization/message
                        "notification.asset-browser.circular-paste.error"
                        {"source" dest-proj-path
                         "target" res-proj-path})}))
        (paste! workspace resource src-files (partial select-files! workspace asset-browser) localization)))))

(defn- moved-files
  [^File src-file ^File dest-file files]
  (let [src-path (.toPath src-file)
        dest-path (.toPath dest-file)]
    (mapv (fn [^File f]
            ;; (.relativize "foo" "foo") == "" so a plain file rename foo.clj -> bar.clj call of
            ;; of (moved-files "foo.clj" "bar.clj" ["foo.clj"]) will (.resolve "bar.clj" "") == "bar.clj"
            ;; just as we want.
            (let [dest-file (.toFile (.resolve dest-path (.relativize src-path (.toPath f))))]
              [f dest-file]))
          files)))

(defn rename? [selection]
  (and (disk-availability/available?)
       (pos? (count selection))
       (coll/every?
         (fn [selected-item]
           (and (resource/resource? selected-item)
                (resource/editable? selected-item)
                (not (resource/read-only? selected-item))
                (not (fixed-resource-paths (resource/proj-path selected-item)))))
         selection)
       (case (into #{} (map resource/source-type) selection)
         #{:folder} (= 1 (count selection))
         #{:file} (and
                    (= 1 (count (into #{} (map resource/base-name) selection)))
                    (= (count selection) (count (into #{} (map resource/ext) selection))))
         false)))

(defn rename [resources new-base-name localization]
  {:pre [(string? new-base-name) (rename? resources)]}
  (let [workspace (resource/workspace (first resources))
        project-directory (workspace/project-directory workspace)
        dir (= :folder (resource/source-type (first resources)))
        rename-pairs (mapv
                       (fn [resource]
                         (let [resource-file (io/file resource)
                               parent (.getParent resource-file)
                               ext (resource/ext resource)]
                           (pair resource-file
                                 (io/file parent (cond-> new-base-name
                                                   (and (not dir) (coll/not-empty ext))
                                                   (str "." ext))))))
                       resources)]
    (when-not (some #(resource-watch/reserved-proj-path?
                       project-directory
                       (resource/file->proj-path project-directory (val %)))
                    rename-pairs)
      ;; plain case change causes irrelevant conflict on case-insensitive file systems
      ;; fs/move! handles this, no need to resolve
      (let [{case-changes true possible-conflicts false}
            (group-by #(path/same? (key %) (val %)) rename-pairs)]
        (when-let [resolved-conflicts (resolve-any-conflicts localization possible-conflicts)]
          (let [resolved-rename-pairs (into resolved-conflicts case-changes)]
            (when (seq resolved-rename-pairs)
              (workspace/resource-sync!
                workspace
                (into []
                      (mapcat (fn [[src-file dst-file]]
                                (let [src-files (vec (file-seq src-file))]
                                  (fs/move! src-file dst-file)
                                  (moved-files src-file dst-file src-files))))
                      resolved-rename-pairs)))))))))

(defn validate-new-resource-name [^File project-directory-file parent-path new-name]
  (let [prospect-path (str parent-path "/" new-name)]
    (when (resource-watch/reserved-proj-path? project-directory-file prospect-path)
      (localization/message "dialog.rename.error.reserved-name" {"name" new-name}))))

(handler/defhandler :edit.rename :asset-browser
  (enabled? [selection] (rename? selection))
  (run [selection workspace localization]
    (let [first-resource (first selection)
          dir (= :folder (resource/source-type first-resource))
          name (if dir
                 (resource/resource-name first-resource)
                 (resource/base-name first-resource))
          extensions (if dir [""] (mapv resource/ext selection))
          parent-paths (mapv (comp resource/parent-proj-path resource/proj-path) selection)
          project-directory (workspace/project-directory workspace)]
      (when-let [new-name (dialogs/make-rename-dialog
                            name
                            :localization localization
                            :title (if dir
                                     (localization/message "dialog.rename.header.folder")
                                     (localization/message "dialog.rename.header.files" {"n" (count selection)}))
                            :label (if dir
                                     (localization/message "dialog.rename.label.folder")
                                     (localization/message "dialog.rename.label.file"))
                            :extensions extensions
                            :validate (fn [file-name]
                                        (some #(validate-new-resource-name project-directory % file-name) parent-paths)))]
        (rename selection new-name localization)))))

(handler/defhandler :edit.delete :asset-browser
  (enabled? [selection] (delete? selection))
  (run [selection asset-browser selection-provider localization]
    (let [next (g/with-auto-evaluation-context evaluation-context
                 (-> (handler/succeeding-selection selection-provider evaluation-context)
                     (handler/adapt-single resource/Resource evaluation-context)))
          resources (roots (filterv deletable-resource? selection))]
      (when (if (= 1 (count resources))
              (dialogs/make-confirmation-dialog
                localization
                {:title (localization/message "dialog.asset-delete-single.title")
                 :icon :icon/circle-question
                 :header (localization/message "dialog.asset-delete-single.header"
                                               {"name" (resource/resource-name (first resources))})
                 :buttons [{:text (localization/message "dialog.button.cancel")
                            :cancel-button true
                            :default-button true
                            :result false}
                           {:text (localization/message "dialog.button.delete")
                            :variant :danger
                            :result true}]})
              (dialogs/make-info-dialog
                localization
                {:title (localization/message "dialog.asset-delete-multiple.title")
                 :icon :icon/circle-question
                 :header (localization/message "dialog.asset-delete-multiple.header")
                 :content {:text (localization/message
                                   "dialog.asset-delete-multiple.content"
                                   {"items" (->> resources
                                                 (e/map
                                                   #(localization
                                                      (localization/message "dialog.asset-delete-multiple.content.item"
                                                                            {"name" (resource/resource-name %)})))
                                                 (coll/join-to-string))})}
                 :buttons [{:text (localization/message "dialog.button.cancel")
                            :cancel-button true
                            :default-button true
                            :result false}
                           {:text (localization/message "dialog.button.delete")
                            :variant :danger
                            :result true}]}))
        (when (and (delete resources) next)
          (select-resource! asset-browser next))))))

(defn- create-template-file! [^String template ^File new-file]
  (let [base-name (FilenameUtils/getBaseName (str new-file))
        contents (workspace/replace-template-name template base-name)]
    (spit new-file contents)))

(handler/defhandler :file.new :global
  (label [user-data]
    (if-not user-data
      (localization/message "command.file.new")
      (let [rt (:resource-type user-data)]
        (or (:label rt) (:ext rt)))))
  (active? [selection selection-context evaluation-context]
    (or (= :global selection-context)
        (and (= :asset-browser selection-context)
             (= (count selection) 1)
             (some? (some-> (handler/adapt-single selection resource/Resource evaluation-context)
                            resource/abs-path)))))
  (enabled? [] (disk-availability/available?))
  (run [selection user-data asset-browser app-view prefs workspace project localization]
    (let [project-directory (workspace/project-directory workspace)
          base-folder (-> (or (some-> (g/with-auto-evaluation-context evaluation-context
                                        (handler/adapt-every selection resource/Resource evaluation-context))
                                      first
                                      resource/abs-path
                                      (File.))
                              project-directory)
                          fs/to-folder)
          rt (:resource-type user-data)
          any-file (:any-file user-data false)]
      (when-let [desired-file (dialogs/make-new-file-dialog
                                project-directory
                                base-folder
                                (when-not any-file
                                  (or (:label rt) (:ext rt)))
                                (:ext rt)
                                localization)]
        (when-let [[[_ ^File new-file]] (resolve-any-conflicts localization [[nil desired-file]])]
          (let [rt (if (and any-file (not rt))
                     (when-let [ext (second (re-find #"\.(.+)$" (.getName new-file)))]
                       (workspace/get-resource-type workspace ext))
                     rt)
                template (or (workspace/template workspace rt) "")]
            (create-template-file! template new-file))
          (workspace/resource-sync! workspace)
          (let [resource-map (g/raw-property-value (g/now) workspace :resource-map)
                new-resource-path (resource/file->proj-path project-directory new-file)
                resource (resource-map new-resource-path)]
            (when (resource/loaded? resource)
              (app-view/open-resource! app-view prefs localization project resource))
            (select-resource! asset-browser resource))))))
  (options [workspace user-data localization evaluation-context]
    (when (not user-data)
      (let [basis (:basis evaluation-context)

            base-columns
            (mapv #(mapv localization/message %)
                  [["resource.category.objects" "resource.category.scripts" "resource.category.shaders"]
                   ["resource.category.components"]
                   ["resource.category.resources" "resource.category.lights"]
                   ["resource.category.editor" "resource.category.project_settings" "resource.category.other"]])

            predefined-categories (into #{} cat base-columns)
            all-items (coll/into->
                        (resource/resource-types-by-type-ext basis workspace :editable)
                        []
                        (keep (fn [[_ext resource-type]]
                                (when (workspace/has-template? basis workspace resource-type)
                                  {:label (or (:label resource-type) (:ext resource-type))
                                   :icon (:icon resource-type)
                                   :category (or (:category resource-type)
                                                 (localization/message "resource.category.other"))
                                   :style (resource/type-style-classes resource-type)
                                   :command :file.new
                                   :user-data {:resource-type resource-type}}))))
            unlisted-categories (coll/into-> all-items []
                                  (map :category)
                                  (distinct)
                                  (remove predefined-categories))
            columns (cond-> base-columns
                      (not (coll/empty? unlisted-categories))
                      (conj unlisted-categories))]
        (with-meta
          (localization/natural-sort-by-label @localization all-items)
          {:layout :grid :columns columns})))))

(defn- resolve-sub-folder
  ^File [base-folder new-folder-name]
  (.toFile (path/resolve base-folder new-folder-name)))

(defn validate-new-folder-name [^File project-directory-file parent-path new-name]
  (let [prospect-path (str parent-path "/" new-name)]
    (when (resource-watch/reserved-proj-path? project-directory-file prospect-path)
      (format "The name %s is reserved" new-name))))

(defn new-folder? [selection]
  (and (disk-availability/available?)
       (= (count selection) 1)
       (let [selected-item (first selection)]
         (and (resource/resource? selected-item)
              (resource/editable? selected-item)
              (not (resource/read-only? selected-item))
              (some? (resource/abs-path selected-item))))))

(handler/defhandler :file.new-folder :asset-browser
  (enabled? [selection] (new-folder? selection))
  (run [selection workspace asset-browser localization]
    (let [parent-resource (first selection)
          parent-path (resource/proj-path parent-resource)
          parent-path (if (= parent-path "/") "" parent-path) ; special case because the project root dir ends in /
          base-folder (fs/to-folder (File. (resource/abs-path parent-resource)))
          project-directory (workspace/project-directory workspace)
          options {:validate (partial validate-new-folder-name project-directory parent-path)
                   :localization localization}]
      (when-let [new-folder-name (dialogs/make-new-folder-dialog options)]
        (let [desired-folder (resolve-sub-folder base-folder new-folder-name)]
          (when-let [[[_ new-folder]] (resolve-any-conflicts localization [[nil desired-folder]])]
            (fs/create-directories! new-folder)
            (workspace/resource-sync! workspace)
            (select-resource! asset-browser (workspace/file-resource workspace new-folder))))))))

(defn- selected-or-active-resource
  [selection active-resource evaluation-context]
  (or (handler/adapt-single selection resource/Resource evaluation-context)
      active-resource))

(def ^:private assets-message (localization/message "pane.assets"))
(def ^:private dependencies-message (localization/message "assets.dependencies"))

(defn- with-dependencies-subtree [resource-tree]
  (let [children (:children resource-tree)
        [file-resources dep-resources] (coll/separate-by resource/file-resource? children)]
    (->AssetGroup
      assets-message
      (-> []
          (cond->
            (not (coll/empty? dep-resources))
            (conj (->AssetGroup dependencies-message dep-resources)))
          (conj (assoc resource-tree :children file-resources))))))

(defn- reset-expansion [{:keys [expanded-ids]} {:keys [resource-map] :as state}]
  (assoc state :expanded-ids
         (coll/into-> expanded-ids #{}
           (filter #(or (not (string? %)) (contains? resource-map %))))))

(defn- make-asset-root [asset-tree swap-state]
  (let [expanded-ids (:expanded-ids (swap-state))

        initially-expanded?
        (fn initially-expanded? [item]
          (contains? expanded-ids (asset-group-or-resource->id item)))

        ^EventHandler expansion-changed
        (fn expansion-changed [^TreeItem$TreeModificationEvent event]
          (swap-state update :expanded-ids
                      (if (.wasExpanded event) conj disj)
                      (tree-item->id (.getTreeItem event))))]
    (doto (tree-item asset-tree initially-expanded?)
      (.setExpanded true)
      ;; JavaFX counts lazy children during expansion. Processing their
      ;; insertion as well shifts selected rows below the branch twice.
      (.addEventFilter (TreeItem/childrenModificationEvent) ui/ignore-event-filter)
      (.addEventHandler (TreeItem/branchExpandedEvent) expansion-changed)
      (.addEventHandler (TreeItem/branchCollapsedEvent) expansion-changed))))

(def ^:private lazy-tree-item
  (fx.composite/lifecycle
    {:ctor make-asset-root
     :args [:value :swap-state]
     :props (assoc fx.tree-item/props
              :swap-state (fx/make-prop fx.mutator/forbidden fx.lifecycle/scalar))}))

(defn track-active-tab? [prefs]
  (prefs/get prefs [:asset-browser :track-active-tab]))

(defn- center-selection-after-layout! [^TreeView tree-view]
  (let [selection-model (.getSelectionModel tree-view)
        item (.getSelectedItem selection-model)]
    (when item
      (ui/do-run-later
        (fn schedule-centering! []
          (when-let [scene (.getScene tree-view)]
            (let [after-layout
                  (fn after-layout []
                    (.removePostLayoutPulseListener scene after-layout)
                    (when (and (identical? scene (.getScene tree-view))
                               (identical? item (.getSelectedItem selection-model)))
                      (let [row (.getRow tree-view item)]
                        (when (<= 0 row)
                          (if (= (inc row) (.getExpandedItemCount tree-view))
                            (.scrollTo tree-view (inc row))
                            (ui/scroll-tree-view-to-center-item! tree-view row))))))]
              (.addPostLayoutPulseListener scene after-layout)
              (Platform/requestNextPulse))))))))

(handler/defhandler :file.show-in-assets :global
  (active? [active-resource selection evaluation-context] (selected-or-active-resource selection active-resource evaluation-context))
  (enabled? [active-resource selection evaluation-context]
    (when-let [r (selected-or-active-resource selection active-resource evaluation-context)]
      (resource/exists? r)))
  (run [active-resource asset-browser selection main-stage]
    (when-let [resource (g/with-auto-evaluation-context evaluation-context
                          (selected-or-active-resource selection active-resource evaluation-context))]
      (app-view/show-panes! (.getScene ^Stage main-stage) [:assets] :user-selection true)
      (when-let [tree-view (g/user-data asset-browser ::tree-view)]
        (when (select-ids! tree-view #{(resource/proj-path resource)} nil)
          (center-selection-after-layout! tree-view))))))

(defn- drag-detected [^MouseEvent e selection]
  (let [resources (roots (filterv resource/resource? selection))
        files (fileify-resources! resources)
        paths (->> resources
                   (mapv resource/proj-path)
                   (string/join "\n"))
        db (.startDragAndDrop ^Node (.getSource e) TransferMode/COPY_OR_MOVE)
        content (ClipboardContent.)]
    (when (= 1 (count resources))
      (.setDragView db (icons/get-image (workspace/resource-icon (first resources)) 16)
                    0 16))
    (.putFiles content files)
    (.putString content paths)
    (.setContent db content)
    (.consume e)))

(defn- target [^Node node]
  (when node
    (if (instance? TreeCell node)
      node
      (target (.getParent node)))))

(defn- drag-entered [^DragEvent e]
  (let [^TreeCell cell (target (.getTarget e))]
    (when (and cell (not (.isEmpty cell)))
      (let [item (.getValue (.getTreeItem cell))]
        (when (and (resource/resource? item)
                   (= :folder (resource/source-type item))
                   (resource/editable? item)
                   (not (resource/read-only? item)))
          (ui/add-style! cell "drop-target"))))))

(defn- drag-exited [^DragEvent e]
  (when-let [cell (target (.getTarget e))]
    (ui/remove-style! cell "drop-target")))

(defn- drag-over [^DragEvent e]
  (let [db (.getDragboard e)]
    (when-let [^TreeCell cell (target (.getTarget e))]
      (when (and (not (.isEmpty cell))
                 (.hasFiles db))
        (let [tgt-resource (-> cell (.getTreeItem) (.getValue))]
          (when (allow-resource-move? tgt-resource (.getFiles db))
            ;; Allow move only if the drag source was also the tree view.
            (if (= (.getTreeView cell) (.getGestureSource e))
              (.acceptTransferModes e TransferMode/COPY_OR_MOVE)
              (.acceptTransferModes e (into-array TransferMode [TransferMode/COPY])))
            (.consume e)))))))

(defn- drag-move-files [dragged-pairs]
  (into [] (mapcat (fn [[src tgt]]
                     (let [src-files (doall (file-seq src))]
                       (fs/move! src tgt)
                       (moved-files src tgt src-files)))
                   dragged-pairs)))

(defn- drag-copy-files [dragged-pairs]
  (doseq [[^File src ^File tgt] dragged-pairs]
    (fs/copy! src tgt {:fail :silently}))
  [])

(defn- fixed-move-source [^File project-path [^File src ^File _tgt]]
  (contains? fixed-resource-paths (resource/file->proj-path project-path src)))

(defn drop-files! [workspace dragged-pairs move?]
  (let [project-directory (workspace/project-directory workspace)]
    (when (seq dragged-pairs)
      (let [moved (if move?
                    (let [{move-pairs false copy-pairs true} (group-by (partial fixed-move-source project-directory) dragged-pairs)]
                      (drag-copy-files copy-pairs)
                      (drag-move-files move-pairs))
                    (drag-copy-files dragged-pairs))]
        moved))))

(defn- drag-dropped [asset-browser localization ^DragEvent e]
  (let [db (.getDragboard e)]
    (when (.hasFiles db)
      (let [target (-> e (.getTarget) ^TreeCell (target))
            tree-view (.getTreeView target)
            resource (-> target (.getTreeItem) (.getValue))
            ^Path tgt-dir-path (.toPath (fs/to-folder (File. (resource/abs-path resource))))
            workspace (resource/workspace resource)
            move? (and (= (.getGestureSource e) tree-view)
                       (coll/every? (fn [^File f]
                                      (let [res (workspace/file-resource workspace f)]
                                        (and (resource/editable? res)
                                             (not (resource/read-only? res)))))
                                    (.getFiles db)))
            pairs (->> (.getFiles db)
                       (mapv (fn [^File f] [f (.toFile (.resolve tgt-dir-path (.getName f)))]))
                       (resolve-any-conflicts localization)
                       (vec))]
        (when (seq pairs)
          (let [moved (drop-files! workspace pairs move?)]
            ;; Moving the active file changes the path used by Track Active Tab.
            (workspace/resource-sync! workspace moved)
            (select-files! workspace asset-browser (mapv second pairs)))))))
  (.setDropCompleted e true)
  (.consume e))

(defonce/record SelectionProvider [asset-browser]
  handler/SelectionProvider
  (selection [_this _evaluation-context]
    (if-let [tree-view (g/user-data asset-browser ::tree-view)]
      (ui/selection tree-view)
      []))
  (succeeding-selection [_this _evaluation-context]
    (if-let [tree-view (g/user-data asset-browser ::tree-view)]
      (->> (ui/selection-root-items tree-view asset-group-or-resource->id)
           (ui/succeeding-selection tree-view))
      []))
  (alt-selection [_this _evaluation-context] []))

(handler/defhandler :edit.find :asset-browser
  (run [find!] (find!)))

(defn- item-text [item _evaluation-context]
  (if (asset-group? item)
    (:message item)
    (resource/resource-name item)))

(def ^:private ext-label (localization/message "assets.search.ext"))
(def ^:private source-label (localization/message "assets.search.source"))

(defn- item-fields [item _evaluation-context]
  (when-not (asset-group? item)
    (let [source (if (instance? EmbeddedResource item) (:source item) item)
          origin (if (resource/file-resource? source) "project" "dependency")

          ext
          (when (= :file (resource/source-type item))
            (coll/not-empty (resource/type-ext item)))]
      (cond-> {"source" {:value origin :label source-label}}
        ext (assoc "ext" {:value ext :label ext-label})))))

(defn- on-drag-dropped [asset-browser localization event]
  (error-reporting/catch-all! (drag-dropped asset-browser localization event)))

(defn- describe-tree-cell [on-drag-dropped item]
  (if (asset-group? item)
    {:text (:message item)
     :graphic {:fx/type ui/image-icon :path "icons/32/Icons_03-Builtins.png" :size 16.0}}

    {:text (resource/resource-name item)
     :style-class (into ["cell" "indexed-cell" "tree-cell"] (resource/style-classes item))
     :on-drag-over drag-over
     :on-drag-entered drag-entered
     :on-drag-exited drag-exited
     :on-drag-dropped on-drag-dropped
     :graphic {:fx/type ui/image-icon :path (workspace/resource-icon item) :size 16.0}}))

(defn- asset-command-context [workspace asset-browser localization _tree-view]
  (handler/->context :asset-browser
                     {:workspace workspace :asset-browser asset-browser :localization localization}
                     (->SelectionProvider asset-browser)))

(def ^:private open-selected-shortcut (KeyCombination/keyCombination "Enter"))
(def ^:private prop-filter-mouse-clicked (fxui/make-event-filter-prop MouseEvent/MOUSE_CLICKED))

(def ^:private prop-pass-f2
  (fx/make-binding-prop
    (fn bind-f2-dispatcher [^TreeView tree-view _]
      (let [original (.getEventDispatcher tree-view)

            ;; by default, TreeView handles F2 as an edit operation. We override
            ;; the dispatcher here to bubble up the F2 key presses so they are
            ;; still handled upstream (e.g. if we use F2 shortcut for rename,
            ;; which is a default)
            dispatcher
            (ui/event-dispatcher event tail
              (if (and (instance? KeyEvent event)
                       (identical? tree-view (.getTarget event))
                       (= KeyCode/F2 (.getCode ^KeyEvent event))
                       (or (= KeyEvent/KEY_PRESSED (.getEventType event))
                           (= KeyEvent/KEY_RELEASED (.getEventType event))))
                event
                (.dispatchEvent original event tail)))]
        (.setEventDispatcher tree-view dispatcher)
        #(.setEventDispatcher tree-view original)))
    fx.lifecycle/scalar))

(defn- update-asset-tree! [^TreeView tree-view previous-path [root active-path]]
  (let [replace-root (not (identical? root (.getRoot tree-view)))
        pending (when replace-root (ui/user-data tree-view ::pending-selection))

        requested-ids
        (or pending
            (when (and active-path (not= previous-path active-path))
              #{active-path}))]
    (when (or replace-root requested-ids)
      (let [selected-ids
            (coll/into-> (ui/selection tree-view) #{} (map asset-group-or-resource->id))

            focused-id
            (some-> tree-view .getFocusModel .getFocusedItem tree-item->id)]
        (when replace-root
          (ui/user-data! tree-view ::pending-selection nil)
          (.setRoot tree-view root))
        (when root
          (cond
            (and requested-ids
                 (not= selected-ids requested-ids)
                 (select-ids! tree-view requested-ids nil))
            (ui/scroll-tree-view-to-encompass-selection! tree-view)

            replace-root
            (select-ids! tree-view selected-ids focused-id)))))))

(def ^:private prop-asset-tree
  (fx/make-prop
    (reify fx.mutator/Mutator
      (assign! [_ tree-view _ value]
        (update-asset-tree! tree-view nil value))
      (replace! [_ tree-view _ [_ previous-path] value]
        (update-asset-tree! tree-view previous-path value))
      (retract! [_ _ _ _]))
    (fxui/tuple-lifecycle fx.lifecycle/dynamic fx.lifecycle/scalar)))

(ui/defc asset-tree-view
  {:compose [{:fx/type fx/ext-state
              :initial-state {:expanded-ids #{"/"}
                              :resource-map (:resource-map props)}
              :reset reset-expansion}
             {:fx/type fx/ext-on-instance-lifecycle
              :on-created (fn register-tree! [tree-view]
                            (g/user-data! (:asset-browser props) ::tree-view tree-view))
              :on-deleted (fn unregister-tree! [_]
                            (g/user-data! (:asset-browser props) ::tree-view nil))}
             {:fx/type fx/ext-watcher :ref (:localization props) :key :localization-state}]}
  [{:keys [workspace asset-browser localization localization-state asset-tree swap-state active-path]}]
  {:fx/type fxui.tree-view/view
   :id "assets"
   :pref-width 200.0
   :pref-height 200.0
   :show-root false
   :selection-mode :multiple
   ;; Restore expansion before installing the root. A temporarily
   ;; collapsed tree makes JavaFX reset the viewport to the top.
   prop-asset-tree
   [(when asset-tree
      {:fx/type fx/ext-recreate-on-key-changed
       :key asset-tree
       :desc {:fx/type lazy-tree-item
              :value asset-tree
              :swap-state swap-state}})
    active-path]
   :localization-state localization-state
   :context (fn/partial asset-command-context workspace asset-browser localization)
   :cell-factory {:describe (fn/partial describe-tree-cell
                                        (fn/partial on-drag-dropped asset-browser localization))}
   :search {:item-text item-text
            :item-children list-children
            :item-fields item-fields}
   prop-pass-f2 true
   :filter-key-pressed
   (fn filter-key-pressed [^KeyEvent event]
     (when (.match ^KeyCombination open-selected-shortcut event)
       (ui/run-command (.getSource event) :file.open-selected {} true #(.consume event))))
   fxui/prop-filter-drag-over (fn filter-drag-over [^DragEvent event]
                                (ui/handle-tree-view-scroll-on-drag! (.getSource event) event))
   :on-drag-detected (fn on-drag-detected [^MouseEvent event]
                       (drag-detected event (ui/selection (.getSource event))))
   prop-filter-mouse-clicked
   (fn open-on-double-click [^MouseEvent event]
     (when (ui/double-click-event? event)
       (ui/run-command (.getSource event) :file.open-selected {} false #(.consume event))))
   :on-context-menu-requested (fn show-assets-context-menu [^ContextMenuEvent event]
                                (ui/show-context-menu! ::resource-menu event))})

(g/defnode AssetBrowser
  (input resource-tree FileResource)
  (input active-resource resource/Resource :substitute nil)

  (output asset-tree g/Any :cached
          (g/fnk [resource-tree] (some-> resource-tree with-dependencies-subtree)))
  (output active-path g/Str :cached (g/fnk [active-resource] (some-> active-resource resource/proj-path))))

(defn make-asset-browser [workspace prefs localization]
  (let [asset-browser
        (first
          (g/tx-nodes-added
            (g/transact
              {:undoable false}
              (g/make-nodes [asset-browser AssetBrowser]
                (g/connect workspace :resource-tree asset-browser :resource-tree)))))]
    [asset-browser
     {:id :assets
      :title (localization/message "pane.assets")
      :location :left-top
      :content (fn describe-assets [{:keys [evaluation-context]}]
                 {:fx/type asset-tree-view
                  :workspace workspace
                  :asset-browser asset-browser
                  :localization localization
                  :asset-tree (g/node-value asset-browser :asset-tree evaluation-context)
                  :resource-map (g/raw-property-value (:basis evaluation-context) workspace :resource-map)
                  :active-path (when (track-active-tab? prefs)
                                 (g/node-value asset-browser :active-path evaluation-context))})}]))
