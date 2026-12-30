// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#ifndef DM_GAMESYS_COMPONENT_RENDER_STATE_PRIVATE_H
#define DM_GAMESYS_COMPONENT_RENDER_STATE_PRIVATE_H

#include <gameobject/component.h>
#include <render/render.h>
#include <render/render_frame_queue.h>
#include <render/render_frame.h>

#include "component_render.h"

namespace dmGameSystem
{
    // Reserved gamesys dispatch table type. Renderer commands/metadata also reserve
    // UINT32_MAX-1 through UINT32_MAX-4; component input tables must use other IDs.
    static const uint32_t COMPONENT_RENDER_DISPATCH_TABLE_TYPE = UINT32_MAX;

    struct ComponentRenderContext;
    struct ComponentRenderStateContext;
    struct ComponentRenderWorld;
    typedef ComponentRenderContext* HComponentRenderContext;
    typedef ComponentRenderStateContext* HComponentRenderStateContext;
    typedef ComponentRenderWorld* HComponentRenderWorld;

    /** Register a release callback once per frame. Take a reference only when added is true. */
    dmRender::RenderFrameResult AddComponentRenderReference(const ComponentRenderCaptureParams& params, void* resource, dmRender::FRenderFrameRelease release, bool* added);

    /**
     * Create gamesys's component-rendering context before any collections are created.
     * There is one per register. It stores render callbacks, tracks each collection's
     * renderer state and captures inputs during gameobject's Render traversal.
     *
     * Does not create a thread. Supplying a renderer creates a frame queue even when
     * no components use captured inputs, so clear-only frames can still be submitted.
     * Legacy preparation supports components that have not migrated to captured inputs;
     * it requires inline execution.
     * @param regist Game-object register, which must outlive this context
     * @param execution Execution context, which must outlive this context
     * @param limits Initial storage per slot. Captured frames can grow beyond these sizes.
     * @param render_context Renderer, which must outlive this context; null for component-only tests
     * @param preparation Whether the render side or legacy game-side code prepares each frame
     * @return New context, or null if preparation is invalid, allocation fails or world callbacks cannot be installed
     */
    HComponentRenderContext NewComponentRenderContext(dmGameObject::HRegister regist, dmRender::HRenderExecution execution, const dmRender::RenderFrameLimits& limits, dmRender::HRenderContext render_context, dmRender::RenderFramePreparation preparation);

    /**
     * Register a game type and optional render bridge in one operation on the game owner.
     * Failure leaves no new component type, binding or queue behind. Existing bindings
     * and their queue remain unchanged. Called by the owning gamesys context.
     * @param context Component rendering bridge
     * @param type Game-side component type
     * @param render_type Render callbacks, or null to register a legacy game type
     * @return RESULT_OK, or a component/bridge registration error
     */
    dmGameObject::Result RegisterComponentType(HComponentRenderContext context, const dmGameObject::ComponentType& type, const ComponentRenderType* render_type);

    /**
     * Register callbacks for an existing type in a capture context, before world creation or pumping.
     * The first successful registration allocates frame storage; failure releases provisional storage.
     * @param context Component rendering bridge
     * @param component_index Actual component registration index
     * @param type Render-input capture callback, renderer callbacks and renderer context
     * @return RESULT_OK, or a game-object registration/allocation error
     */
    dmGameObject::Result RegisterComponentRenderType(HComponentRenderContext context, uint32_t component_index, const ComponentRenderType& type);

    /**
     * Bind a component declared with DM_DECLARE_COMPONENT_TYPE during its type creation.
     * Gameobject has assigned the next index but has yet to publish the type.
     * Registers without a gamesys renderer only create the game side.
     */
    dmGameObject::Result BindComponentRenderType(dmGameObject::HRegister regist, const dmGameObject::ComponentType& component, const ComponentRenderType& type);

    /**
     * Acquire a frame before simulation. The renderer handles backpressure and any wait.
     * Component-only contexts without registered render types need no storage.
     * @param context Component rendering bridge
     * @return RENDER_FRAME_OK, or an admission/component error
     */
    dmRender::RenderFrameResult BeginComponentRenderFrame(HComponentRenderContext context);

