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

(ns editor.async
  (:require [cljfx.api :as fx]
            [dynamo.graph :as g]
            [editor.future :as future]
            [util.coll :as coll]))

(set! *warn-on-reflection* true)

(defmacro future-on-fx-thread
  "Evaluates body on the UI thread and returns a CompletableFuture.

  Runs immediately when called on the UI thread. Exceptions complete the
  returned future exceptionally."
  [& body]
  `(let [completion# (future/make)]
     (fx/on-fx-thread
       (try
         (future/complete! completion# (do ~@body))
         (catch Throwable error#
           (future/fail! completion# error#))))
     completion#))

(defn call-with-auto-evaluation-context [await-commit result-fn]
  (let [evaluation-context (g/make-evaluation-context)

        result
        (try
          (result-fn evaluation-context)
          (catch Throwable error
            (g/close-evaluation-context! evaluation-context)
            (throw error)))

        commit
        (fx/on-fx-thread
          (g/update-system-from-evaluation-context! evaluation-context))]
    ;; The wait is outside the try block. If it is interrupted, the queued UI
    ;; commit still runs eventually and will close the evaluation-context.
    (when await-commit @commit)
    result))

(defmacro with-auto-evaluation-context
  "Evaluates on the calling thread and queues a UI-thread commit.

  Merges materializations and cache entries on the UI thread. Returns the body's
  result without waiting for the merge. The evaluation-context must not escape
  the body.
  Pass it explicitly to graph reads and helpers; calls without an
  evaluation-context create their own evaluation-context and commit on the
  calling thread."
  [evaluation-context & body]
  `(call-with-auto-evaluation-context
     false
     (fn [~evaluation-context]
       (g/do-strict-evaluation-context-scope-body ~@body))))

(defmacro with-auto-evaluation-context!
  "Evaluates on the calling thread and waits for a UI-thread commit.

  Commits materializations and cache entries on the UI thread, then
  returns the body's result. The evaluation-context must not escape the body.
  Pass it explicitly to graph reads and helpers; calls without an
  evaluation-context create their own evaluation-context and commit on the
  calling thread."
  [evaluation-context & body]
  `(call-with-auto-evaluation-context
     true
     (fn [~evaluation-context]
       (g/do-strict-evaluation-context-scope-body ~@body))))

(defn- let-ec-form
  [with-auto-evaluation-context-symbol bindings body]
  {:pre [(vector? bindings)
         (even? (count bindings))]}
  (let [private-bindings
        (coll/into-> bindings []
          (partition-all 2)
          (mapcat destructure))

        public-symbols
        (coll/into-> private-bindings []
          (take-nth 2)
          (distinct))]
    (list*
      `let
      [public-symbols
       (list with-auto-evaluation-context-symbol 'evaluation-context
             (list `let* private-bindings public-symbols))]
      body)))

(defmacro let-ec
  "Like g/let-ec, but queues the evaluation-context merge on the UI thread.

  Bindings are evaluated on the calling thread. The implicit evaluation-context
  is only available in the bindings; the body runs after the merge is queued."
  [bindings & body]
  (let-ec-form `with-auto-evaluation-context bindings body))

(defmacro let-ec!
  "Like g/let-ec, but commits the evaluation-context on the UI thread.

  Bindings are evaluated on the calling thread. The implicit evaluation-context
  is only available in the bindings; the body runs on the calling thread after
  the commit completes."
  [bindings & body]
  (let-ec-form `with-auto-evaluation-context! bindings body))
