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

#ifndef DM_GAMESYS_COMPONENT_RENDER_H
#define DM_GAMESYS_COMPONENT_RENDER_H

#include <gameobject/gameobject.h>
#include <render/render.h>
#include <render/render_frame_storage.h>
#include <resource/resource.h>

namespace dmGameSystem
{
    struct ComponentRenderContext;
    struct FontResource;

    /**
     * Identifies the input tables for one component-world capture. Copy this structure
     * if draw callbacks need it later; do not store a pointer to the callback argument.
     * The frame and input data stay valid until the matching EndFrame returns.
     * Each capture has its own table range, even when capturing the same world again.
     */
    struct ComponentRenderFrame
    {
        const dmRender::RenderFrameView* m_Frame;
        uint32_t                         m_FirstTable;
        uint32_t                         m_TableCount;
        // Index of the slot this component reserved in the inline render list.
        // A sprite can be captured before a tilemap but submitted after it. Filling
        // the reserved slot keeps the sprite first when both have the same depth.
        // RENDERLIST_INVALID_DISPATCH means no slot was reserved.
        dmRender::HRenderListDispatch    m_ReservedDispatch;
    };

    /**
     * Initialize component renderer state on first consumption, on the render owner.
     * Return partial state through state if failure requires cleanup: Destroy is called
     * once for non-null state on failure. Initialization is never retried.
     * @param renderer_context Registered renderer-owned/read-safe context
     * @param init_data Owned immutable copy of world initialization data
     * @param init_size Size of init_data in bytes
     * @param state Output renderer state; null is allowed on success
     * @return RENDER_FRAME_OK on success, or a fatal initialization error
     */
    typedef dmRender::RenderFrameResult (*FComponentRenderInitialize)(void* renderer_context, const void* init_data, uint32_t init_size, void** state);

    /**
     * Prepare this component's rendering from its captured inputs. Runs on the render
     * owner and must not read mutable game data.
     *
     * Update renderer-owned items: transforms, bounds, materials, draw order and batch
     * data. Disable unused items, then submit the dispatch. Items and their caches can
     * be reused across frames; keeping an item does not keep its graphics resources alive.
     *
     * Draw and visibility callbacks also run on the render owner. They may read these
     * inputs until the matching EndFrame returns. Keep input references separate for
     * each capture. Use item user data to find the renderer's data for that capture,
     * not to point back to a game component.
     *
     * Set sphere/AABB/OBB bounds that cover the whole item so the renderer can cull it.
     * Without bounds, the dispatch's visibility callback decides whether it is visible;
     * without that callback, it is always visible. Each view may have different visibility,
     * so store culling results separately from the read-only captured inputs.
     *
     * An error is reported, but EndFrame and the remaining accepted work still run.
     * @param renderer_context Registered renderer-owned/read-safe context
     * @param state State returned by initialization
     * @param frame Borrowed frame and the input-table range for this capture
     * @return RENDER_FRAME_OK on success, or a fatal consumption error
     */
    typedef dmRender::RenderFrameResult (*FComponentRenderConsume)(void* renderer_context, void* state, const ComponentRenderFrame& frame);

    /**
     * Clean up this capture on the render owner after all render passes have run.
     * Called once for each Consume, in capture order, even if nothing was drawn or
     * Consume returned an error. Not called if initialization failed.
     *
     * Before returning, finish any CPU work that reads these inputs and clear all
     * stored pointers to them. Keep reusable render items and working buffers for later
     * frames. GPU work may still be running, so uploads that need the data longer must
     * use separately owned storage.
     * @param renderer_context Registered renderer-owned/read-safe context
     * @param state State returned by successful initialization, including null state
     * @param frame Same frame and table range supplied to Consume
     */
    typedef void (*FComponentRenderEndFrame)(void* renderer_context, void* state, const ComponentRenderFrame& frame);

    /**
     * Destroy component renderer state on the render owner after its final frame reference is released.
     * Also used to clean up partial initialization. CPU retirement does not imply GPU completion.
     * @param renderer_context Registered renderer-owned/read-safe context
     * @param state State returned by initialization
     */
    typedef void (*FComponentRenderDestroy)(void* renderer_context, void* state);