    /**
     * Capture into caller-owned storage on the game owner without submitting.
     * Recursive gameobject Render calls inherit this gamesys scope; nested root captures
     * are rejected.
     * @param context Component rendering bridge
     * @param collection Root collection to render/capture
     * @param frame Non-null building frame, valid throughout this synchronous call
     * @return True on success; false on invalid frame, nested capture or traversal/capture failure
     */
    bool CaptureComponentRenderData(HComponentRenderContext context, dmGameObject::HCollection collection, dmRender::HRenderFrameStorage frame);

    /**
     * Capture components into the admitted frame without submitting it. Pass commands
     * must be recorded before SubmitComponentRenderFrame. Only legacy preparation
     * calls the original component renderers.
     * @param context Component rendering bridge with an admitted frame
     * @param collection Root collection to render/capture
     * @return True on success; false on traversal, capture or renderer failure
     */
    bool RenderComponents(HComponentRenderContext context, dmGameObject::HCollection collection);

    /**
     * Borrow admitted storage for pass recording. No caller may publish it directly.
     * @param context Component rendering bridge
     * @return Building frame, or null if no frame is admitted
     */
    dmRender::HRenderFrameStorage GetComponentRenderFrame(HComponentRenderContext context);

    /**
     * Get who prepares and cleans up frames: the render side for captured inputs,
     * or the game side for legacy inline components. This choice is fixed at creation.
     * @param context Component rendering context
     * @return Frame preparation selected when the context was created
     */
    dmRender::RenderFramePreparation GetComponentRenderFramePreparation(HComponentRenderContext context);

    /** Return true if the game owner also draws the frame during submission. */
    bool IsComponentRenderInline(HComponentRenderContext context);

    /**
     * Submit the frame after its component data and render commands are recorded.
     * Inline mode renders now. Threaded mode waits for room in the queue, then hands
     * the same frame to the render thread. If submission fails, discard the unsubmitted
     * frame and release its references. Rendering errors are reported by BeginFrame/PostUpdate.
     * @param context Component rendering bridge with a frame ready to submit
     * @return RENDER_FRAME_OK when the frame is accepted, or a submission error
     */
    dmRender::RenderFrameResult SubmitComponentRenderFrame(HComponentRenderContext context);

    /**
     * Retire completed frame references on the game owner. Call after surrounding
     * render-script/draw work, before destructive PostUpdate. Cancels unused capture on
     * non-drawing updates/early exits. No queue means no work.
     * @param context Component rendering bridge
     */
    void EndComponentRenderFrame(HComponentRenderContext context);

    /**
     * Service deferred world destruction from the game owner without drawing a frame.
     * Inline pumps now; threaded execution wakes the render owner. Call after PostUpdate,
     * including non-drawing updates.
     * @param context Component rendering bridge
     * @return First component renderer or service scheduling error
     */
    dmRender::RenderFrameResult ServiceComponentRenderContext(HComponentRenderContext context);

    /**
     * Drain accepted frames, retire references and finish service, then shut down the
     * registered executor before deleting callback state. All collections must be deleted.
     * Cancels only unpublished work. The renderer owns the executor shutdown contract.
     * @param context Component rendering bridge on the game owner
     * @return RENDER_FRAME_OK when safe to delete, otherwise a queue shutdown error
     */
    dmRender::RenderFrameResult ShutdownComponentRenderContext(HComponentRenderContext context);

    /**
     * Get the shared frame queue for internal executor/test integration.
     * @param context Component rendering bridge
     * @return Frame queue, or null when no component has opted in
     */
    dmRender::HRenderFrameQueue GetComponentRenderQueue(HComponentRenderContext context);

    /**
     * Whether synchronous resource changes need to protect captured readers.
     * @param context Game-owned component bridge
     * @return True for consumer preparation, including inline execution
     */
    bool RequiresComponentRenderResourceBarrier(HComponentRenderContext context);

