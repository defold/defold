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

(ns util.path-test
  (:require [clojure.string :as string]
            [clojure.test :refer :all]
            [editor.fs :as fs]
            [editor.os :as os]
            [editor.process :as process]
            [integration.test-util :as test-util]
            [util.path :as path])
  (:import [com.sun.jna.platform.linux XAttrUtil]
           [java.io IOException]
           [java.nio ByteBuffer ByteOrder]
           [java.nio.file FileSystemException Files LinkOption NoSuchFileException]
           [java.nio.file.attribute AclEntry AclEntryPermission AclEntryType AclFileAttributeView DosFileAttributeView PosixFileAttributeView PosixFilePermissions]
           [java.util EnumSet]))

(set! *warn-on-reflection* true)

(deftest actual-cased-test
  (test-util/with-temp-dir! dir
    (testing "Throws for a missing file system entry."
      (is (thrown? NoSuchFileException (path/actual-cased dir "MissingFile.txt")))
      (is (thrown? NoSuchFileException (path/actual-cased dir "MissingDirectory" "MissingFile.txt"))))

    (testing "Returns a Path with the actual casing for existing file system entries."
      (test-util/make-file-tree! dir [{"ExistingDirectory" ["ExistingFile.txt"]}])
      (let [expected (path/absolute dir "ExistingDirectory" "ExistingFile.txt")]
        (is (= expected (path/actual-cased (path/of dir "ExistingDirectory" "ExistingFile.txt"))))
        (is (= expected (path/actual-cased dir "ExistingDirectory" "ExistingFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/actual-cased dir "existingDIRECTORY" "existingFILE.txt"))))))

    (testing "Does not follow file symlinks."
      (path/create-symlink! (path/of dir "ExistingDirectory" "SymlinkFile.txt")
                            (path/of dir "ExistingDirectory" "ExistingFile.txt"))
      (let [expected (path/absolute dir "ExistingDirectory" "SymlinkFile.txt")]
        (is (= expected (path/actual-cased dir "ExistingDirectory" "SymlinkFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/actual-cased dir "existingDIRECTORY" "symlinkFILE.txt"))))))

    (testing "Does not follow directory symlinks."
      (path/create-symlink! (path/of dir "SymlinkDirectory")
                            (path/of dir "ExistingDirectory"))
      (let [expected (path/absolute dir "SymlinkDirectory" "ExistingFile.txt")]
        (is (= expected (path/actual-cased dir "SymlinkDirectory" "ExistingFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/actual-cased dir "symlinkDIRECTORY" "existingFILE.txt"))))))))

(deftest real-test
  (test-util/with-temp-dir! dir
    (testing "Throws for a missing file system entry."
      (is (thrown? NoSuchFileException (path/real dir "MissingFile.txt")))
      (is (thrown? NoSuchFileException (path/real dir "MissingDirectory" "MissingFile.txt"))))

    (testing "Returns the real Path for existing file system entries."
      (test-util/make-file-tree! dir [{"ExistingDirectory" ["ExistingFile.txt"]}])
      (let [expected (path/absolute dir "ExistingDirectory" "ExistingFile.txt")]
        (is (= expected (path/real (path/of dir "ExistingDirectory" "ExistingFile.txt"))))
        (is (= expected (path/real dir "ExistingDirectory" "ExistingFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/real dir "existingDIRECTORY" "existingFILE.txt"))))))

    (testing "Follows file symlinks."
      (path/create-symlink! (path/of dir "ExistingDirectory" "SymlinkFile.txt")
                            (path/of dir "ExistingDirectory" "ExistingFile.txt"))
      (let [expected (path/absolute dir "ExistingDirectory" "ExistingFile.txt")]
        (is (= expected (path/real dir "ExistingDirectory" "SymlinkFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/real dir "existingDIRECTORY" "symlinkFILE.txt"))))))

    (testing "Follows directory symlinks."
      (path/create-symlink! (path/of dir "SymlinkDirectory")
                            (path/of dir "ExistingDirectory"))
      (let [expected (path/absolute dir "ExistingDirectory" "ExistingFile.txt")]
        (is (= expected (path/real dir "SymlinkDirectory" "ExistingFile.txt")))
        (when-not fs/is-case-sensitive
          (is (= expected (path/real dir "symlinkDIRECTORY" "existingFILE.txt"))))))))

(deftest atomic-replace-test
  (test-util/with-temp-dir! dir
    (testing "Creates parent directories and replaces the target."
      (let [target (path/of dir "MissingDirectory" "target.txt")]
        (is (= (path/absolute target) (path/atomic-replace! target #(spit % "first"))))
        (is (= "first" (slurp target)))

        (path/atomic-replace!
          target
          (fn write-temp-path [temp-path]
            (spit temp-path "second")))
        (is (= "second" (slurp target)))))

    (testing "Supports target paths without a parent."
      (let [target (path/of (str "atomic-replace-test-" (random-uuid) ".txt"))]
        (try
          (is (= (path/absolute target) (path/atomic-replace! target #(spit % "content"))))
          (is (= "content" (slurp target)))
          (finally
            (when (path/exists? target)
              (path/delete! target))))))

    (testing "Propagates write failures, preserves the target, and cleans up the temp file."
      (let [target (path/of dir "Failure" "target.txt")]
        (path/create-parent-directories! target)
        (spit target "original")

        (is (thrown-with-msg?
              Exception
              #"write failed"
              (path/atomic-replace!
                target
                (fn write-temp-path [temp-path]
                  (spit temp-path "replacement")
                  (throw (Exception. "write failed"))))))

        (is (= "original" (slurp target)))
        (with-open [paths (Files/list (path/parent target))]
          (is (= #{target} (set (vec (.toArray paths))))))))))

;; The previous contents must be visible until the writer succeeds, even
;; when it has flushed bytes to disk before reporting an error.
(deftest atomic-write-test
  (test-util/with-temp-dir! directory
    (let [target (path/of directory "target.txt")]
      (spit target "original")
      (is (thrown-with-msg?
            IOException
            #"write failed"
            (path/atomic-write! target
              (fn write-partial-content! [output-stream]
                (spit output-stream "partial")
                (is (= "original" (slurp target)))
                (throw (IOException. "write failed"))))))
      (is (= "original" (slurp target)))
      (is (= ::written
             (path/atomic-write! target
               (fn write-complete-content! [output-stream]
                 (spit output-stream "complete")
                 (is (= "original" (slurp target)))
                 ::written))))
      (is (= "complete" (slurp target)))
      (is (= #{"target.txt"} (set (.list directory))))
      (is (thrown? IOException (path/atomic-write! directory #(spit % "invalid")))))))

;; Follow every link in a relative chain, but never replace a broken link
;; or update the old destination after the link has been redirected.
(deftest atomic-write-symlinks-test
  (test-util/with-temp-dir! directory
    (let [target (path/of directory "target.txt")
          other (path/of directory "other.txt")
          link (path/of directory "link.txt")
          alias (path/of directory "alias.txt")]
      (spit target "original")
      (spit other "other")
      (path/create-symlink! link (path/leaf target))
      (path/create-symlink! alias (path/leaf link))
      (path/atomic-write! alias #(spit % "updated"))
      (is (= "updated" (slurp target)))
      (is (= (path/leaf target) (Files/readSymbolicLink link)))
      (is (= (path/leaf link) (Files/readSymbolicLink alias)))
      (is (thrown? IOException
                   (path/atomic-write! alias
                     (fn redirect-link! [output-stream]
                       (spit output-stream "stale")
                       (path/delete! link)
                       (path/create-symlink! link (path/leaf other))))))
      (is (= "updated" (slurp target)))
      (is (= "other" (slurp alias)))
      (path/delete! other)
      (is (thrown? IOException (path/atomic-write! alias #(spit % "invalid"))))
      (is (path/symlink? alias))
      (is (path/symlink? link))
      (is (not (path/exists? other))))))

;; A replacement would silently split the two names of a hard-linked file.
;; Refuse the save on Windows and Unix and allow a retry after unlinking.
(deftest atomic-write-hard-links-test
  (test-util/with-temp-dir! directory
    (let [target (path/of directory "target.txt")
          link (path/of directory "link.txt")]
      (spit target "original")
      (Files/createLink link target)
      (is (thrown-with-msg? FileSystemException #"hard links"
                            (path/atomic-write! target #(spit % "replacement"))))
      (is (path/same? link target))
      (is (= "original" (slurp link)))
      (is (= #{"target.txt" "link.txt"} (set (.list directory))))
      (path/delete! link)
      (path/atomic-write! target #(spit % "replacement"))
      (is (= "replacement" (slurp target))))))

;; An atomic write must preserve the target's access permissions instead of
;; leaving the restrictive defaults or inherited ACL of the temporary file.
(deftest atomic-write-permissions-test
  (test-util/with-temp-dir! directory
    (let [target (path/of directory "target.txt")
          ^LinkOption/1 link-options (make-array LinkOption 0)
          file-store (Files/getFileStore (path/of directory))]
      (spit target "original")
      (when (.supportsFileAttributeView file-store PosixFileAttributeView)
        (let [attributes "posix:owner,group,permissions"]
          (doseq [mode ["rwxr-x---" "rw-rw-r--"]]
            (Files/setPosixFilePermissions target (PosixFilePermissions/fromString mode))
            (let [original (Files/readAttributes target attributes link-options)]
              (path/atomic-write! target #(spit % mode))
              (is (= mode (slurp target)))
              (is (= original (Files/readAttributes target attributes link-options)))))))
      (when (.supportsFileAttributeView file-store AclFileAttributeView)
        (let [^AclFileAttributeView view
              (Files/getFileAttributeView target AclFileAttributeView link-options)

              owner (.getOwner view)

              ;; Give the file a distinct ACL from its parent directory.
              entry
              (-> (AclEntry/newBuilder)
                  (.setType AclEntryType/ALLOW)
                  (.setPrincipal owner)
                  (.setPermissions (EnumSet/of AclEntryPermission/READ_ATTRIBUTES))
                  (.build))]
          (.setAcl view (into [entry] (.getAcl view)))
          (let [original (.getAcl view)]
            (path/atomic-write! target #(spit % "updated"))
            (is (= owner (.getOwner view)))
            (is (= original (.getAcl view))))))
      (when (and (.supportsFileAttributeView file-store DosFileAttributeView)
                 (not (.supportsFileAttributeView file-store PosixFileAttributeView)))
        (let [^DosFileAttributeView view
              (Files/getFileAttributeView target DosFileAttributeView link-options)]
          (.setHidden view true)
          (.setSystem view true)
          (path/atomic-write! target #(spit % "updated"))
          (is (.isHidden (.readAttributes view)))
          (is (.isSystem (.readAttributes view))))))))

;; Linux stores the ACL mask in the group mode bits. Copying just those bits
;; would grant the owning group access intended only for the named user.
(deftest atomic-write-linux-access-acl-test
  (when (os/is-linux?)
    (test-util/with-temp-dir! directory
      (let [target (path/of directory "target.txt")
            plain (path/of directory "plain.txt")
            access-acl "system.posix_acl_access"

            ;; Linux posix_acl_xattr_header and posix_acl_xattr_entry values.
            ;; Use the kernel format so the test can run without setfacl.
            entries
            [[1 6 -1]     ; Owner can read and write.
             [2 4 65534]  ; User 65534 can read.
             [4 0 -1]     ; Owning group has no access.
             [16 4 -1]    ; Mask allows reading.
             [32 0 -1]]   ; Others have no access.

            buffer
            (doto (ByteBuffer/allocate (+ 4 (* 8 (count entries))))
              (.order ByteOrder/LITTLE_ENDIAN)
              (.putInt 2))]
        (doseq [[tag permissions id] entries]
          (doto buffer
            (.putShort (short tag))
            (.putShort (short permissions))
            (.putInt (int id))))
        (spit target "original")
        (spit plain "original")
        (Files/setPosixFilePermissions plain (PosixFilePermissions/fromString "rw-r-----"))
        (XAttrUtil/lSetXAttr (str target) access-acl (.array buffer))
        (path/atomic-write! target #(spit % "updated"))
        (is (= (vec (.array buffer)) (vec (XAttrUtil/lGetXAttrBytes (str target) access-acl))))
        (is (= "updated" (slurp target)))
        (testing "A file without an ACL stays free of the directory's default ACL."
          (XAttrUtil/lSetXAttr (str directory) "system.posix_acl_default" (.array buffer))
          (path/atomic-write! plain #(spit % "updated"))
          (is (not (.contains (XAttrUtil/lListXAttr (str plain)) access-acl)))
          (is (= "updated" (slurp plain))))))))

;; macOS access entries can override the POSIX mode. Keep explicit entries
;; and discard entries inherited only by the temporary file.
(deftest atomic-write-mac-access-acl-test
  (when (os/is-mac-os?)
    (test-util/with-temp-dir! directory
      (let [target (path/of directory "target.txt")
            plain (path/of directory "plain.txt")

            access-entries
            (fn access-entries [file]
              (-> (process/exec! "/bin/ls" "-le" (str file))
                  (string/split-lines)
                  (subvec 1)))]
        (spit target "original")
        (spit plain "original")
        (process/exec! "/bin/chmod" "+a" "everyone deny execute" (str target))
        (process/exec! "/bin/chmod" "+a" "everyone deny execute,file_inherit,only_inherit" (str directory))
        (let [original (access-entries target)]
          (is (= 1 (count original)))
          (path/atomic-write! target #(spit % "updated"))
          (is (= original (access-entries target)))
          (is (= "updated" (slurp target))))
        (path/atomic-write! plain #(spit % "updated"))
        (is (= [] (access-entries plain)))
        (is (= "updated" (slurp plain)))))))