    /**
     * Component renderer callbacks copied on world creation; all are required. Callback code
     * and renderer_context must outlive queued frames and deferred world destruction.
     * These gamesys functions execute on the render owner, not necessarily the game thread.
     */
    struct ComponentRenderCallbacks
    {
        FComponentRenderInitialize m_Initialize;
        FComponentRenderConsume    m_Consume;
        FComponentRenderEndFrame   m_EndFrame;
        FComponentRenderDestroy    m_Destroy;
    };

    /**
     * Immutable initialization values copied for each component-world lifetime.
     * Contains no collection handle, game world or mutable game component context.
     */
    struct ComponentRenderWorldInfo
    {
        uint64_t m_WorldId;
        uint32_t m_ComponentIndex;
        uint32_t m_MaxInstances;
        uint32_t m_MaxComponentInstances;
    };

    /**
     * Borrowed game-side capture inputs. Copy values and retain dependencies into
     * m_Frame; renderer callbacks never receive this structure or its game pointers.
     */
    struct ComponentRenderCaptureParams
    {
        dmRender::HRenderFrameStorage m_Frame;
        ComponentRenderContext*       m_CaptureContext;
        void*                         m_World;
        void*                         m_Context;
        dmGameObject::HCollection     m_Collection;
    };

    /**
     * Capture a snapshot of a component world's render inputs on the game owner.
     * Copy values and retain dependencies into the frame for later consumption by the
     * render owner. Use one table per array of inputs. The five highest uint32_t
     * table types are reserved for frame metadata and dispatch.
     * @param params Borrowed game state and building frame
     * @return RENDER_FRAME_OK on success; any error rejects the complete frame capture
     */
    typedef dmRender::RenderFrameResult (*FComponentRenderCapture)(const ComponentRenderCaptureParams& params);

    /**
     * Keep this component's place in the inline render list. Call once during
     * capture if the world will submit a dispatch. When the consumer builds
     * the entire list, it already visits the components in order.
     */
    void ReserveComponentRenderDispatch(const ComponentRenderCaptureParams& params);

    /**
     * Labels and GUI nodes share one font dispatch. Reserve its inline position
     * at the first text capture, including text from nested collections.
     * @return Reserved slot for FlushTexts, or RENDERLIST_INVALID_DISPATCH when the renderer builds the list
     */
    dmRender::HRenderListDispatch ReserveComponentTextDispatch(const ComponentRenderCaptureParams& params);

    /**
     * Keep a resource alive until the frame is cancelled or retired. Components
     * sharing a resource in the same capture only take one reference between them.
     * @param params Current capture, including the collection that owns the resource
     * @param resource Loaded resource owning the data used by the renderer
     * @return Frame result, or an error that cancels the capture
     */
    dmRender::RenderFrameResult RetainComponentRenderResource(const ComponentRenderCaptureParams& params, void* resource);

    /**
     * Keep the font and its current fallback fonts alive until the frame is released.
     * A captured layout can still use glyphs from a fallback removed after capture.
     */
    dmRender::RenderFrameResult RetainComponentRenderFont(const ComponentRenderCaptureParams& params, FontResource* font);

    /**
     * Keep a loaded resource alive for captured component inputs. Call on the game owner;
     * cancellation or retirement releases the added reference on that same owner.
     * The factory must outlive the frame, and its mutation guard must protect captured
     * readers from reload/replacement. A reference alone does not freeze resource contents.
     * Retain the resource owning any borrowed arrays or nested dependencies, not an interior
     * pointer. Each call uses one frame-reference slot, including repeated resources.
     * @param factory Factory owning the currently loaded resource
     * @param frame Building frame receiving the retained reference
     * @param resource Loaded resource already held by the caller
     * @return Frame result; failure leaves the caller's reference count unchanged
     */
    dmRender::RenderFrameResult RetainComponentRenderResource(dmResource::HFactory factory, dmRender::HRenderFrameStorage frame, void* resource);

    /**
     * Internal component opt-in, not an SDK interface. m_RenderContext must be
     * renderer-owned/read-safe and outlive deferred destruction; never reuse the mutable
     * game context. Initialize receives a copied ComponentRenderWorldInfo as init_data.
     */
    struct ComponentRenderType
    {
        ComponentRenderCallbacks m_RenderCallbacks;
        FComponentRenderCapture  m_Capture;
        void*                    m_RenderContext;
    };
}

#endif // DM_GAMESYS_COMPONENT_RENDER_H