    /**
     * Pause frame admission and retire accepted readers before changing resources.
     * An empty reservation survives; a populated building frame is a conflict, not
     * something this call can wait for or cancel. Native game owners wait for their
     * executor, never the other way round. Nested accepted scopes share the barrier.
     * @param context Game-owned component bridge with an active executor when threaded
     * @return OK with admission paused, or an error without starting a mutation scope
     */
    dmRender::RenderFrameResult BeginComponentRenderResourceMutation(HComponentRenderContext context);

    /**
     * End an accepted resource mutation after its result is published on the game owner.
     * For graphics requests, call from completion, not immediately after enqueue. Failed
     * admission/execution must also end the scope. Does not wait for GPU completion.
     * @param context Bridge kept alive through the matching mutation completion
     */
    void EndComponentRenderResourceMutation(HComponentRenderContext context);

    /**
     * Read the first component renderer initialization, consumption or service-wake error
     * on the game owner. The error remains set until context deletion.
     * @param context Component rendering bridge
     * @return RENDER_FRAME_OK if no error has occurred, otherwise the first error
     */
    dmRender::RenderFrameResult GetComponentRenderResult(HComponentRenderContext context);

    /**
     * Read the number of component renderer-world records on the game owner.
     * @param context Component rendering bridge
     * @return Count including closed worlds awaiting render-owner destruction
     */
    uint32_t GetComponentRenderWorldCount(HComponentRenderContext context);

    /**
     * Delete the bridge on the game owner after ShutdownComponentRenderContext.
     * Individual DeleteWorld calls never block to drain. Callback contexts,
     * rendering and resources must remain alive through draining.
     * @param context Component rendering bridge ready for final teardown
     */
    void DeleteComponentRenderContext(HComponentRenderContext context);

    /**
     * Write owned input tables/references on the game owner. Do not publish/reset the frame
     * or reenter the manager. UINT32_MAX through UINT32_MAX-4 are reserved for the
     * complete-frame dispatch, pass and metadata tables.
     * @param frame Building frame to append inputs to
     * @param producer_context Borrowed producer data, never stored in the frame
     * @return dmRender::RENDER_FRAME_OK on success; any error rejects the complete capture
     */
    typedef dmRender::RenderFrameResult (*FComponentRenderWriteInputs)(dmRender::HRenderFrameStorage frame, void* producer_context);

    /**
     * Create a component lifetime manager on the game owner. Creates no thread.
     * @param execution Execution context, which must outlive the manager
     * @return New manager, or null on allocation failure
     */
    HComponentRenderStateContext NewComponentRenderStateContext(dmRender::HRenderExecution execution);

    /**
     * Set the optional service wake target on the game owner, before creating any worlds.
     * Without a queue, the caller must explicitly service deferred destruction.
     * @param context Component lifetime manager
     * @param queue Service queue, or null; a configured queue must outlive all worlds
     */
    void SetComponentRenderStateQueue(HComponentRenderStateContext context, dmRender::HRenderFrameQueue queue);

    /**
     * Delete the manager on the game owner after all worlds are destroyed and pumps stopped/joined.
     * Close game worlds and capture admission, consume/game-retire accepted frames, then
     * service destruction until the world count is zero BEFORE stopping the queue. The
     * queue must remain open for wake requests from final reference releases.
     * @param context Manager with no remaining worlds or active callbacks
     */
    void DeleteComponentRenderStateContext(HComponentRenderStateContext context);

    /**
     * Create a lifetime record on the game owner; renderer state is initialized lazily.
     * Copies initialization bytes, but does not adopt/release embedded pointers. Use values
     * or independently retained/read-safe references, not mutable game pointers. Keep any
     * referenced data valid until destruction. Never-consumed worlds skip Initialize/Destroy.
     * @param context Component lifetime manager
     * @param callbacks Required renderer callbacks, copied into the record
     * @param renderer_context Renderer-owned/read-safe context, valid until deferred destruction
     * @param init_data Initialization data, or null when init_size is zero
     * @param init_size Initialization data size in bytes
     * @return Lifetime handle, or null on invalid arguments, capacity or allocation failure
     */
    HComponentRenderWorld NewComponentRenderWorld(HComponentRenderStateContext context, const ComponentRenderCallbacks& callbacks, void* renderer_context, const void* init_data, uint32_t init_size);

    /**
     * Close a world on the game owner. Accepted frames keep it alive independently of game data.
     * @param world Lifetime handle; invalid for further calls after this operation
     */
    void DeleteComponentRenderWorld(HComponentRenderWorld world);

    /**
     * Capture one component world on the game owner. Adds one internal dispatch table and
     * one retained world reference in addition to the producer's payloads.
     * @param world Open lifetime handle
     * @param frame Building frame
     * @param write_inputs Callback writing the component's input tables and references
     * @param producer_context Borrowed capture context, used only during this call
     * @return dmRender::RENDER_FRAME_OK on success; any error poisons the frame, which must be cancelled
     */
    dmRender::RenderFrameResult CaptureComponentRenderWorld(HComponentRenderWorld world, dmRender::HRenderFrameStorage frame, FComponentRenderWriteInputs write_inputs, void* producer_context);

    /** Reserve one inline dispatch for the current world, even if it is visited twice. */
    void ReserveInlineDispatch(HComponentRenderStateContext context, dmRender::HRenderContext render_context, dmRender::RenderFrameId frame_id);

    /**
     * Call Consume for each component capture on the render owner, initializing its
     * renderer state first if needed. Failed initialization cleans up partial state and
     * skips that world's Consume. The first error is saved, but other captures still run.
     *
     * After all render passes, call EndComponentRenderFrameConsumption with the same
     * frame before returning to the queue. Until then, do not start consuming another
     * frame or release this frame's storage.
     * @param context Component lifetime manager
     * @param frame Submitted frame containing captured inputs, not mutable game data
     */
    void BeginComponentRenderFrameConsumption(HComponentRenderStateContext context, const dmRender::RenderFrameView& frame);

    /**
     * Call each capture's EndFrame on the render owner after all render passes, so
     * components can clear their pointers to captured inputs. Call even if nothing
     * was drawn or Consume failed. Captures with failed initialization are skipped.
     * Does not release the frame's storage or destroy renderer worlds.
     * @param context Component lifetime manager
     * @param frame Same frame passed to BeginComponentRenderFrameConsumption
     */
    void EndComponentRenderFrameConsumption(HComponentRenderStateContext context, const dmRender::RenderFrameView& frame);

    /**
     * Queue callback for component-only frames with no render passes. Calls
     * BeginComponentRenderFrameConsumption and EndComponentRenderFrameConsumption
     * back to back. Frames with render passes must call these separately, with the
     * passes in between.
     * @param context Component lifetime manager
     * @param frame Submitted frame containing captured component inputs
     */
    void ConsumeComponentRenderFrame(void* context, const dmRender::RenderFrameView& frame);

    /**
     * Service deferred world destruction on the render owner, including without drawing.
     * Uses TryLock to detach pending records, then calls destructors outside the lock.
     * @param context Component lifetime manager
     */
    void ServiceComponentRenderState(void* context);

    /**
     * Read the number of live renderer-world records on the game owner.
     * @param context Component lifetime manager
     * @return Count including closed worlds awaiting renderer destruction
     */
    uint32_t GetComponentRenderStateWorldCount(HComponentRenderStateContext context);

    /**
     * Read the first asynchronous init/consume/service-wake error on the game owner.
     * The caller must observe/report failures; errors remain set until manager deletion.
     * @param context Component lifetime manager
     * @return dmRender::RENDER_FRAME_OK if no error has occurred, otherwise the first error
     */
    dmRender::RenderFrameResult GetComponentRenderStateResult(HComponentRenderStateContext context);
}

#endif // DM_GAMESYS_COMPONENT_RENDER_STATE_PRIVATE_H
