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

#include <assert.h>
#include <string.h>
#include <float.h>
#include <algorithm>

#include <dlib/hash.h>
#include <dlib/memprofile.h>
#include <dlib/hashtable.h>
#include <dlib/profile.h>
#include <dlib/math.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/dlib/intersection.h>

#include <resource/resource.h>

#include <ddf/ddf.h>
#include <platform/window.hpp>

#include "render_private.h"
#include "render_script.h"
#include "render_frame.h"
#include "render_graphics_service.h"
#include "debug_renderer.h"
#include "font/font_renderer.h"

DM_PROPERTY_GROUP(rmtp_Render, "Renderer", 0);
DM_PROPERTY_U32(rmtp_GpuBatchCacheHits, 0, PROFILE_PROPERTY_FRAME_RESET, "# GPU draws reusing prepared candidates and batches", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuBatchCacheBuilds, 0, PROFILE_PROPERTY_FRAME_RESET, "# prepared GPU candidate lists rebuilt", &rmtp_Render);

namespace dmRender
{
    using namespace dmVMath;

    static void UpdateRenderContextMatrices(HRenderContext render_context, const Matrix4& view, const Matrix4& projection)
    {
        static const Matrix4 adjusted_ndc_matrix = []()
        {
            Matrix4 ndc_matrix = Matrix4::identity();
            ndc_matrix.setElem(2, 2, 0.5f);
            ndc_matrix.setElem(3, 2, 0.5f);
            return ndc_matrix;
        }();

        render_context->m_View = view;
        render_context->m_Projection = projection;
        render_context->m_ViewProj = projection * view;
        render_context->m_ProjectionAdjustedNDC = adjusted_ndc_matrix * projection;
        render_context->m_ViewProjAdjustedNDC = adjusted_ndc_matrix * render_context->m_ViewProj;
    }

    const char* RENDER_SOCKET_NAME = "@render";

    // Declararions are in render.h
    const dmhash_t VERTEX_STREAM_POSITION             = dmHashString64("position");
    const dmhash_t VERTEX_STREAM_NORMAL               = dmHashString64("normal");
    const dmhash_t VERTEX_STREAM_TANGENT              = dmHashString64("tangent");
    const dmhash_t VERTEX_STREAM_COLOR                = dmHashString64("color");
    const dmhash_t VERTEX_STREAM_TEXCOORD0            = dmHashString64("texcoord0");
    const dmhash_t VERTEX_STREAM_TEXCOORD1            = dmHashString64("texcoord1");
    const dmhash_t VERTEX_STREAM_PAGE_INDEX           = dmHashString64("page_index");
    const dmhash_t VERTEX_STREAM_WORLD_MATRIX         = dmHashString64("mtx_world");
    const dmhash_t VERTEX_STREAM_NORMAL_MATRIX        = dmHashString64("mtx_normal");
    const dmhash_t VERTEX_STREAM_BONE_WEIGHTS         = dmHashString64("bone_weights");
    const dmhash_t VERTEX_STREAM_BONE_INDICES         = dmHashString64("bone_indices");
    const dmhash_t VERTEX_STREAM_ANIMATION_DATA       = dmHashString64("animation_data");
    const dmhash_t VERTEX_STREAM_TEXTURE_TRANSFORM_2D = dmHashString64("texture_transform_2d");
    const dmhash_t VERTEX_STREAM_MORPH_TARGET_WEIGHTS = dmHashString64("morph_targets_weights");
    const dmhash_t SAMPLER_POSE_MATRIX_CACHE          = dmHashString64("pose_matrix_cache");
    const dmhash_t SAMPLER_MORPH_TARGETS              = dmHashString64("morph_targets");
    const dmhash_t CONSTANT_MORPH_TARGETS_WEIGHTS     = dmHashString64("morph_targets_weights");

    StencilTestParams::StencilTestParams()
    {
        Init();
    }

    void StencilTestParams::Init()
    {
        // Text batching hashes the full representation, including padding bits.
        memset(this, 0, sizeof(*this));
        m_Front.m_Func = dmGraphics::COMPARE_FUNC_ALWAYS;
        m_Front.m_OpSFail = dmGraphics::STENCIL_OP_KEEP;
        m_Front.m_OpDPFail = dmGraphics::STENCIL_OP_KEEP;
        m_Front.m_OpDPPass = dmGraphics::STENCIL_OP_KEEP;
        m_Back.m_Func = dmGraphics::COMPARE_FUNC_ALWAYS;
        m_Back.m_OpSFail = dmGraphics::STENCIL_OP_KEEP;
        m_Back.m_OpDPFail = dmGraphics::STENCIL_OP_KEEP;
        m_Back.m_OpDPPass = dmGraphics::STENCIL_OP_KEEP;
        m_Ref = 0;
        m_RefMask = 0xff;
        m_BufferMask = 0xff;
        m_ColorBufferMask = 0xf;
        m_ClearBuffer = 0;
        m_SeparateFaceStates = 0;
    }

    RenderObject::RenderObject()
    {
        Init();
    }

    void RenderObject::Init()
    {
        // See case 2264 why this method was added
        memset(this, 0, sizeof(RenderObject));
        m_WorldTransform = Matrix4::identity();
        m_TextureTransform = Matrix4::identity();
    }

    RenderContextParams::RenderContextParams()
    : m_ScriptContext(0x0)
    , m_SystemFontMap(0)
    , m_ShaderProgramDesc(0x0)
    , m_GraphicsService(0)
    , m_MaxRenderTypes(0)
    , m_MaxInstances(0)
    , m_MaxRenderTargets(0)
    , m_ShaderProgramDescSize(0)
    , m_MaxCharacters(0)
    , m_MaxBatches(0)
    , m_VectorFontBands(8)
    , m_CommandBufferSize(1024)
    , m_MaxDebugVertexCount(0)
    , m_GpuDrivenInstancingEnabled(true)
    , m_UseThread(false)
    {

    }

    RenderScriptContext::RenderScriptContext()
    : m_LuaState(0)
    , m_CommandBufferSize(0)
    {

    }

    static const uint32_t GRAPHICS_SERVICE_REQUEST_CAPACITY = 256;

    static HRenderContext CreateRenderContext(dmGraphics::HContext graphics_context, const RenderContextParams& params,
                                              HRenderExecution execution, HGraphicsService service)
    {
        RenderContext* context = new RenderContext();
        context->m_GraphicsContext = graphics_context;
        context->m_LastWindowWidth = dmMath::Max(1u, dmGraphics::GetWidth(graphics_context));
        context->m_LastWindowHeight = dmMath::Max(1u, dmGraphics::GetHeight(graphics_context));
        SetCameraWindowSize(context, dmGraphics::GetWindowWidth(graphics_context), dmGraphics::GetWindowHeight(graphics_context));
        context->m_Execution = execution;
        context->m_GraphicsService = service;
        context->m_RenderPauseReasons = 0;
        context->m_ContextLostNotified = 0;
        context->m_RenderObjects.SetCapacity(params.m_MaxInstances);
        context->m_SystemFontMap = params.m_SystemFontMap;
        context->m_VectorFontBands = params.m_VectorFontBands;
        if (context->m_VectorFontBands < 1 || context->m_VectorFontBands > 32)
        {
            dmLogWarning("Invalid 'render.vector_font_bands' %u; expected 1-32. Using 8.", context->m_VectorFontBands);
            context->m_VectorFontBands = 8;
        }

        context->m_Recording.m_RenderScriptContext.m_CommandBufferSize = params.m_CommandBufferSize;
        UpdateRenderContextMatrices(context, Matrix4::identity(), Matrix4::identity());

        dmGraphics::AdapterFamily adapter = dmGraphics::GetInstalledAdapterFamily();
        context->m_MultiBufferingRequired = adapter == dmGraphics::ADAPTER_FAMILY_VULKAN ||
                                            adapter == dmGraphics::ADAPTER_FAMILY_WEBGPU ||
                                            adapter == dmGraphics::ADAPTER_FAMILY_DIRECTX ||
                                            adapter == dmGraphics::ADAPTER_FAMILY_METAL ||
                                            adapter == dmGraphics::ADAPTER_FAMILY_VENDOR;
        context->m_UseAdjustedNDC = adapter == dmGraphics::ADAPTER_FAMILY_VULKAN ||
                                    adapter == dmGraphics::ADAPTER_FAMILY_WEBGPU ||
                                    adapter == dmGraphics::ADAPTER_FAMILY_DIRECTX ||
                                    adapter == dmGraphics::ADAPTER_FAMILY_METAL ||
                                    adapter == dmGraphics::ADAPTER_FAMILY_VENDOR;

        context->m_RenderListDispatch.SetCapacity(RENDERLIST_MAX_DISPATCHES);
        context->m_RenderItemDispatches.SetCapacity(8);
        context->m_RenderItemDispatches.Push(0); // Reserve the invalid handle.
        context->m_SubmittedRenderItemDispatches.SetCapacity(RENDERLIST_MAX_DISPATCHES);
        context->m_FirstFreeRenderItem = ~0u;
        SetLightBufferCount(context, 0);

        dmMessage::Result r = dmMessage::NewSocket(RENDER_SOCKET_NAME, &context->m_Socket);
        assert(r == dmMessage::RESULT_OK);
        SetupContextEventCallback(context, &OnContextEvent);
        return context;
    }

    HRenderContext NewRenderContext(dmGraphics::HContext graphics_context, const RenderContextParams& render_params,
                                    ExecutionMode mode, bool run_while_iconified)
    {
        DM_MEMORY_SCOPE("Render/Context");
        GraphicsServiceParams params = {};
        params.m_GraphicsContext = graphics_context;
        params.m_MaxRequests = GRAPHICS_SERVICE_REQUEST_CAPACITY;
        params.m_MaxPayloadBytes = 8 * 1024 * 1024;
        params.m_Mode = mode;
        ExecutionSelection selection;
        HGraphicsService service = NewGraphicsService(params, &selection);
        if (!service)
        {
            const char* reason = selection.m_ExecutionMode == EXECUTION_MODE_INVALID ? GetExecutionResultString(selection.m_ExecutionResult) : "allocation failed";
            dmLogError("Failed to create graphics service: %s.", reason);
            return 0;
        }

        HRenderContext context = CreateRenderContext(graphics_context, render_params, GetGraphicsServiceExecution(service), service);
        context->m_OwnsGraphicsService = true;
        context->m_RunWhileIconified = run_while_iconified;
        return context;
    }

    HRenderContext NewRenderContext(dmGraphics::HContext graphics_context, const RenderContextParams& params)
    {
        // Standalone callers either supply a longer-lived service or let this
        // context own execution without a graphics request queue.
        ExecutionSelection selection;
        ExecutionMode mode = params.m_UseThread ? EXECUTION_MODE_THREADED : EXECUTION_MODE_INLINE;
        HRenderExecution execution = params.m_GraphicsService ? GetGraphicsServiceExecution(params.m_GraphicsService)
                                                            : NewRenderExecution(mode, false, &selection);
        if (!execution)
        {
            dmLogError("Unable to create render context: %s", GetExecutionResultString(selection.m_ExecutionResult));
            return 0;
        }

        // Initialization still mixes game-owned Lua and graphics calls. A service
        // must not bypass that gate, even when called by a bound render owner.
        if (params.m_GraphicsService && GetRenderExecutionMode(execution) != EXECUTION_MODE_INLINE)
        {
            dmLogError("Unable to create render context: threaded renderer initialization unavailable");
            return 0;
        }

        if (params.m_GraphicsService && GetGraphicsServiceContext(params.m_GraphicsService) != graphics_context)
        {
            dmLogError("Unable to create render context: graphics service context mismatch");
            return 0;
        }

        if (params.m_GraphicsService && !IsRenderExecutionOwner(execution, EXECUTION_OWNER_GAME))
        {
            dmLogError("Unable to create render context: initialization requires the game owner");
            return 0;
        }

        HRenderContext context = CreateRenderContext(graphics_context, params, execution, params.m_GraphicsService);
        InitializeRenderer(context, params);
        return context;
    }

    void InitializeRenderer(HRenderContext context, const RenderContextParams& params)
    {
        DM_MEMORY_SCOPE("Render");

        dmLogInfo("Render execution: %s", GetExecutionModeName(GetRenderExecutionMode(context->m_Execution)));
        dmGraphics::HContext graphics_context = context->m_GraphicsContext;

        InitializeGpuIndirect(context, params);
        context->m_Recording.m_ScriptContext = params.m_ScriptContext;
        InitializeRenderScriptContext(context->m_Recording.m_RenderScriptContext, graphics_context, params.m_ScriptContext,
                                      context->m_Recording.m_RenderScriptContext.m_CommandBufferSize);
        InitializeRenderScriptCameraContext(context, params.m_ScriptContext);
        context->m_Recording.m_ScriptWorld = dmScript::NewScriptWorld(context->m_Recording.m_ScriptContext);
        if (params.m_ShaderProgramDesc != 0 && params.m_ShaderProgramDescSize != 0)
        {
            DM_MEMORY_SCOPE("Debug");
            InitializeDebugRenderer(context, params.m_MaxDebugVertexCount, params.m_ShaderProgramDesc, params.m_ShaderProgramDescSize);
        }

        {
            DM_MEMORY_SCOPE("Text");
            InitializeTextContext(context, params.m_MaxCharacters, params.m_MaxBatches);
        }

        context->m_RendererInitialized = true;
    }

    // Chunked recreation of GPU resources after a graphics context restore (e.g. WebGL on HTML5).
    // Defined here (rather than near the driver below) so FinalizeRenderer can tear the state down.
    struct ResourceReloadState
    {
        dmScript::LuaCallbackInfo*  m_FinishCallback;
        dmScript::LuaCallbackInfo*  m_ProgressCallback; // may be 0
        dmResource::HFactory        m_Factory;
        dmResource::HReloadJob      m_Job;              // 0 until the first update: the GPU work doesn't begin in the call
    };

    static void CancelResourceReload(HRenderContext render_context)
    {
        ResourceReloadState* state = render_context->m_ResourceReload;
        if (state == 0x0)
        {
            return;
        }

        if (state->m_FinishCallback)
        {
            dmScript::DestroyCallback(state->m_FinishCallback);
        }

        if (state->m_ProgressCallback)
        {
            dmScript::DestroyCallback(state->m_ProgressCallback);
        }

        if (state->m_Job)
        {
            dmResource::DeleteReloadJob(state->m_Job);
        }

        delete state;
        render_context->m_ResourceReload = 0x0;
    }

    void SetCameraWindowSize(HRenderContext render_context, uint32_t width, uint32_t height)
    {
        if (width != 0 && height != 0)
        {
            render_context->m_LastWindowWidth = width;
            render_context->m_LastWindowHeight = height;
        }
    }

    bool IsRendererInitialized(HRenderContext render_context)
    {
        return render_context && render_context->m_RendererInitialized;
    }

    void FinalizeRenderer(HRenderContext render_context, dmScript::HContext script_context)
    {
        DrainGraphicsService(render_context);
        if (!render_context->m_RendererInitialized)
        {
            return;
        }

        CancelResourceReload(render_context);

        if (render_context->m_Recording.m_CallbackInfo != 0x0)
        {
            dmScript::DestroyCallback(render_context->m_Recording.m_CallbackInfo);
            render_context->m_Recording.m_CallbackInfo = 0x0;
        }

        FinalizeRenderScriptContext(render_context->m_Recording.m_RenderScriptContext, script_context);
        FinalizeRenderScriptCameraContext(render_context);
        dmScript::DeleteScriptWorld(render_context->m_Recording.m_ScriptWorld);
        FinalizeDebugRenderer(render_context);
        FinalizeGpuIndirect(render_context);
        FinalizeTextContext(render_context);
        render_context->m_Recording.m_ScriptContext = 0;
        render_context->m_RendererInitialized = false;
    }

    Result DeleteRenderContext(HRenderContext render_context, dmScript::HContext script_context)
    {
        if (render_context == 0x0)
        {
            return RESULT_INVALID_CONTEXT;
        }

        if (render_context->m_OwnsGraphicsService)
        {
            // FinalizeRenderer drains. Close admission before calling it so
            // completion callbacks cannot keep adding work during final deletion.
            StopGraphicsService(render_context->m_GraphicsService);
        }

        FinalizeRenderer(render_context, script_context);
        SetupContextEventCallback(0, 0);

        // Core state exists even if startup stopped before InitializeRenderer.
        FinalizeLightData(render_context);
        for (uint32_t i = 0; i < render_context->m_RenderItemDispatches.Size(); ++i)
        {
            delete render_context->m_RenderItemDispatches[i];
        }

        dmMessage::DeleteSocket(render_context->m_Socket);
        if (render_context->m_OwnsGraphicsService)
        {
            DeleteGraphicsService(render_context->m_GraphicsService);
        }
        else if (!render_context->m_GraphicsService)
        {
            DeleteRenderExecution(render_context->m_Execution);
        }

        delete render_context;

        return RESULT_OK;
    }

    HRenderExecution GetRenderExecution(HRenderContext render_context)
    {
        return render_context->m_Execution;
    }

    HGraphicsService GetGraphicsService(HRenderContext render_context)
    {
        return render_context->m_GraphicsService;
    }

    bool CanExecuteGraphics(HRenderContext context)
    {
        // Window events can occur between engine steps. Paused rendering
        // is not suspension: independent resource requests still need to progress.
        return !dmAtomicLoadAcquire32(&context->m_IsContextLost) &&
               (context->m_RunWhileIconified || !dmGraphics::GetWindowStateParam(context->m_GraphicsContext, WINDOW_STATE_ICONIFIED));
    }

    void UpdateGraphicsService(HRenderContext context)
    {
        if (!context->m_GraphicsService || !IsRenderExecutionOwner(context->m_Execution, EXECUTION_OWNER_GAME))
        {
            return; // Completion callbacks belong to the game owner.
        }

        if (GetRenderExecutionMode(context->m_Execution) == EXECUTION_MODE_INLINE && CanExecuteGraphics(context))
        {
            PumpGraphicsService(context->m_GraphicsService, GRAPHICS_SERVICE_REQUEST_CAPACITY);
        }

        DispatchGraphicsCompletions(context->m_GraphicsService);
    }

    void DrainGraphicsService(HRenderContext context)
    {
        if (!context || !context->m_OwnsGraphicsService)
        {
            return;
        }

        // Owned production services are still inline. A future native/browser executor
        // must keep running through resource cleanup and join/quiesce before deletion.
        HGraphicsService service = context->m_GraphicsService;
        GraphicsServiceStatus status = GetGraphicsServiceStatus(service);
        while (status.m_Accepted != status.m_Completed)
        {
            // A completion callback can change window/context availability.
            if (CanExecuteGraphics(context))
            {
                PumpGraphicsService(service, GRAPHICS_SERVICE_REQUEST_CAPACITY);
            }
            else
            {
                CancelGraphicsService(service, GRAPHICS_SERVICE_TASK_CANCELLED);
            }

            DispatchGraphicsCompletions(service);
            status = GetGraphicsServiceStatus(service);
        }
    }

    dmScript::HContext GetScriptContext(HRenderContext render_context)
    {
        return render_context->m_Recording.m_ScriptContext;
    }

    void RenderListBegin(HRenderContext render_context)
    {
        // Shared setup: legacy inline callers reset the list before component
        // submission; captured-frame consumers reset it on the render owner.
        ++render_context->m_GpuCullingContext.m_Frame;
        render_context->m_GpuCullingContext.m_DrawCursor = 0;
        render_context->m_GpuCullingContext.m_BatchCursor = 0;
        render_context->m_GpuCullingContext.m_DrawCache = 0;
        render_context->m_RenderList.SetSize(render_context->m_PersistentRenderItems.Size());
        render_context->m_TransientRenderList.SetSize(0);
        render_context->m_TransientRenderListIndices.SetSize(0);
        render_context->m_TransientRenderListDirty = false;
        for (uint32_t i = 0; i < render_context->m_SubmittedRenderItemDispatches.Size(); ++i)
        {
            RenderItemDispatch* dispatch = render_context->m_RenderItemDispatches[render_context->m_SubmittedRenderItemDispatches[i]];
            if (dispatch)
            {
                dispatch->m_FrameDispatch = RENDERLIST_INVALID_DISPATCH;
            }
        }

        render_context->m_SubmittedRenderItemDispatches.SetSize(0);
        render_context->m_RenderListDispatch.SetSize(0);
        // Drop frame/view results, retaining capacity and persistent item caches.
        render_context->m_RenderListScratch.m_SortValues.SetSize(0);
        render_context->m_RenderListScratch.m_SortBuffer.SetSize(0);
        render_context->m_RenderListScratch.m_SortedRanges.SetSize(0);
        render_context->m_RenderListScratch.m_Spans.SetSize(0);
        render_context->m_RenderListScratch.m_Ranges.SetSize(0);
    }

    // Legacy entry API: allocate frame-local entries instead of persistent render items.
    // RenderListSubmit sends them through the same culling and drawing code as persistent items.
    //
    // NOTE: Pointer might go invalid after a consecutive call to RenderListAlloc if reallocation
    //       of backing buffer happens.
    RenderListEntry* RenderListAlloc(HRenderContext render_context, uint32_t entries)
    {
        dmLogOnceWarning("RenderListAlloc() is deprecated. Use NewRenderItem() and the render item setters.");
        dmArray<RenderListEntry>& render_list = render_context->m_TransientRenderList;

        if (render_list.Remaining() < entries)
        {
            const uint32_t needed = entries - render_list.Remaining();
            render_list.OffsetCapacity(dmMath::Max<uint32_t>(256, needed));
        }

        uint32_t size = render_list.Size();
        render_list.SetSize(size + entries);

        // If we push new items after the last frustum culling, we need to reevaluate them.
        RenderListEntry* start = render_list.Begin() + size;
        if (entries)
        {
            memset(start, 0, entries * sizeof(RenderListEntry));
        }

        return start;
    }

    // Legacy entry API: submit a range allocated by RenderListAlloc.
    // Both pointers must come from the same allocation, with no intervening allocation call.
    void RenderListSubmit(HRenderContext render_context, RenderListEntry* begin, RenderListEntry* end)
    {
        dmLogOnceWarning("RenderListSubmit() is deprecated. Use Enable() and SubmitRenderListDispatch().");
        // Insert the used up indices into the sort buffer.
        dmArray<RenderListEntry>& render_list = render_context->m_TransientRenderList;
        assert(end <= render_list.End());

        // If we didn't use all entries, let's put them back into the list
        if (end < render_list.End())
        {
            uint32_t list_size = end - render_list.Begin();
            render_list.SetSize(list_size);
        }

        if (end == begin)
        {
            return;
        }

        // Transform pointers back to indices.
        RenderListEntry*   base = render_list.Begin();
        dmArray<uint32_t>& transient_indices = render_context->m_TransientRenderListIndices;
        if (transient_indices.Remaining() < (uint32_t)(end - begin))
        {
            transient_indices.SetCapacity(render_list.Capacity());
        }

        uint32_t* insert = transient_indices.End();

        for (RenderListEntry* i = begin; i != end; i++)
        {
            *insert++ = i - base;
        }

        transient_indices.SetSize(transient_indices.Size() + (end - begin));
        render_context->m_TransientRenderListDirty = true;

        // invalidate the ranges if this is a call to the debug rendering (happening in the middle of the frame)
        render_context->m_RenderListScratch.m_Ranges.SetSize(0);
    }

    struct RenderListSorter
    {
        bool operator()(uint32_t a, uint32_t b) const
        {
            const RenderListSortValue& u = values[a];
            const RenderListSortValue& v = values[b];
            return u.m_SortKey < v.m_SortKey;
        }

        RenderListSortValue* values;
    };

    void RenderListEnd(HRenderContext render_context)
    {
        // Unflushed leftovers are assumed to be the debug rendering
        // and we give them render orders statically here
        FlushTexts(render_context, RENDER_ORDER_AFTER_WORLD, true);
    }

    void SetSystemFontMap(HRenderContext render_context, HFontMap font_map)
    {
        render_context->m_SystemFontMap = font_map;
    }

    dmGraphics::HContext GetGraphicsContext(HRenderContext render_context)
    {
        return render_context->m_GraphicsContext;
    }

    const Matrix4& GetViewProjectionMatrix(HRenderContext render_context)
    {
        return render_context->m_ViewProj;
    }

    const Matrix4& GetViewMatrix(HRenderContext render_context)
    {
        return render_context->m_View;
    }

    HMaterial GetContextMaterial(HRenderContext render_context)
    {
        return render_context->m_Material;
    }

    dmVMath::Matrix4 GetNormalMatrix(HRenderContext render_context, const dmVMath::Matrix4& world_matrix)
    {
        // normalT = transp(inv(view * world))
        Matrix4 normalT = render_context->m_View * world_matrix;
        // The world transform might include non-uniform scaling, which breaks the orthogonality of the combined model-view transform
        // It is always affine however
        normalT = affineInverse(normalT);
        normalT = transpose(normalT);
        return normalT;
    }

    void SetViewMatrix(HRenderContext render_context, const Matrix4& view)
    {
        UpdateRenderContextMatrices(render_context, view, render_context->m_Projection);
    }

    void SetProjectionMatrix(HRenderContext render_context, const Matrix4& projection)
    {
        UpdateRenderContextMatrices(render_context, render_context->m_View, projection);
    }

    void BeginFrame(HRenderContext render_context, float time, float dt)
    {
        // Legacy inline path: prepare execution before components submit lights/items.
        // Captured-frame callers use BeginRenderFrameRecording alone; execution setup
        // happens later in BeginRenderFrameConsumption on the render owner.
        BeginRenderFrameRecording(render_context, time, dt);
        BeginRenderFrameExecution(render_context, time, dt);
    }

    void BeginRenderFrameExecution(HRenderContext render_context, float time, float dt)
    {
        render_context->m_Time = time;
        render_context->m_Dt = dt;

        // A frame may contain several render lists, so reset light submissions at
        // the frame boundary and preserve them across all lists in the frame.
        if (!render_context->m_LightBufferSubmitted.Empty())
        {
            memset(render_context->m_LightBufferSubmitted.Begin(), 0, render_context->m_LightBufferSubmitted.Size());
        }

        InvalidateLightBuffer(render_context);
    }

    Result AddToRender(HRenderContext context, RenderObject* ro)
    {
        if (context == 0x0)
        {
            return RESULT_INVALID_CONTEXT;
        }

        if (context->m_RenderObjects.Full())
        {
            if (!context->m_OutOfResources)
            {
                dmLogWarning("Max number of draw calls reached (%u), some objects will not be rendered. Increase the capacity with graphics.max_draw_calls", context->m_RenderObjects.Capacity());
                context->m_OutOfResources = 1;
            }

            return RESULT_OUT_OF_RESOURCES;
        }

        context->m_RenderObjects.Push(ro);

        return RESULT_OK;
    }

    static void ResetRenderObjects(HRenderContext context)
    {
        context->m_RenderObjects.SetSize(0);
        context->m_GpuCullingContext.m_RenderBatches.SetSize(0);
    }

    Result ClearRenderObjects(HRenderContext context)
    {
        ResetRenderObjects(context);
        // Keep the outputs used by this frame's views. Release trailing
        // batches when a camera or a render pass is removed.
        TrimGpuRenderBatches(context, context->m_GpuCullingContext.m_BatchCursor);
        context->m_GpuCullingContext.m_BatchCursor = 0;
        ClearDebugRenderObjects(context);

        // Should probably be moved and/or refactored, see case 2261
        // (Cannot reset the text buffer until all render objects are dispatched)
        // Also see FontRenderListDispatch in font_renderer.cpp
        context->m_TextContext.m_Frame += 1;
        context->m_TextContext.m_TextBuffer.SetSize(0);
        ClearTextEntries(context);

        return RESULT_OK;
    }

    // This function will compare the values in ps_orig and ps_now and reset the render state that is different between them
    // It is expected that the first parameter is the "default" state, i.e the values from that pipeline will be used
    static void ResetRenderStateIfChanged(dmGraphics::HContext graphics_context, dmGraphics::PipelineState ps_orig, dmGraphics::PipelineState ps_now)
    {
        #define HAS_CHANGED(name) (ps_now.name != ps_orig.name)

        if (HAS_CHANGED(m_BlendSrcFactor) || HAS_CHANGED(m_BlendDstFactor) ||
            HAS_CHANGED(m_BlendSrcFactorAlpha) || HAS_CHANGED(m_BlendDstFactorAlpha))
        {
            dmGraphics::SetBlendFuncSeparate(graphics_context,
                                             (dmGraphics::BlendFactor) ps_orig.m_BlendSrcFactor,
                                             (dmGraphics::BlendFactor) ps_orig.m_BlendDstFactor,
                                             (dmGraphics::BlendFactor) ps_orig.m_BlendSrcFactorAlpha,
                                             (dmGraphics::BlendFactor) ps_orig.m_BlendDstFactorAlpha);
        }

        if (HAS_CHANGED(m_BlendEquationColor) || HAS_CHANGED(m_BlendEquationAlpha))
        {
            dmGraphics::SetBlendEquationSeparate(graphics_context,
                                                 (dmGraphics::BlendEquation) ps_orig.m_BlendEquationColor,
                                                 (dmGraphics::BlendEquation) ps_orig.m_BlendEquationAlpha);
        }

        if (HAS_CHANGED(m_FaceWinding))
        {
            dmGraphics::SetFaceWinding(graphics_context, (dmGraphics::FaceWinding) ps_orig.m_FaceWinding);
        }

        if (HAS_CHANGED(m_StencilWriteMask))
        {
            dmGraphics::SetStencilMask(graphics_context, ps_orig.m_StencilWriteMask);
        }

        if (HAS_CHANGED(m_WriteColorMask))
        {
            dmGraphics::SetColorMask(graphics_context,
                                     ps_orig.m_WriteColorMask & (1 << 3),
                                     ps_orig.m_WriteColorMask & (1 << 2),
                                     ps_orig.m_WriteColorMask & (1 << 1),
                                     ps_orig.m_WriteColorMask & (1 << 0));
        }

        if (HAS_CHANGED(m_StencilFrontTestFunc) || HAS_CHANGED(m_StencilReference) || HAS_CHANGED(m_StencilCompareMask))
        {
            dmGraphics::SetStencilFuncSeparate(graphics_context, dmGraphics::FACE_TYPE_FRONT,
                                               (dmGraphics::CompareFunc) ps_orig.m_StencilFrontTestFunc, ps_orig.m_StencilReference, ps_orig.m_StencilCompareMask);
        }

        if (HAS_CHANGED(m_StencilBackTestFunc) || HAS_CHANGED(m_StencilReference) || HAS_CHANGED(m_StencilCompareMask))
        {
            dmGraphics::SetStencilFuncSeparate(graphics_context, dmGraphics::FACE_TYPE_BACK,
                                               (dmGraphics::CompareFunc) ps_orig.m_StencilBackTestFunc, ps_orig.m_StencilReference, ps_orig.m_StencilCompareMask);
        }

        if (HAS_CHANGED(m_StencilFrontOpFail) || HAS_CHANGED(m_StencilFrontOpDepthFail) || HAS_CHANGED(m_StencilFrontOpPass))
        {
            dmGraphics::SetStencilOpSeparate(graphics_context, dmGraphics::FACE_TYPE_FRONT,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilFrontOpFail,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilFrontOpDepthFail,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilFrontOpPass);
        }

        if (HAS_CHANGED(m_StencilBackOpFail) || HAS_CHANGED(m_StencilBackOpDepthFail) || HAS_CHANGED(m_StencilBackOpPass))
        {
            dmGraphics::SetStencilOpSeparate(graphics_context, dmGraphics::FACE_TYPE_BACK,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilBackOpFail,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilBackOpDepthFail,
                                             (dmGraphics::StencilOp) ps_orig.m_StencilBackOpPass);
        }

        #undef HAS_CHANGED
    }

    static void ApplyRenderState(HRenderContext render_context, dmGraphics::HContext graphics_context, dmGraphics::PipelineState ps_default, const RenderObject* ro)
    {
        dmGraphics::PipelineState ps_now = ps_default;

        if (ro->m_SetBlendFactors)
        {
            ps_now.m_BlendSrcFactor      = ro->m_SourceBlendFactor;
            ps_now.m_BlendDstFactor      = ro->m_DestinationBlendFactor;
            ps_now.m_BlendSrcFactorAlpha = ro->m_SourceBlendFactor;
            ps_now.m_BlendDstFactorAlpha = ro->m_DestinationBlendFactor;
        }

        if (ro->m_SetFaceWinding)
        {
            ps_now.m_FaceWinding = ro->m_FaceWinding;
        }

        if (ro->m_SetStencilTest)
        {
            const StencilTestParams& stp = ro->m_StencilTestParams;
            if (stp.m_ClearBuffer)
            {
                // Note: We don't need to save any of these values in the pipeline
                if (render_context->m_StencilBufferCleared)
                {
                    // render.clear command will set context m_StencilBufferCleared to 1 if stencil clear flag is set.
                    // We skip clear and reset context m_StencilBufferCleared to 0, indicating that the stencil is no longer cleared.
                    // Concecutive calls with m_ClearBuffer option will result in a clear until render.clear is called with stencil clear flag set.
                    render_context->m_StencilBufferCleared = 0;
                }
                else
                {
                    dmGraphics::SetStencilMask(graphics_context, 0xff);
                    dmGraphics::Clear(graphics_context, dmGraphics::BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1.0f, 0);
                }
            }

            ps_now.m_WriteColorMask          = stp.m_ColorBufferMask;
            ps_now.m_StencilWriteMask        = stp.m_BufferMask;
            ps_now.m_StencilReference        = stp.m_Ref;
            ps_now.m_StencilCompareMask      = stp.m_RefMask;
            ps_now.m_StencilFrontTestFunc    = stp.m_Front.m_Func;
            ps_now.m_StencilFrontOpFail      = stp.m_Front.m_OpSFail;
            ps_now.m_StencilFrontOpDepthFail = stp.m_Front.m_OpDPFail;
            ps_now.m_StencilFrontOpPass      = stp.m_Front.m_OpDPPass;

            if (stp.m_SeparateFaceStates)
            {
                ps_now.m_StencilBackTestFunc    = stp.m_Back.m_Func;
                ps_now.m_StencilBackOpFail      = stp.m_Back.m_OpSFail;
                ps_now.m_StencilBackOpDepthFail = stp.m_Back.m_OpDPFail;
                ps_now.m_StencilBackOpPass      = stp.m_Back.m_OpDPPass;
            }
            else
            {
                ps_now.m_StencilBackTestFunc    = stp.m_Front.m_Func;
                ps_now.m_StencilBackOpFail      = stp.m_Front.m_OpSFail;
                ps_now.m_StencilBackOpDepthFail = stp.m_Front.m_OpDPFail;
                ps_now.m_StencilBackOpPass      = stp.m_Front.m_OpDPPass;
            }
        }

        ResetRenderStateIfChanged(graphics_context, ps_now, ps_default);
    }

    // For unit testing only
    bool FindTagListRange(RenderListRange* ranges, uint32_t num_ranges, uint32_t tag_list_key, RenderListRange& range)
    {
        for ( uint32_t i = 0; i < num_ranges; ++i)
        {
            if (ranges[i].m_TagListKey == tag_list_key)
            {
                range = ranges[i];
                return true;
            }
        }

        return false;
    }

    // Compute new sort values for everything that matches tag_mask
    static void MakeSortBuffer(HRenderContext context, uint32_t tag_count, dmhash_t* tags, SortOrder sort_order, bool (& dispatch_used)[RENDERLIST_MAX_DISPATCHES])
    {
        DM_PROFILE("MakeSortBuffer");

        const uint32_t required_capacity = context->m_RenderList.Capacity();
        // SetCapacity does early out if they are the same, so just call anyway.
        context->m_RenderListScratch.m_SortBuffer.SetCapacity(required_capacity);
        context->m_RenderListScratch.m_SortBuffer.SetSize(0);
        context->m_RenderListScratch.m_SortValues.SetCapacity(required_capacity);
        context->m_RenderListScratch.m_SortValues.SetSize(context->m_RenderList.Size());

        RenderListSortValue* sort_values = context->m_RenderListScratch.m_SortValues.Begin();
        RenderListEntry* entries = context->m_RenderList.Begin();

        const Matrix4& transform = context->m_ViewProj;

        float minZW = FLT_MAX;
        float maxZW = -FLT_MAX;

        RenderListRange* ranges = context->m_RenderListScratch.m_Ranges.Begin();
        uint32_t num_ranges = context->m_RenderListScratch.m_Ranges.Size();
        uint32_t num_persistent = context->m_PersistentRenderItems.Size();
        for ( uint32_t r = 0; r < num_ranges; ++r)
        {
            RenderListRange& range = ranges[r];

            MaterialTagList taglist;
            dmRender::GetMaterialTagList(context, range.m_TagListKey, &taglist);

            range.m_Skip = 0;
            if (tag_count > 0 && !dmRender::MatchMaterialTags(taglist.m_Count, taglist.m_Tags, tag_count, tags))
            {
                range.m_Skip = 1;
                continue;
            }

            // Write z values...
            int num_visibility_skipped = 0;
            for (uint32_t s = range.m_SpanStart; s < range.m_SpanStart + range.m_SpanCount; ++s)
            {
                const RenderListSpan&     span = context->m_RenderListScratch.m_Spans[s];
                const RenderItemDispatch* registration = span.m_Dispatch != 0 ? context->m_RenderItemDispatches[span.m_Dispatch] : 0;
                uint32_t                  index_offset = registration ? 0 : num_persistent;
                for (uint32_t i = 0; i < span.m_Count; ++i)
                {
                    uint32_t         idx = span.m_Indices[i] + index_offset;
                    RenderListEntry* entry = &entries[idx];
                    if (registration)
                    {
                        entry->m_Dispatch = registration->m_FrameDispatch;
                    }

                    if (entry->m_Visibility == dmRender::VISIBILITY_NONE ||
                        entry->m_Dispatch == RENDERLIST_INVALID_DISPATCH)
                    {
                        num_visibility_skipped++;
                        continue;
                    }

                    RenderOrder major_order = (RenderOrder)entry->m_MajorOrder;
                    sort_values[idx].m_MajorOrder = major_order;

                    if (major_order != RENDER_ORDER_WORLD)
                    {
                        continue; // Could perhaps break here, if we also sorted on the major order (cost more when I tested it /MAWE)
                    }

                    const Vector4 res = transform * entry->m_WorldPosition;
                    const float zw = res.getZ() / res.getW();
                    sort_values[idx].m_ZW = zw;
                    if (zw < minZW)
                    {
                        minZW = zw;
                    }

                    if (zw > maxZW)
                    {
                        maxZW = zw;
                    }
                }
            }

            if (num_visibility_skipped == range.m_Count)
            {
                range.m_Skip = 1;
            }
        }

        // ... and compute range
        float rc = 0;
        if (maxZW > minZW)
        {
            rc = 1.0f / (maxZW - minZW);
        }

        const uint32_t ORDER_SCALE_MASK = 0xfffff0;
        const uint32_t ORDER_BASE_FRONT = 0x000008;
        const uint32_t ftb  = (sort_order == SORT_FRONT_TO_BACK);
        const float    base = (float)(ORDER_BASE_FRONT + ((uint32_t) !ftb) * ORDER_SCALE_MASK);
        const float    sign = ftb * 2.0f - 1.0f;
        const float    order_multiplier = sign * ORDER_SCALE_MASK * rc;

        for ( uint32_t i = 0; i < num_ranges; ++i)
        {
            const RenderListRange& range = ranges[i];
            if (range.m_Skip)
            {
                continue;
            }

            for (uint32_t s = range.m_SpanStart; s < range.m_SpanStart + range.m_SpanCount; ++s)
            {
                const RenderListSpan& span = context->m_RenderListScratch.m_Spans[s];
                uint32_t              index_offset = span.m_Dispatch != 0 ? 0 : num_persistent;
                for (uint32_t i = 0; i < span.m_Count; ++i)
                {
                    uint32_t         idx = span.m_Indices[i] + index_offset;
                    RenderListEntry* entry = &entries[idx];

                    if (entry->m_Visibility == dmRender::VISIBILITY_NONE ||
                        entry->m_Dispatch == RENDERLIST_INVALID_DISPATCH)
                    {
                        continue;
                    }

                    if (sort_values[idx].m_MajorOrder == RENDER_ORDER_WORLD)
                    {
                        const float z = sort_values[idx].m_ZW;
                        sort_values[idx].m_Order = (uint32_t)(base + order_multiplier * (z - minZW));
                    }
                    else
                    {
                        // use the integer value provided.
                        sort_values[idx].m_Order = entry->m_Order;
                    }

                    sort_values[idx].m_MinorOrder = entry->m_MinorOrder;
                    sort_values[idx].m_BatchKey = entry->m_BatchKey & 0x00ffffff;
                    sort_values[idx].m_Dispatch = entry->m_Dispatch;
                    context->m_RenderListScratch.m_SortBuffer.Push(idx);
                    dispatch_used[entry->m_Dispatch] = true;
                }
            }
        }
    }

    static void PushRenderListRange(dmArray<RenderListRange>& ranges, const RenderListRange& range)
    {
        if (ranges.Full())
        {
            ranges.OffsetCapacity(16);
        }

        ranges.Push(range);
    }

    void FindRenderListRanges(uint32_t* first, size_t offset, size_t size, RenderListEntry* entries, FindRangeComparator& comp, void* ctx, RangeCallback callback)
    {
        if (size == 0)
        {
            return;
        }

        size_t half = size >> 1;
        uint32_t* low = first + offset;
        uint32_t* high = low + size;
        uint32_t* middle = low + half;
        uint32_t val = entries[*middle].m_TagListKey;

        low = std::lower_bound(low, middle, *middle, comp);
        high = std::upper_bound(middle, high, *middle, comp);

        callback(ctx, val, low - first, high - low);

        uint32_t* rangefirst = first + offset;
        FindRenderListRanges(first, offset, low - rangefirst, entries, comp, ctx, callback);
        FindRenderListRanges(first, high - first, size - (high - rangefirst), entries, comp, ctx, callback);
    }

    template <typename T, typename Compare>
    static void StableSortRenderListIndices(T* indices, uint32_t count, const Compare& compare)
    {
        // Already sorted lists need neither stable_sort's scratch allocation nor data movement.
        for (uint32_t i = 1; i < count; ++i)
        {
            if (compare(indices[i], indices[i - 1]))
            {
                std::stable_sort(indices, indices + count, compare);
                return;
            }
        }
    }

    struct RenderListUserDataSorter
    {
        bool operator()(uint32_t a, uint32_t b) const
        {
            return m_Entries[a].m_UserData < m_Entries[b].m_UserData;
        }

        const RenderListEntry* m_Entries;
    };

    void SortRenderListBatchByUserData(const RenderListDispatchParams& params)
    {
        RenderListUserDataSorter sort;
        sort.m_Entries = params.m_Buf;
        const RenderListSortValue* values = params.m_Context->m_RenderListScratch.m_SortValues.Begin();
        uint32_t* begin = params.m_Begin;
        while (begin != params.m_End)
        {
            uint32_t* end = begin + 1;
            while (end != params.m_End && values[*begin].m_SortKey == values[*end].m_SortKey)
            {
                ++end;
            }

            StableSortRenderListIndices(begin, end - begin, sort);
            begin = end;
        }
    }

    static void CollectMergedRenderListRanges(const RenderListRange* ranges, uint32_t offset, uint32_t count, dmArray<RenderListRange>& result)
    {
        if (count == 0)
        {
            return;
        }

        // Preserve FindRenderListRanges' midpoint-first traversal, including
        // stable draw order when different tag lists produce equal sort keys.
        const RenderListRange& last = ranges[offset + count - 1];
        uint32_t               midpoint = ranges[offset].m_Start + (last.m_Start + last.m_Count - ranges[offset].m_Start) / 2;
        uint32_t               low = offset;
        uint32_t               high = offset + count;
        while (low < high)
        {
            uint32_t middle = low + (high - low) / 2;
            if (ranges[middle].m_Start + ranges[middle].m_Count <= midpoint)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }

        PushRenderListRange(result, ranges[low]);
        CollectMergedRenderListRanges(ranges, offset, low - offset, result);
        CollectMergedRenderListRanges(ranges, low + 1, offset + count - low - 1, result);
    }

    // User data can restore the component's logical order after a slot is reused.
    // The slot breaks ties and is the only ordering key for ordinary dispatches.
    static bool RenderItemBefore(const RenderListEntry* entries, uint32_t a, uint32_t b, bool order_by_user_data)
    {
        if (entries[a].m_TagListKey != entries[b].m_TagListKey)
        {
            return entries[a].m_TagListKey < entries[b].m_TagListKey;
        }

        if (order_by_user_data && entries[a].m_UserData != entries[b].m_UserData)
        {
            return entries[a].m_UserData < entries[b].m_UserData;
        }

        return a < b;
    }

    // Only used when rebuilding the persistent cache. Merge out-of-order runs
    // using the draw buffer as scratch before any pass needs it.
    static void SortRenderItemIndices(const RenderListEntry* entries, uint32_t* indices, uint32_t count, bool order_by_user_data, uint32_t* scratch)
    {
        uint32_t i = 1;
        while (i < count && !RenderItemBefore(entries, indices[i], indices[i - 1], order_by_user_data))
        {
            ++i;
        }

        if (i >= count)
        {
            return;
        }

        uint32_t middle = count / 2;
        SortRenderItemIndices(entries, indices, middle, order_by_user_data, scratch);
        SortRenderItemIndices(entries, indices + middle, count - middle, order_by_user_data, scratch);

        // Only the left half needs a copy. Once it is exhausted the remaining
        // indices in the right half are already in their final positions.
        memcpy(scratch, indices, middle * sizeof(uint32_t));
        uint32_t left = 0;
        uint32_t right = middle;
        for (uint32_t out = 0; left < middle; ++out)
        {
            if (right < count && RenderItemBefore(entries, indices[right], scratch[left], order_by_user_data))
            {
                indices[out] = indices[right++];
            }
            else
            {
                indices[out] = scratch[left++];
            }
        }
    }

    // Search within a single tag group. Passing no entries selects slot order.
    static uint32_t LowerBoundRenderItem(const uint32_t* indices, const RenderItemRange& range, uint32_t index, const RenderListEntry* entries)
    {
        uint32_t low = range.m_Start;
        uint32_t high = low + range.m_Count;
        while (low < high)
        {
            uint32_t middle = low + (high - low) / 2;
            if (entries ? RenderItemBefore(entries, indices[middle], index, true) : indices[middle] < index)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }

        return low;
    }

    struct RenderListSpanSorter
    {
        bool operator()(const RenderListSpan& a, const RenderListSpan& b) const
        {
            return a.m_TagListKey < b.m_TagListKey;
        }

    };

    static uint32_t LowerBoundRenderItemRange(const dmArray<RenderItemRange>& ranges, uint32_t key)
    {
        uint32_t low = 0;
        uint32_t high = ranges.Size();
        while (low < high)
        {
            uint32_t middle = low + (high - low) / 2;
            if (ranges[middle].m_TagListKey < key)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }

        return low;
    }

    // Patch a small set of edits into the cached tag groups in submission order.
    static void ApplyRenderItemCacheChanges(HRenderContext context, HRenderItemDispatch handle, RenderItemDispatch& dispatch)
    {
        dmArray<uint32_t>&        indices = dispatch.m_SortIndices;
        dmArray<RenderItemRange>& ranges = dispatch.m_Ranges;
        bool                      insert[MAX_RENDER_ITEM_CACHE_CHANGES];

        // Remove stale entries using their old tag key. The live item may already
        // have different tags, be disabled, or have had its slot reused by another dispatch.
        for (uint32_t i = 0; i < dispatch.m_NumChanges; ++i)
        {
            const RenderItemCacheChange& change = dispatch.m_Changes[i];
            const PersistentRenderItem&  item = context->m_PersistentRenderItems[change.m_Index];
            bool                         enabled = item.m_Alive && item.m_Enabled && item.m_Dispatch == handle;
            insert[i] = enabled;

            uint32_t r = LowerBoundRenderItemRange(ranges, change.m_TagListKey);
            if (r == ranges.Size() || ranges[r].m_TagListKey != change.m_TagListKey)
            {
                continue;
            }

            RenderItemRange& range = ranges[r];
            uint32_t         end = range.m_Start + range.m_Count;
            uint32_t         position = range.m_Start;
            if (dispatch.m_OrderByUserData)
            {
                // Several items may already have new order keys. Locate each old
                // entry by its stable slot until all changed items are removed.
                while (position < end && indices[position] != change.m_Index)
                {
                    ++position;
                }
            }
            else
            {
                position = LowerBoundRenderItem(indices.Begin(), range, change.m_Index, 0);
            }

            if (position == end || indices[position] != change.m_Index)
            {
                continue;
            }

            if (!dispatch.m_OrderByUserData && enabled && context->m_RenderList[change.m_Index].m_TagListKey == change.m_TagListKey)
            {
                insert[i] = false; // Repeated edits left the cached membership unchanged.
                continue;
            }

            // Close the hole in the index array and move the following group offsets
            // back by one. Remove the tag group itself if it no longer contains items.
            memmove(indices.Begin() + position, indices.Begin() + position + 1, (indices.Size() - position - 1) * sizeof(uint32_t));
            indices.SetSize(indices.Size() - 1);
            --range.m_Count;
            for (uint32_t next = r + 1; next < ranges.Size(); ++next)
            {
                --ranges[next].m_Start;
            }

            if (range.m_Count == 0)
            {
                memmove(ranges.Begin() + r, ranges.Begin() + r + 1, (ranges.Size() - r - 1) * sizeof(RenderItemRange));
                ranges.SetSize(ranges.Size() - 1);
            }
        }

        // Insert only after all removals. This keeps the required index capacity
        // bounded by the current enabled-item count, including when slots change owners.
        if (indices.Capacity() < dispatch.m_EnabledItems.Size())
        {
            indices.SetCapacity(dispatch.m_EnabledItems.Capacity());
        }

        for (uint32_t i = 0; i < dispatch.m_NumChanges; ++i)
        {
            if (!insert[i])
            {
                continue;
            }

            uint32_t index = dispatch.m_Changes[i].m_Index;
            uint32_t key = context->m_RenderList[index].m_TagListKey;
            uint32_t r = LowerBoundRenderItemRange(ranges, key);

            // Create a group at the sorted tag position if this key is new to the cache.
            if (r == ranges.Size() || ranges[r].m_TagListKey != key)
            {
                uint32_t start = r == ranges.Size() ? indices.Size() : ranges[r].m_Start;
                if (ranges.Full())
                {
                    ranges.OffsetCapacity(8);
                }

                ranges.SetSize(ranges.Size() + 1);
                memmove(ranges.Begin() + r + 1, ranges.Begin() + r, (ranges.Size() - r - 1) * sizeof(RenderItemRange));
                RenderItemRange range = { key, start, 0 };
                ranges[r] = range;
            }

            // All remaining entries now have valid sort keys, so we can use
            // binary search even when several items exchanged positions.
            RenderItemRange& range = ranges[r];
            uint32_t         position = LowerBoundRenderItem(indices.Begin(), range, index, dispatch.m_OrderByUserData ? context->m_RenderList.Begin() : 0);

            indices.SetSize(indices.Size() + 1);
            memmove(indices.Begin() + position + 1, indices.Begin() + position, (indices.Size() - position - 1) * sizeof(uint32_t));
            indices[position] = index;
            ++range.m_Count;
            for (uint32_t next = r + 1; next < ranges.Size(); ++next)
            {
                ++ranges[next].m_Start;
            }
        }

        dispatch.m_NumChanges = 0;
    }

    // Group this frame's items by material tags. This is separate from the final
    // depth and batch ordering performed for each draw pass.
    static void SortRenderList(HRenderContext context)
    {
        DM_PROFILE("SortRenderList");

        dmArray<RenderListSpan>& spans = context->m_RenderListScratch.m_Spans;
        spans.SetSize(0);

        // Reuse each submitted dispatch's cached groups. Dispatches not submitted
        // this frame are skipped, even if they still own persistent items.
        for (uint32_t d = 0; d < context->m_SubmittedRenderItemDispatches.Size(); ++d)
        {
            HRenderItemDispatch handle = context->m_SubmittedRenderItemDispatches[d];
            RenderItemDispatch& dispatch = *context->m_RenderItemDispatches[handle];
            dmArray<uint32_t>&  indices = dispatch.m_SortIndices;

            if (dispatch.m_RebuildCache)
            {
                // Rebuild for a new cache or when too many edits accumulated to patch it.
                indices.SetSize(0);
                if (indices.Capacity() < dispatch.m_EnabledItems.Size())
                {
                    indices.SetCapacity(dispatch.m_EnabledItems.Capacity());
                }

                indices.PushArray(dispatch.m_EnabledItems.Begin(), dispatch.m_EnabledItems.Size());

                // Cache submission order once. SORT_NONE uses it directly and
                // stable depth sorting preserves it for equal keys in every pass.
                dmArray<uint32_t>& scratch = context->m_RenderListScratch.m_SortBuffer;
                if (scratch.Capacity() < indices.Size() / 2)
                {
                    scratch.SetCapacity(context->m_RenderList.Capacity());
                }

                SortRenderItemIndices(context->m_RenderList.Begin(), indices.Begin(), indices.Size(), dispatch.m_OrderByUserData, scratch.Begin());

                // Consecutive entries with the same tag key become one cached group.
                dispatch.m_Ranges.SetSize(0);
                for (uint32_t start = 0; start < indices.Size();)
                {
                    uint32_t end = start + 1;
                    uint32_t key = context->m_RenderList[indices[start]].m_TagListKey;
                    while (end < indices.Size() && context->m_RenderList[indices[end]].m_TagListKey == key)
                    {
                        ++end;
                    }

                    RenderItemRange range = { key, start, end - start };
                    if (dispatch.m_Ranges.Full())
                    {
                        dispatch.m_Ranges.OffsetCapacity(8);
                    }

                    dispatch.m_Ranges.Push(range);
                    start = end;
                }

                dispatch.m_RebuildCache = false;
            }
            else if (dispatch.m_NumChanges)
            {
                ApplyRenderItemCacheChanges(context, handle, dispatch);
            }

            // A frame span points into a cached group; the item indices stay in
            // the dispatch's array rather than being copied into a combined array.
            for (uint32_t r = 0; r < dispatch.m_Ranges.Size(); ++r)
            {
                const RenderItemRange& range = dispatch.m_Ranges[r];
                RenderListSpan         span = { indices.Begin() + range.m_Start, range.m_Count, range.m_TagListKey, handle };
                if (spans.Full())
                {
                    spans.OffsetCapacity(16);
                }

                spans.Push(span);
            }
        }

        // Legacy entry API: frame-local entries have no persistent cache. Sort
        // their indices by tags, then use the same span format as persistent items.
        dmArray<uint32_t>&    transient = context->m_TransientRenderListIndices;
        RenderListEntrySorter sort;
        sort.m_Base = context->m_TransientRenderList.Begin();
        StableSortRenderListIndices(transient.Begin(), transient.Size(), sort);

        for (uint32_t start = 0; start < transient.Size();)
        {
            uint32_t end = start + 1;
            uint32_t key = context->m_TransientRenderList[transient[start]].m_TagListKey;
            while (end < transient.Size() && context->m_TransientRenderList[transient[end]].m_TagListKey == key)
            {
                ++end;
            }

            // Dispatch 0 marks indices into the transient array, not a persistent cache.
            RenderListSpan span = { transient.Begin() + start, end - start, key, 0 };
            if (spans.Full())
            {
                spans.OffsetCapacity(16);
            }

            spans.Push(span);
            start = end;
        }

        // Merge persistent and transient groups by tag key. Stable sorting preserves
        // their relative order when keys match, without moving the underlying items.
        StableSortRenderListIndices(spans.Begin(), spans.Size(), RenderListSpanSorter());

        // Combine spans with matching tags into one range. Offsets count items as if
        // the spans were concatenated, while their actual index arrays remain separate.
        dmArray<RenderListRange>& ranges = context->m_RenderListScratch.m_SortedRanges;
        ranges.SetSize(0);
        uint32_t offset = 0;
        for (uint32_t start = 0; start < spans.Size();)
        {
            uint32_t        end = start;
            RenderListRange range = {};
            range.m_TagListKey = spans[start].m_TagListKey;
            range.m_Start = offset;
            range.m_SpanStart = start;
            while (end < spans.Size() && spans[end].m_TagListKey == range.m_TagListKey)
            {
                range.m_Count += spans[end++].m_Count;
            }

            range.m_SpanCount = end - start;
            offset += range.m_Count;
            PushRenderListRange(ranges, range);
            start = end;
        }

        // Keep the legacy midpoint-first traversal of tag groups. This preserves
        // draw order when entries from different groups end up with equal sort keys.
        CollectMergedRenderListRanges(ranges.Begin(), 0, ranges.Size(), context->m_RenderListScratch.m_Ranges);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////

    static bool SetVisibility(uint32_t count, RenderListEntry* entries, Visibility visibility, uint32_t frustum_hash)
    {
        bool changed = false;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (entries[i].m_Visibility != visibility || entries[i].m_FrustumHash != frustum_hash)
            {
                entries[i].m_Visibility = visibility;
                entries[i].m_FrustumHash = frustum_hash;
                changed = true;
            }
        }

        return changed;
    }

    bool TestRenderItemBoundingVolume(const dmIntersection::Frustum& frustum, const PersistentRenderItem& item)
    {
        const float* bounds = item.m_Bounds;
        if (item.m_BoundingVolumeType == BOUNDING_VOLUME_SPHERE)
        {
            return dmIntersection::TestFrustumSphereSq(frustum, Point3(bounds[0], bounds[1], bounds[2]), bounds[3]);
        }

        Vector3 min(bounds[0], bounds[1], bounds[2]);
        Vector3 max(bounds[3], bounds[4], bounds[5]);
        if (item.m_BoundingVolumeType == BOUNDING_VOLUME_AABB)
        {
            return dmIntersection::TestFrustumOBB(frustum, Matrix4::identity(), min, max);
        }

        return dmIntersection::TestFrustumOBB(frustum, item.m_WorldTransform, min, max);
    }

    // Run custom culling for consecutive entries sharing a dispatch. Returns whether
    // any entries were updated, so callers can refresh copied legacy entries if needed.
    static bool CullRenderListEntries(HRenderContext context, RenderListEntry* entries, uint32_t count, const dmIntersection::Frustum& frustum, uint32_t frustum_hash)
    {
        if (entries->m_Dispatch == RENDERLIST_INVALID_DISPATCH)
        {
            return false;
        }

        const RenderListDispatch& dispatch = context->m_RenderListDispatch[entries->m_Dispatch];

        // Without a visibility callback there is no custom test; keep the group visible.
        if (!dispatch.m_VisibilityFn)
        {
            return SetVisibility(count, entries, VISIBILITY_FULL, FRUSTUM_HASH_UNINITIALIZED);
        }

        RenderListVisibilityParams params;
        params.m_Frustum = &frustum;
        params.m_UserData = dispatch.m_UserData;

        bool     changed = false;
        uint32_t i = 0;
        while (i < count)
        {
            // Skip entries whose visibility is already cached for this frustum.
            while (i < count && entries[i].m_FrustumHash == frustum_hash)
            {
                ++i;
            }

            // Send only consecutive uncached entries to the callback. Mark their
            // frustum now so another pass using the same view can reuse the result.
            uint32_t start = i;
            while (i < count && entries[i].m_FrustumHash != frustum_hash)
            {
                entries[i].m_FrustumHash = frustum_hash;
                ++i;
            }

            params.m_Entries = entries + start;
            params.m_NumEntries = i - start;
            if (params.m_NumEntries)
            {
                dispatch.m_VisibilityFn(params);
                changed = true;
            }
        }

        return changed;
    }

    static bool IsGpuRenderItem(HRenderContext context, uint32_t index)
    {
        if (!context->m_GpuCullingContext.m_DrawEnabled || index >= context->m_PersistentRenderItems.Size())
        {
            return false;
        }

        const PersistentRenderItem& item = context->m_PersistentRenderItems[index];
        return item.m_GpuSlot != ~0u && item.m_BoundingVolumeType != BOUNDING_VOLUME_NONE;
    }

    bool IsRenderItemGpuDriven(HRenderContext context, HRenderItem handle)
    {
        uint32_t index = (uint32_t)handle;
        if (index >= context->m_PersistentRenderItems.Size())
        {
            return false;
        }

        const PersistentRenderItem& item = context->m_PersistentRenderItems[index];
        return item.m_Alive && item.m_Generation == (uint32_t)(handle >> 32) && IsGpuRenderItem(context, index);
    }

    // Select the CPU or GPU loop once per range. CPU fallback does not need a
    // GPU eligibility check per item; unchanged GPU candidates retain theirs.
    template <bool gpu_culling>
    static void CullPersistentRenderItems(HRenderContext context, const RenderItemDispatch& dispatch,
                                          const uint32_t* indices, uint32_t num_indices,
                                          const dmIntersection::Frustum& frustum, uint32_t frustum_hash)
    {
        RenderListEntry* entries = context->m_RenderList.Begin();
        for (uint32_t i = 0; i < num_indices; ++i)
        {
            uint32_t         index = indices[i];
            RenderListEntry& entry = entries[index];
            entry.m_Dispatch = dispatch.m_FrameDispatch;
            if (gpu_culling)
            {
                if (entry.m_FrustumHash == FRUSTUM_HASH_GPU_CULLING)
                {
                    continue;
                }

                if (IsGpuRenderItem(context, index))
                {
                    entry.m_Visibility = VISIBILITY_FULL;
                    entry.m_FrustumHash = FRUSTUM_HASH_GPU_CULLING;
                    continue;
                }
            }

            if (entry.m_FrustumHash == frustum_hash)
            {
                continue;
            }

            const PersistentRenderItem& item = context->m_PersistentRenderItems[index];
            if (item.m_BoundingVolumeType != BOUNDING_VOLUME_NONE)
            {
                entry.m_Visibility = TestRenderItemBoundingVolume(frustum, item) ? VISIBILITY_FULL : VISIBILITY_NONE;
                entry.m_FrustumHash = frustum_hash;
            }
            else
            {
                uint32_t count = 1;
                while (i + 1 < num_indices && indices[i + 1] == index + count &&
                       context->m_PersistentRenderItems[index + count].m_BoundingVolumeType == BOUNDING_VOLUME_NONE)
                {
                    entries[index + count].m_Dispatch = dispatch.m_FrameDispatch;
                    ++i;
                    ++count;
                }

                CullRenderListEntries(context, &entry, count, frustum, frustum_hash);
            }
        }
    }

    static bool MatchRenderListTags(HRenderContext context, uint32_t key, const Predicate* predicate)
    {
        if (!predicate || !predicate->m_TagCount)
        {
            return true;
        }

        MaterialTagList tags;
        GetMaterialTagList(context, key, &tags);
        return MatchMaterialTags(tags.m_Count, tags.m_Tags, predicate->m_TagCount, predicate->m_Tags);
    }

    static void UpdateRenderListVisibility(HRenderContext context, const dmIntersection::Frustum& frustum, uint32_t frustum_hash, HPredicate predicate)
    {
        DM_PROFILE("FrustumCulling");
        const bool filter = predicate && predicate->m_TagCount;
        for (uint32_t d = 0; d < context->m_SubmittedRenderItemDispatches.Size(); ++d)
        {
            const RenderItemDispatch& dispatch = *context->m_RenderItemDispatches[context->m_SubmittedRenderItemDispatches[d]];
            const dmArray<uint32_t>&  persistent = dispatch.m_SortIndices;
            uint32_t                  ranges = filter ? dispatch.m_Ranges.Size() : 1;
            for (uint32_t r = 0; r < ranges; ++r)
            {
                // An unrelated pass, including one without a frustum, must leave
                // this range's cached visibility and GPU classification intact.
                if (filter && !MatchRenderListTags(context, dispatch.m_Ranges[r].m_TagListKey, predicate))
                {
                    continue;
                }

                uint32_t start = filter ? dispatch.m_Ranges[r].m_Start : 0;
                uint32_t end = filter ? start + dispatch.m_Ranges[r].m_Count : persistent.Size();
                if (!frustum.m_NumPlanes)
                {
                    for (uint32_t i = start; i < end; ++i)
                    {
                        RenderListEntry& entry = context->m_RenderList[persistent[i]];
                        entry.m_Dispatch = dispatch.m_FrameDispatch;
                        uint32_t key = IsGpuRenderItem(context, persistent[i]) ? FRUSTUM_HASH_GPU_CULLING : FRUSTUM_HASH_UNINITIALIZED;
                        SetVisibility(1, &entry, VISIBILITY_FULL, key);
                    }
                }
                else if (context->m_GpuCullingContext.m_DrawEnabled)
                {
                    CullPersistentRenderItems<true>(context, dispatch, persistent.Begin() + start, end - start, frustum, frustum_hash);
                }
                else
                {
                    CullPersistentRenderItems<false>(context, dispatch, persistent.Begin() + start, end - start, frustum, frustum_hash);
                }
            }
        }

        // Legacy entry API: group adjacent entries in the frame-local array by
        // dispatch so each callback receives only its own entries.
        RenderListEntry* transient = context->m_TransientRenderList.Begin();
        uint32_t         num_transient = context->m_TransientRenderList.Size();
        if (!frustum.m_NumPlanes)
        {
            context->m_TransientRenderListDirty |= SetVisibility(num_transient, transient, VISIBILITY_FULL, FRUSTUM_HASH_UNINITIALIZED);
            return;
        }

        uint32_t i = 0;
        while (i < num_transient)
        {
            uint32_t start = i++;
            while (i < num_transient && transient[i].m_Dispatch == transient[start].m_Dispatch)
            {
                ++i;
            }

            // PrepareRenderList copies these entries into the draw list. Refresh that
            // copy if culling updated visibility or its cached frustum.
            context->m_TransientRenderListDirty |= CullRenderListEntries(context, transient + start, i - start, frustum, frustum_hash);
        }
    }

    static void PrepareRenderList(HRenderContext context)
    {
        // Legacy entry API: copy transient entries after the persistent item slots
        // so both kinds use the same draw batching. Persistent-only frames need no copy.
        if (!context->m_TransientRenderListDirty)
        {
            return;
        }

        uint32_t num_persistent = context->m_PersistentRenderItems.Size();
        uint32_t num_transient = context->m_TransientRenderList.Size();
        uint32_t size = num_persistent + num_transient;
        if (context->m_RenderList.Capacity() < size)
        {
            context->m_RenderList.OffsetCapacity(dmMath::Max(256u, size - context->m_RenderList.Capacity()));
        }

        context->m_RenderList.SetSize(size);
        if (num_transient)
        {
            memcpy(context->m_RenderList.Begin() + num_persistent, context->m_TransientRenderList.Begin(), num_transient * sizeof(RenderListEntry));
        }

        context->m_TransientRenderListDirty = false;
    }

    void SetTextureBindingByHash(dmRender::HRenderContext render_context, dmhash_t sampler_hash, dmGraphics::HTexture texture)
    {
        uint32_t num_bindings = render_context->m_TextureBindTable.Size();
        int32_t first_free_index = -1;

        // First pass
        // Check if the the sampler is already bound to this texture, if so we reuse or unbind the current binding
        for (int i = 0; i < num_bindings; ++i)
        {
            if (render_context->m_TextureBindTable[i].m_Samplerhash == sampler_hash)
            {
                if (texture == 0)
                {
                    render_context->m_TextureBindTable[i].m_Samplerhash = 0;
                }

                render_context->m_TextureBindTable[i].m_Texture = texture;
                return;
            }
            // Store the free index for later
            else if (render_context->m_TextureBindTable[i].m_Texture == 0 && first_free_index == -1)
            {
                first_free_index = i;
            }
        }

        // If we are unassigning the sampler, but it wasn't found we can exit here.
        if (texture == 0)
        {
            return;
        }

        // Take the first free index we found
        if (first_free_index != -1)
        {
            render_context->m_TextureBindTable[first_free_index].m_Texture     = texture;
            render_context->m_TextureBindTable[first_free_index].m_Samplerhash = sampler_hash;
            return;
        }

        // Otherwise, we add a new binding to the end of the list
        if (render_context->m_TextureBindTable.Full())
        {
            DM_MEMORY_SCOPE("Render/TextureBindings");
            render_context->m_TextureBindTable.OffsetCapacity(4);
        }

        TextureBinding new_binding;
        new_binding.m_Samplerhash = sampler_hash;
        new_binding.m_Texture     = texture;
        render_context->m_TextureBindTable.Push(new_binding);
    }

    void SetTextureBindingByUnit(HRenderContext render_context, uint32_t unit, dmGraphics::HTexture texture)
    {
        if (unit >= render_context->m_TextureBindTable.Size())
        {
            DM_MEMORY_SCOPE("Render/TextureBindings");
            render_context->m_TextureBindTable.SetCapacity(unit + 1);

            // Make sure new data area is zeroed out
            uint32_t fill_index_start = render_context->m_TextureBindTable.Size();
            uint32_t fill_size = render_context->m_TextureBindTable.Remaining() * sizeof(TextureBinding);

            render_context->m_TextureBindTable.SetSize(render_context->m_TextureBindTable.Capacity());
            memset(&render_context->m_TextureBindTable[fill_index_start], 0, fill_size);
        }

        render_context->m_TextureBindTable[unit].m_Texture     = texture;
        render_context->m_TextureBindTable[unit].m_Samplerhash = 0;
    }

    static void TrimTextureBindingTable(HRenderContext render_context)
    {
        uint32_t num_bindings    = render_context->m_TextureBindTable.Size();
        uint32_t last_zero_index = -1;

        for (uint32_t i = 0; i < num_bindings; ++i)
        {
            if (render_context->m_TextureBindTable[i].m_Texture == 0)
            {
                if (last_zero_index == -1)
                {
                    last_zero_index = i;
                }
            }
            else
            {
                last_zero_index = -1;
            }
        }

        // Trim the iteration space
        if (last_zero_index != -1)
        {
            render_context->m_TextureBindTable.SetSize(last_zero_index);
        }
    }

    static void GetRenderContextTextures(HRenderContext render_context, const dmArray<Sampler>& samplers, dmGraphics::HTexture* textures)
    {
        uint32_t num_bindings = render_context->m_TextureBindTable.Size();
        for (uint32_t i = 0; i < num_bindings; ++i)
        {
            uint32_t sampler_index       = i;
            dmGraphics::HTexture texture = textures[i];

            // If a texture has been bound by a sampler hash, the material must have a valid sampler for it
            if (render_context->m_TextureBindTable[i].m_Samplerhash)
            {
                int32_t hash_sampler_index = GetProgramSamplerIndex(samplers, render_context->m_TextureBindTable[i].m_Samplerhash);
                if (hash_sampler_index >= 0)
                {
                    sampler_index = hash_sampler_index;
                    texture       = render_context->m_TextureBindTable[i].m_Texture;
                }
                // The sampler doesn't exist, so we ignore it.
                else
                {
                    continue;
                }
            }
            else if (texture == 0)
            {
                texture = render_context->m_TextureBindTable[i].m_Texture;
            }

            if (sampler_index >= 0 && sampler_index < RenderObject::MAX_TEXTURE_COUNT)
            {
                textures[sampler_index] = texture;
            }
            else
            {
                dmLogOnceWarning("Unable to bind texture to unit %d, max %d texture units are supported.", i, RenderObject::MAX_TEXTURE_COUNT);
            }
        }
    }

    // A CPU draw can replace cached entries' visibility. Reclassify overlapping
    // candidates before their next GPU draw.
    static void InvalidateGpuRenderListCaches(HRenderContext context, HPredicate predicate)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        for (uint32_t i = 0; i < gpu.m_DrawCaches.Size(); ++i)
        {
            GpuRenderListCache& cache = *gpu.m_DrawCaches[i];
            for (uint32_t s = 0; s < cache.m_Sources.Size(); ++s)
            {
                if (MatchRenderListTags(context, cache.m_Sources[s].m_TagListKey, predicate))
                {
                    cache.m_Prepared = false;
                    break;
                }
            }
        }
    }

    static bool CanCacheGpuSpan(HRenderContext context, const RenderListSpan& span)
    {
        for (uint32_t i = 0; i < span.m_Count; ++i)
        {
            uint32_t index = span.m_Indices[i];
            if (!IsGpuRenderItem(context, index) || context->m_RenderList[index].m_MajorOrder != RENDER_ORDER_BEFORE_WORLD)
            {
                return false;
            }
        }

        return true;
    }

    static GpuRenderListCache* PrepareGpuRenderListCache(HRenderContext context, HPredicate predicate, SortOrder sort_order)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        uint32_t cursor = gpu.m_DrawCursor++;
        if (cursor == gpu.m_DrawCaches.Size())
        {
            if (gpu.m_DrawCaches.Full())
            {
                gpu.m_DrawCaches.OffsetCapacity(dmMath::Max(8u, cursor / 2));
            }

            gpu.m_DrawCaches.Push(new GpuRenderListCache());
        }

        GpuRenderListCache& cache = *gpu.m_DrawCaches[cursor];
        uint32_t count = 0;
        for (uint32_t r = 0; r < context->m_RenderListScratch.m_Ranges.Size(); ++r)
        {
            const RenderListRange& range = context->m_RenderListScratch.m_Ranges[r];
            if (!MatchRenderListTags(context, range.m_TagListKey, predicate))
            {
                continue;
            }

            for (uint32_t s = range.m_SpanStart; s < range.m_SpanStart + range.m_SpanCount; ++s)
            {
                const RenderListSpan& span = context->m_RenderListScratch.m_Spans[s];
                if (!span.m_Dispatch)
                {
                    // Frame-local entries have no persistent membership to reuse.
                    cache.m_Prepared = false;
                    return 0;
                }

                if (count == cache.m_Sources.Size())
                {
                    if (cache.m_Sources.Full())
                    {
                        cache.m_Sources.OffsetCapacity(dmMath::Max(8u, count / 2));
                    }

                    GpuRenderListSource source = {};
                    cache.m_Sources.Push(source);
                }

                const RenderItemDispatch& dispatch = *context->m_RenderItemDispatches[span.m_Dispatch];
                GpuRenderListSource& source = cache.m_Sources[count++];
                if (source.m_Revision != dispatch.m_GpuBatchRevision || source.m_TagListKey != span.m_TagListKey ||
                    source.m_FrameDispatch != dispatch.m_FrameDispatch)
                {
                    source.m_Revision = dispatch.m_GpuBatchRevision;
                    source.m_TagListKey = span.m_TagListKey;
                    source.m_FrameDispatch = dispatch.m_FrameDispatch;
                    source.m_Eligible = CanCacheGpuSpan(context, span);
                    cache.m_Prepared = false;
                }

                if (!source.m_Eligible)
                {
                    return 0;
                }
            }
        }

        if (count != cache.m_Sources.Size() || cache.m_SortOrder != sort_order)
        {
            cache.m_Sources.SetSize(count);
            cache.m_SortOrder = sort_order;
            cache.m_Prepared = false;
        }

        return &cache;
    }

    static uint32_t GetBatchEnd(const RenderListEntry* entries, const uint32_t* indices, uint32_t start, uint32_t count)
    {
        const RenderListEntry& first = entries[indices[start]];
        bool gpu = first.m_FrustumHash == FRUSTUM_HASH_GPU_CULLING;
        uint32_t end = start + 1;
        while (end < count)
        {
            const RenderListEntry& next = entries[indices[end]];
            if (first.m_Dispatch != next.m_Dispatch || first.m_BatchKey != next.m_BatchKey ||
                first.m_MinorOrder != next.m_MinorOrder || gpu != (next.m_FrustumHash == FRUSTUM_HASH_GPU_CULLING))
            {
                break;
            }

            ++end;
        }

        return end;
    }

    // Splitting one ordinary instance batch at a CPU/GPU boundary would restart
    // gl_InstanceIndex in the second draw. Use CPU culling for that pass instead.
    static bool HasMixedGpuBatch(HRenderContext context)
    {
        const dmArray<uint32_t>& indices = context->m_RenderListScratch.m_SortBuffer;
        const RenderListEntry* entries = context->m_RenderList.Begin();
        for (uint32_t i = 1; i < indices.Size(); ++i)
        {
            const RenderListEntry& previous = entries[indices[i - 1]];
            const RenderListEntry& current = entries[indices[i]];
            if (previous.m_Dispatch == current.m_Dispatch && previous.m_BatchKey == current.m_BatchKey &&
                previous.m_MinorOrder == current.m_MinorOrder &&
                (previous.m_FrustumHash == FRUSTUM_HASH_GPU_CULLING) != (current.m_FrustumHash == FRUSTUM_HASH_GPU_CULLING))
            {
                return true;
            }
        }

        return false;
    }

    // With A, B, A in draw order, CPU culling can remove B and join both As.
    // Separate indirect draws would restart gl_InstanceIndex at the second A.
    static bool HasHiddenBatchGap(HRenderContext context, GpuRenderListCache* cache)
    {
        const dmArray<uint32_t>& indices = cache ? cache->m_Indices : context->m_RenderListScratch.m_SortBuffer;
        if (indices.Size() < 3 || (cache && !cache->m_CheckBatchVisibility))
        {
            return false;
        }

        const RenderListEntry* entries = context->m_RenderList.Begin();
        const dmIntersection::Frustum& frustum = context->m_GpuCullingContext.m_Frustum;
        dmHashTable64<uint32_t>& ends = context->m_RenderListScratch.m_BatchEnds;
        ends.Clear();

        uint32_t visible_end = 0;
        uint32_t batch = 0;
        bool     check_visibility = false;
        for (uint32_t start = 0; start < indices.Size();)
        {
            const RenderListEntry& entry = entries[indices[start]];
            // Match GetBatchEnd using the full batch key and four bits of minor order.
            uint64_t key = ((uint64_t)entry.m_Dispatch << 36) | ((uint64_t)entry.m_MinorOrder << 32) | entry.m_BatchKey;
            const uint32_t* previous = ends.Get(key);

            // A single visible item keeps the two draws separate. Its position
            // also rules out any overlapping gap that contains it.
            if (previous && *previous >= visible_end && *previous < start)
            {
                check_visibility = true;
                uint32_t i = *previous;
                while (i < start && !TestRenderItemBoundingVolume(frustum, context->m_PersistentRenderItems[indices[i]]))
                {
                    ++i;
                }

                if (i == start)
                {
                    return true;
                }

                visible_end = i + 1;
            }

            uint32_t end = cache ? cache->m_Batches[batch++].m_End : GetBatchEnd(entries, indices.Begin(), start, indices.Size());
            if (ends.Full())
            {
                ends.OffsetCapacity(dmMath::Max(16u, ends.Capacity() / 2));
            }

            ends.Put(key, end);
            if (entry.m_FrustumHash != FRUSTUM_HASH_GPU_CULLING)
            {
                // CPU culling has already removed all hidden CPU entries.
                visible_end = end;
            }

            start = end;
        }

        if (cache)
        {
            // Contiguous batches stay contiguous until the list is rebuilt.
            cache->m_CheckBatchVisibility = check_visibility;
        }

        return false;
    }

    // An indirect batch uses a draw slot even when all its instances are culled.
    // If the list might overflow, let CPU culling remove invisible entries first.
    static bool FitsDrawBudget(HRenderContext context, const GpuRenderListCache* cache)
    {
        uint32_t capacity = context->m_RenderObjects.Capacity();
        if (cache)
        {
            return cache->m_Batches.Size() <= capacity;
        }

        const dmArray<uint32_t>& indices = context->m_RenderListScratch.m_SortBuffer;
        if (indices.Size() <= capacity)
        {
            return true;
        }

        const RenderListEntry* entries = context->m_RenderList.Begin();
        for (uint32_t i = 0; i < indices.Size();)
        {
            if (capacity == 0)
            {
                return false;
            }

            --capacity;
            // A CPU dispatch may emit a separate object for each entry.
            i = entries[indices[i]].m_FrustumHash == FRUSTUM_HASH_GPU_CULLING ?
                GetBatchEnd(entries, indices.Begin(), i, indices.Size()) : i + 1;
        }

        return true;
    }

    static void BuildGpuRenderListCache(HRenderContext context, GpuRenderListCache& cache)
    {
        uint32_t count = context->m_RenderListScratch.m_SortBuffer.Size();
        cache.m_Indices.SetSize(0);
        if (cache.m_Indices.Capacity() < count)
        {
            cache.m_Indices.SetCapacity(count);
        }

        cache.m_Indices.PushArray(context->m_RenderListScratch.m_SortBuffer.Begin(), count);
        cache.m_Batches.SetSize(0);
        for (uint32_t start = 0; start < count;)
        {
            const RenderListEntry& entry = context->m_RenderList[cache.m_Indices[start]];
            uint32_t end = GetBatchEnd(context->m_RenderList.Begin(), cache.m_Indices.Begin(), start, count);
            GpuRenderListBatch batch = { end, (HRenderListDispatch)entry.m_Dispatch };
            if (cache.m_Batches.Full())
            {
                cache.m_Batches.OffsetCapacity(dmMath::Max(16u, cache.m_Batches.Capacity() / 2));
            }

            cache.m_Batches.Push(batch);
            start = end;
        }

        cache.m_CheckBatchVisibility = cache.m_Batches.Size() >= 3;
        ++cache.m_Generation;
        cache.m_Prepared = true;
        DM_PROPERTY_ADD_U32(rmtp_GpuBatchCacheBuilds, 1);
    }

    static bool PrepareSortedRenderList(HRenderContext context, HPredicate predicate, SortOrder sort_order,
                                        const dmIntersection::Frustum& frustum, uint32_t frustum_hash,
                                        bool (& dispatch_used)[RENDERLIST_MAX_DISPATCHES])
    {
        UpdateRenderListVisibility(context, frustum, frustum_hash, predicate);
        PrepareRenderList(context);
        uint32_t tag_count = 0;
        dmhash_t* tags = 0;
        if (predicate)
        {
            tag_count = predicate->m_TagCount;
            tags = predicate->m_Tags;
        }

        MakeSortBuffer(context, tag_count, tags, sort_order, dispatch_used);
        if (context->m_RenderListScratch.m_SortBuffer.Empty())
        {
            return false;
        }

        if (sort_order != SORT_NONE)
        {
            DM_PROFILE("DrawRenderList_SORT");
            RenderListSorter sort;
            sort.values = context->m_RenderListScratch.m_SortValues.Begin();
            StableSortRenderListIndices(context->m_RenderListScratch.m_SortBuffer.Begin(), context->m_RenderListScratch.m_SortBuffer.Size(), sort);
        }

        return true;
    }

    // Checks the material-tag ranges built by SortRenderList so draws without matching
    // entries can skip per-entry culling and sort-buffer preparation. Matching entries
    // may still be culled. A missing predicate or one with no tags accepts every range.
    static bool HasMatchingRenderListRange(HRenderContext context, const Predicate* predicate)
    {
        if (!predicate || predicate->m_TagCount == 0)
        {
            return !context->m_RenderListScratch.m_Ranges.Empty();
        }

        for (uint32_t i = 0; i < context->m_RenderListScratch.m_Ranges.Size(); ++i)
        {
            if (MatchRenderListTags(context, context->m_RenderListScratch.m_Ranges[i].m_TagListKey, predicate))
            {
                return true;
            }
        }

        return false;
    }

    // Draws retain their sorted order and compaction preserves instance order
    // within each draw. Depth, blending and stencil state can stay unchanged.
    static bool CanDrawGpuInstances(HRenderContext context)
    {
        const GpuCullingContext& gpu = context->m_GpuCullingContext;
        if (!gpu.m_Program || gpu.m_RenderSlots.Empty())
        {
            return false;
        }

        HMaterial material = context->m_Material;
        if (!material)
        {
            return true;
        }

        // The original material determines the batches. An override may change
        // the matrix layout, but cannot introduce per-model vertex values that
        // were never part of the batch key.
        const uint32_t mesh_attributes = dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_NORMAL |
                                         dmGraphics::SEMANTIC_FLAG_TANGENT | dmGraphics::SEMANTIC_FLAG_COLOR | dmGraphics::SEMANTIC_FLAG_TEXCOORD;
        const uint32_t vertex_attributes = material->m_VertexAttributeInfoMetadata.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX];
        return (vertex_attributes & ~mesh_attributes) == 0 && CanUseGpuInstanceMaterial(material);
    }

    // Consecutive draws of the same moving view can share compaction. Compare
    // the persistent spans, which identify the sorted candidates without a
    // per-instance scan. AddToRender still validates transforms and layout.
    static GpuRenderListCache* ReuseGpuView(GpuCullingContext& gpu, GpuRenderListCache* cache)
    {
        uint32_t count = cache->m_Batches.Size();
        if (count == 0 || count > gpu.m_BatchCursor)
        {
            return cache;
        }

        uint32_t first = gpu.m_BatchCursor - count;
        HGpuRenderBatch batch = gpu.m_Batches[first];
        GpuRenderListCache* previous = batch->m_ListCache;
        // Only rewind a complete draw from this frame, never part of a view.
        if (!previous || !previous->m_Prepared || previous->m_Batches.Size() != count ||
            previous != gpu.m_Batches[gpu.m_BatchCursor - 1]->m_ListCache)
        {
            return cache;
        }

        if (!batch->HasFrustum(gpu.m_Frustum) || previous->m_OverrideMaterial != cache->m_OverrideMaterial ||
            previous->m_SortOrder != cache->m_SortOrder || previous->m_Sources.Size() != cache->m_Sources.Size())
        {
            return cache;
        }

        for (uint32_t i = 0; i < cache->m_Sources.Size(); ++i)
        {
            const GpuRenderListSource& a = previous->m_Sources[i];
            const GpuRenderListSource& b = cache->m_Sources[i];
            if (a.m_Revision != b.m_Revision || a.m_TagListKey != b.m_TagListKey || a.m_FrameDispatch != b.m_FrameDispatch)
            {
                return cache;
            }
        }

        gpu.m_BatchCursor = first;
        return previous;
    }

    // Build one view's draw order from renderer-owned items and the supplied pass
    // inputs. Owned command replay has already applied its captured camera here;
    // this preparation does not consult game components or recording state.
    static bool PrepareRenderListDraw(HRenderContext context, HPredicate predicate, const Matrix4* frustum_matrix,
                                      FrustumPlanes frustum_num_planes, SortOrder sort_order,
                                      bool (& dispatch_used)[RENDERLIST_MAX_DISPATCHES])
    {
        DM_MEMORY_SCOPE("Render/List");
        // Reconcile membership/tag caches once per frame, or after item edits.
        if (context->m_RenderListScratch.m_Ranges.Empty())
        {
            SortRenderList(context);
        }

        // Predicates without matching tag ranges need no visibility or sort-buffer work.
        // Check after pending debug submissions have been included in the tag ranges.
        GpuCullingContext& indirect = context->m_GpuCullingContext;
        if (!HasMatchingRenderListRange(context, predicate))
        {
            indirect.m_DrawEnabled = false;
            context->m_RenderListScratch.m_SortBuffer.SetSize(0);
            return false;
        }

        indirect.m_DrawEnabled = CanDrawGpuInstances(context);
        SortOrder effective_sort_order = (sort_order == SORT_UNSPECIFIED) ? SORT_BACK_TO_FRONT : sort_order;
        GpuRenderListCache* cache = 0;
        if (indirect.m_DrawEnabled)
        {
            cache = PrepareGpuRenderListCache(context, predicate, effective_sort_order);
        }
        else if (!indirect.m_RenderSlots.Empty())
        {
            InvalidateGpuRenderListCaches(context, predicate);
        }

        // CPU visibility and GPU compaction use the same planes for this draw.
        dmIntersection::Frustum& frustum = indirect.m_Frustum;
        frustum.m_NumPlanes = 0;
        uint32_t frustum_hash = 0;
        if (frustum_matrix)
        {
            uint8_t frustum_key_buffer[sizeof(Matrix4) + sizeof(FrustumPlanes)];
            memcpy(frustum_key_buffer, frustum_matrix, sizeof(Matrix4));
            memcpy(frustum_key_buffer + sizeof(Matrix4), &frustum_num_planes, sizeof(frustum_num_planes));
            frustum_hash = dmHashBuffer32(frustum_key_buffer, (uint32_t)sizeof(frustum_key_buffer));
            // Neither sentinel represents the result of a CPU frustum test.
            if (frustum_hash == FRUSTUM_HASH_GPU_CULLING || frustum_hash == FRUSTUM_HASH_UNINITIALIZED)
            {
                frustum_hash = 1;
            }

            dmIntersection::CreateFrustumFromMatrix(*frustum_matrix, true, (int) frustum_num_planes, frustum);
        }

        if (!cache || !cache->m_Prepared)
        {
            if (!PrepareSortedRenderList(context, predicate, effective_sort_order, frustum, frustum_hash, dispatch_used))
            {
                return false;
            }

            if (cache)
            {
                BuildGpuRenderListCache(context, *cache);
            }
        }
        else
        {
            // Cached draws skip MakeSortBuffer; recover dispatch use from their batches.
            for (uint32_t i = 0; i < cache->m_Batches.Size(); ++i)
            {
                dispatch_used[cache->m_Batches[i].m_Dispatch] = true;
            }

            DM_PROPERTY_ADD_U32(rmtp_GpuBatchCacheHits, 1);
        }

        // A prepared GPU cache contains only eligible entries, so it cannot
        // contain a mixed CPU/GPU batch and needs no additional scan.
        if (indirect.m_DrawEnabled && ((!cache && HasMixedGpuBatch(context)) || !FitsDrawBudget(context, cache) ||
                                       (frustum.m_NumPlanes && HasHiddenBatchGap(context, cache))))
        {
            indirect.m_DrawEnabled = false;
            InvalidateGpuRenderListCaches(context, predicate);
            cache = 0;
            memset(dispatch_used, 0, sizeof(dispatch_used));
            if (!PrepareSortedRenderList(context, predicate, effective_sort_order, frustum, frustum_hash, dispatch_used))
            {
                return false;
            }
        }

        if (cache)
        {
            cache->m_OverrideMaterial = context->m_Material;
            cache = ReuseGpuView(indirect, cache);
        }

        indirect.m_DrawCache = cache;
        return true;
    }

    Result DrawRenderList(HRenderContext context, HPredicate predicate, HNamedConstantBuffer constant_buffer, const FrustumOptions* frustum_options, SortOrder sort_order)
    {
        DM_PROFILE("DrawRenderList");

        // This will add new entries for the most recent debug draw render objects.
        // The internal dispatch functions knows to only actually use the latest ones.
        // The sort order is also one below the Texts flush which is only also debug stuff.
        FlushDebug(context, 0xfffffe);

        FrustumPlanes frustum_num_planes = dmRender::FRUSTUM_PLANES_SIDES;
        const Matrix4* frustum_matrix = 0;

        if (frustum_options)
        {
            frustum_num_planes = frustum_options->m_NumPlanes;
            frustum_matrix = &frustum_options->m_Matrix;
        }

        // Legacy direct-draw path: read the live camera from game-owned recording state.
        // Owned command replay applies captured matrices and clears this handle,
        // skipping this block even when the components still submit inline.
        if (context->m_CurrentRenderCamera != 0)
        {
            RenderCamera* camera = context->m_Recording.m_RenderCameras.Get(context->m_CurrentRenderCamera);
            if (camera)
            {
                if (camera->m_Dirty)
                {
                    UpdateRenderCamera(context, context->m_CurrentRenderCamera, &camera->m_LastPosition, &camera->m_LastRotation);
                }

                UpdateRenderContextMatrices(context, camera->m_View, camera->m_Projection);
                if (context->m_CurrentRenderCameraUseFrustum)
                {
                    frustum_matrix = &camera->m_ViewProjection;
                }
            }
        }

        bool dispatch_used[RENDERLIST_MAX_DISPATCHES] = {};
        // Each pass owns its output, including passes with no visible items.
        ResetRenderObjects(context);
        if (!PrepareRenderListDraw(context, predicate, frustum_matrix, frustum_num_planes, sort_order, dispatch_used))
        {
            return RESULT_OK;
        }

        GpuRenderListCache* cache = context->m_GpuCullingContext.m_DrawCache;

        // Shared dispatch path: legacy inline callbacks may still read game worlds.
        // Captured-frame callbacks use renderer state and saved inputs instead.
        // Persistent item handles alone do not make a callback safe for threading.
        RenderListDispatchParams params;
        memset(&params, 0x00, sizeof(params));
        params.m_Operation = RENDER_LIST_OPERATION_BEGIN;
        params.m_Context = context;

        {
            DM_PROFILE("Dispatch_Begin");

            // Begin all dispatches with selected entries before processing any batches.
            for (uint32_t i = 0; i != context->m_RenderListDispatch.Size(); i++)
            {
                if (!dispatch_used[i])
                {
                    continue;
                }

                const RenderListDispatch& d = context->m_RenderListDispatch[i];
                params.m_UserData = d.m_UserData;
                d.m_DispatchFn(params);
            }

        }

        params.m_Operation = RENDER_LIST_OPERATION_BATCH;
        params.m_Buf = context->m_RenderList.Begin();

        {
            DM_PROFILE("Dispatch_Batch");

            dmArray<uint32_t>& indices = cache ? cache->m_Indices : context->m_RenderListScratch.m_SortBuffer;
            uint32_t batch = 0;
            for (uint32_t start = 0; start < indices.Size();)
            {
                uint32_t end;
                HRenderListDispatch dispatch;
                if (cache)
                {
                    const GpuRenderListBatch& cached = cache->m_Batches[batch++];
                    end = cached.m_End;
                    dispatch = cached.m_Dispatch;
                }
                else
                {
                    end = GetBatchEnd(params.m_Buf, indices.Begin(), start, indices.Size());
                    dispatch = params.m_Buf[indices[start]].m_Dispatch;
                }

                if (dispatch != RENDERLIST_INVALID_DISPATCH)
                {
                    assert(dispatch < context->m_RenderListDispatch.Size());
                    const RenderListDispatch& d = context->m_RenderListDispatch[dispatch];
                    params.m_UserData = d.m_UserData;
                    params.m_Begin = indices.Begin() + start;
                    params.m_End = indices.Begin() + end;
                    d.m_DispatchFn(params);
                }

                start = end;
            }
        }

        params.m_Operation = RENDER_LIST_OPERATION_END;
        params.m_Begin = 0;
        params.m_End = 0;
        params.m_Buf = 0;

        {
            DM_PROFILE("Dispatch_End");

            for (uint32_t i = 0; i != context->m_RenderListDispatch.Size(); i++)
            {
                if (!dispatch_used[i])
                {
                    continue;
                }

                const RenderListDispatch& d = context->m_RenderListDispatch[i];
                params.m_UserData = d.m_UserData;
                d.m_DispatchFn(params);
            }
        }

        context->m_GpuCullingContext.m_DrawCache = 0;
        return Draw(context, predicate, constant_buffer);
    }

    void DispatchCompute(HRenderContext render_context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z, HNamedConstantBuffer constant_buffer)
    {
        HComputeProgram compute_program = render_context->m_ComputeProgram;

        if (compute_program == 0)
        {
            return;
        }

        dmGraphics::HContext context = dmRender::GetGraphicsContext(render_context);
        dmGraphics::HTexture render_context_textures[RenderObject::MAX_TEXTURE_COUNT] = {};

        dmGraphics::EnableProgram(context, compute_program->m_Program);

        ApplyComputeProgramConstants(render_context, compute_program);

        if (constant_buffer)
        {
            ApplyNamedConstantBuffer(render_context, compute_program, constant_buffer);
        }

        GetRenderContextTextures(render_context, compute_program->m_Samplers, render_context_textures);

        uint8_t next_texture_unit = 0;
        for (uint32_t i = 0; i < RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if (render_context_textures[i])
            {
                dmGraphics::HTexture texture = render_context_textures[i];

                // Optional textures leave holes in the sampler table. Keep their
                // slots reserved while allowing split array textures to expand.
                next_texture_unit = dmMath::Max(next_texture_unit, (uint8_t) i);
                uint32_t num_texture_handles = dmGraphics::GetNumTextureHandles(context, texture);
                for (int sub_handle = 0; sub_handle < num_texture_handles; ++sub_handle)
                {
                    dmGraphics::EnableTexture(context, next_texture_unit, sub_handle, texture);

                    HSampler sampler = GetProgramSampler(compute_program->m_Samplers, next_texture_unit);
                    ApplyProgramSampler(render_context, sampler, next_texture_unit, texture);

                    next_texture_unit++;
                }
            }
        }

        ApplyComputeProgramLightBuffers(render_context, compute_program);

        dmGraphics::DispatchCompute(context, group_count_x, group_count_y, group_count_z);

        next_texture_unit = 0;
        for (uint32_t i = 0; i < RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if (render_context_textures[i])
            {
                dmGraphics::HTexture texture = render_context_textures[i];
                next_texture_unit = dmMath::Max(next_texture_unit, (uint8_t) i);
                uint32_t num_texture_handles = dmGraphics::GetNumTextureHandles(context, texture);
                for (int sub_handle = 0; sub_handle < num_texture_handles; ++sub_handle)
                {
                    dmGraphics::DisableTexture(context, next_texture_unit, texture);
                    next_texture_unit++;
                }
            }
        }

        dmGraphics::DisableProgram(context);
        TrimTextureBindingTable(render_context);
    }

    // NOTE: Currently only used externally in 1 test (fontview.cpp)
    // TODO: Replace that occurrance with DrawRenderList
    Result Draw(HRenderContext render_context, HPredicate predicate, HNamedConstantBuffer constant_buffer)
    {
        if (render_context == 0x0)
        {
            return RESULT_INVALID_CONTEXT;
        }

        dmGraphics::HContext context = dmRender::GetGraphicsContext(render_context);
        dmGraphics::HTexture render_context_textures[RenderObject::MAX_TEXTURE_COUNT] = {};

        HMaterial material         = render_context->m_Material;
        HMaterial context_material = render_context->m_Material;
        dmGraphics::HProgram active_program = context_material ? GetMaterialProgram(context_material) : 0;

        if (context_material)
        {
            dmGraphics::EnableProgram(context, GetMaterialProgram(context_material));
            GetRenderContextTextures(render_context, context_material->m_Samplers, render_context_textures);
        }

        dmGraphics::PipelineState ps_orig = dmGraphics::GetPipelineState(context);

        for (uint32_t i = 0; i < render_context->m_RenderObjects.Size(); ++i)
        {
            RenderObject* ro = render_context->m_RenderObjects[i];
            if (ro->m_VertexCount == 0)
            {
                continue;
            }

            MaterialTagList taglist;
            uint32_t taglistkey = dmRender::GetMaterialTagListKey(ro->m_Material);
            dmRender::GetMaterialTagList(render_context, taglistkey, &taglist);

            if (predicate && !dmRender::MatchMaterialTags(taglist.m_Count, taglist.m_Tags, predicate->m_TagCount, predicate->m_Tags))
            {
                continue;
            }

            if (!context_material)
            {
                if (material != ro->m_Material)
                {
                    material = ro->m_Material;
                    // Reset the override texture binding array. The new material may have a different
                    // resource layout than the current material.
                    memset(render_context_textures, 0, sizeof(render_context_textures));
                    GetRenderContextTextures(render_context, material->m_Samplers, render_context_textures);
                }
            }

            if (!ValidateRenderObjectUniformBuffers(material, ro))
            {
                continue;
            }

            // Two draws can share a material but use different instance inputs.
            // Bob checks that both programs use the same material bindings.
            HGpuRenderBatch      gpu_batch = render_context->m_GpuCullingContext.GetRenderBatch(i);
            dmGraphics::HProgram material_program = gpu_batch && gpu_batch->m_VisibleInstanceProgram ? gpu_batch->m_VisibleInstanceProgram : GetMaterialProgram(material);
            if (active_program != material_program)
            {
                dmGraphics::EnableProgram(context, material_program);
                active_program = material_program;
            }

            ApplyMaterialConstants(render_context, material, ro);

            if (ro->m_ConstantBuffer) // from components/scripts
            {
                ApplyNamedConstantBuffer(render_context, material, ro->m_ConstantBuffer, ro);
            }

            if (constant_buffer) // from render script
            {
                ApplyNamedConstantBuffer(render_context, material, constant_buffer, ro);
            }

            ApplyRenderState(render_context, render_context->m_GraphicsContext, dmGraphics::GetPipelineState(context), ro);

            uint8_t next_texture_unit = 0;
            for (uint32_t i = 0; i < RenderObject::MAX_TEXTURE_COUNT; ++i)
            {
                dmGraphics::HTexture texture = ro->m_Textures[i];
                if (render_context_textures[i])
                {
                    texture = render_context_textures[i];
                }

                if (texture)
                {
                    // A named scene texture may follow missing material maps.
                    // Do not shift it into an earlier sampler's slot.
                    next_texture_unit = dmMath::Max(next_texture_unit, (uint8_t) i);
                    uint32_t num_texture_handles = dmGraphics::GetNumTextureHandles(context, texture);
                    for (int sub_handle = 0; sub_handle < num_texture_handles; ++sub_handle)
                    {
                        HSampler sampler = GetProgramSampler(material->m_Samplers, next_texture_unit);
                        dmGraphics::EnableTexture(context, next_texture_unit, sub_handle, texture);
                        ApplyProgramSampler(render_context, sampler, next_texture_unit, texture);

                        next_texture_unit++;
                    }
                }
            }

            ApplyMaterialProgramLightBuffers(render_context, material);
            EnableRenderObjectUniformBuffers(render_context, material, ro);

            for (int i = 0; i < RenderObject::MAX_VERTEX_BUFFER_COUNT; ++i)
            {
                if (ro->m_VertexBuffers[i])
                {
                    dmGraphics::EnableVertexBuffer(context, ro->m_VertexBuffers[i], i);
                }

                if (ro->m_VertexDeclarations[i])
                {
                    dmGraphics::EnableVertexDeclaration(context, ro->m_VertexDeclarations[i], i, ro->m_VertexBufferOffsets[i], material_program);
                }
            }

            if (gpu_batch)
            {
                dmGraphics::HStorageBuffer previous_worlds = 0;
                dmGraphics::HStorageBuffer previous_ids = 0;
                if (gpu_batch->m_VisibleInstanceProgram)
                {
                    // Set 3 matches instance_transforms.glsl. Restore the previous
                    // bindings after the draw so other shaders can use this set.
                    previous_worlds = dmGraphics::GetBoundStorageBuffer(context, 3, 0);
                    previous_ids = dmGraphics::GetBoundStorageBuffer(context, 3, 1);
                    dmGraphics::EnableStorageBuffer(context, render_context->m_GpuCullingContext.m_WorldBuffer, 3, 0);
                    dmGraphics::EnableStorageBuffer(context, gpu_batch->m_InstanceBuffer, 3, 1);
                }

                dmGraphics::DrawElementsIndirect(context, ro->m_PrimitiveType, ro->m_IndexType, ro->m_IndexBuffer, gpu_batch->m_ArgumentBuffer, 0);
                if (gpu_batch->m_VisibleInstanceProgram)
                {
                    dmGraphics::EnableStorageBuffer(context, previous_worlds, 3, 0);
                    dmGraphics::EnableStorageBuffer(context, previous_ids, 3, 1);
                }
            }
            else if (ro->m_IndexBuffer)
            {
                dmGraphics::DrawElements(context, ro->m_PrimitiveType, ro->m_VertexStart, ro->m_VertexCount, ro->m_IndexType, ro->m_IndexBuffer, ro->m_InstanceCount);
            }
            else
            {
                dmGraphics::Draw(context, ro->m_PrimitiveType, ro->m_VertexStart, ro->m_VertexCount, ro->m_InstanceCount);
            }

            DisableRenderObjectUniformBuffers(render_context, ro);

            for (int i = 0; i < RenderObject::MAX_VERTEX_BUFFER_COUNT; ++i)
            {
                if (ro->m_VertexBuffers[i])
                {
                    dmGraphics::DisableVertexBuffer(context, ro->m_VertexBuffers[i]);
                }

                if (ro->m_VertexDeclarations[i])
                {
                    dmGraphics::DisableVertexDeclaration(context, ro->m_VertexDeclarations[i]);
                }
            }

            next_texture_unit = 0;
            for (uint32_t i = 0; i < RenderObject::MAX_TEXTURE_COUNT; ++i)
            {
                dmGraphics::HTexture texture = ro->m_Textures[i];
                if (render_context_textures[i])
                {
                    texture = render_context_textures[i];
                }

                if (texture)
                {
                    next_texture_unit = dmMath::Max(next_texture_unit, (uint8_t) i);
                    for (int sub_handle = 0; sub_handle < dmGraphics::GetNumTextureHandles(context, texture); ++sub_handle)
                    {
                        dmGraphics::DisableTexture(context, next_texture_unit, texture);
                        next_texture_unit++;
                    }
                }
            }
        }

        ResetRenderStateIfChanged(context, ps_orig, dmGraphics::GetPipelineState(context));

        TrimTextureBindingTable(render_context);

        return RESULT_OK;
    }

    Result DrawDebug3d(HRenderContext context, const FrustumOptions* frustum_options)
    {
        if (!context->m_DebugRenderer.m_RenderContext)
        {
            return RESULT_INVALID_CONTEXT;
        }

        return DrawRenderList(context, &context->m_DebugRenderer.m_3dPredicate, 0, frustum_options, SORT_BACK_TO_FRONT);
    }

    HPredicate NewPredicate()
    {
        DM_MEMORY_SCOPE("Render/Predicates");
        HPredicate predicate = new Predicate();
        return predicate;
    }

    void DeletePredicate(HPredicate predicate)
    {
        delete predicate;
    }

    Result AddPredicateTag(HPredicate predicate, dmhash_t tag)
    {
        if (predicate->m_TagCount == dmRender::Predicate::MAX_TAG_COUNT)
        {
            return RESULT_OUT_OF_RESOURCES;
        }

        predicate->m_Tags[predicate->m_TagCount++] = tag;
        std::sort(predicate->m_Tags, predicate->m_Tags + predicate->m_TagCount);
        return RESULT_OK;
    }

    // ---------------------------------------------------------------------------------------------
    // Chunked recreation of GPU resources after a graphics context restore (e.g. WebGL on HTML5).
    // (ResourceReloadState is defined near NewRenderContext above.)
    // ---------------------------------------------------------------------------------------------

    static void InvokeReloadProgress(dmScript::LuaCallbackInfo* cbk, uint32_t done, uint32_t total)
    {
        if (cbk == 0 || !dmScript::IsCallbackValid(cbk))
        {
            return;
        }
        lua_State* L = dmScript::GetCallbackLuaContext(cbk);
        DM_LUA_STACK_CHECK(L, 0);
        if (!dmScript::SetupCallback(cbk))
        {
            return;
        }
        lua_pushinteger(L, done);
        lua_pushinteger(L, total);
        dmScript::PCall(L, 3, 0); // self + done + total
        dmScript::TeardownCallback(cbk);
    }

    static void InvokeReloadFinish(dmScript::LuaCallbackInfo* cbk)
    {
        if (cbk == 0 || !dmScript::IsCallbackValid(cbk))
        {
            return;
        }
        lua_State* L = dmScript::GetCallbackLuaContext(cbk);
        DM_LUA_STACK_CHECK(L, 0);
        if (!dmScript::SetupCallback(cbk))
        {
            return;
        }
        dmScript::PCall(L, 1, 0); // self
        dmScript::TeardownCallback(cbk);
    }

    bool StartResourceReload(HRenderContext context, dmScript::LuaCallbackInfo* finish_callback, dmScript::LuaCallbackInfo* progress_callback)
    {
        // Objects recreated before the restore would belong to the lost context.
        if (context->m_ResourceReload != 0 || dmAtomicLoadAcquire32(&context->m_IsContextLost))
        {
            return false;
        }

        dmResource::HFactory factory = dmScript::GetResourceFactory(context->m_Recording.m_ScriptContext);
        if (factory == 0)
        {
            return false;
        }

        ResourceReloadState* state = new ResourceReloadState();
        state->m_FinishCallback   = finish_callback;
        state->m_ProgressCallback = progress_callback;
        state->m_Factory          = factory;
        state->m_Job              = 0;

        // The reload is only queued here: it can be started from a context event that the engine polls while the
        // window is hidden, and the engine runs no updates, so no GPU work, until the window is shown again (unless it
        // runs while iconified).
        context->m_ResourceReload = state;
        return true;
    }

    static void BeginResourceReload(HRenderContext context, ResourceReloadState* state)
    {
        state->m_Job = dmResource::ReloadResourcesWithFlag(state->m_Factory, RESOURCE_TYPE_FLAG_GRAPHICS);

        // Restore context-owned graphics state (the global VAO and the render targets on OpenGL) up front,
        // BEFORE any resource is recreated.
        dmGraphics::RecreateGraphicsHandles(context->m_GraphicsContext);
        RestoreDebugRenderer(context);
        RestoreGpuIndirect(context);

        // A reload without a loss, or another one after the restore, restores nothing that was lost
        if (!context->m_ContextLostNotified)
        {
            return;
        }
        context->m_ContextLostNotified = 0;

        // The context is safe to use from here on — tell the engine (which forwards to extensions owning
        // private GPU state) before the resource worklist starts re-uploading content.
        ++context->m_GraphicsContextVersion;
        if (context->m_ContextEventListener)
        {
            context->m_ContextEventListener(context->m_ContextEventListenerUserData, CONTEXT_RESTORED);
        }
    }

    void UpdateResourceReload(HRenderContext context, float dt)
    {
        ResourceReloadState* state = context->m_ResourceReload;
        if (state == 0)
        {
            return;
        }

        DM_PROFILE("UpdateResourceReload");

        if (!state->m_Job)
        {
            BeginResourceReload(context, state);
        }

        const uint64_t budget_us = 4000; // ~4 ms/frame to keep a single-threaded (HTML5) page responsive
        uint32_t done;
        uint32_t total;
        const bool finished = dmResource::UpdateReloadJob(state->m_Job, budget_us, &done, &total);

        if (state->m_ProgressCallback)
        {
            InvokeReloadProgress(state->m_ProgressCallback, done, total);
        }

        if (finished)
        {
            // Context-owned graphics state was already restored in StartResourceReload (it must
            // precede the resource re-uploads); every GPU object is back now, so resume rendering.
            context->m_RenderPauseReasons &= ~RENDER_PAUSE_REASON_CONTEXT_LOST;

            dmScript::LuaCallbackInfo* finish   = state->m_FinishCallback;
            dmScript::LuaCallbackInfo* progress = state->m_ProgressCallback;

            // Clear state before invoking the finish callback so it may start another reload if desired.
            context->m_ResourceReload = 0;
            dmResource::DeleteReloadJob(state->m_Job);
            delete state;

            InvokeReloadFinish(finish);

            if (finish)
            {
                dmScript::DestroyCallback(finish);
            }
            if (progress)
            {
                dmScript::DestroyCallback(progress);
            }
        }
    }

    void SetupContextEventCallback(void* context, ContextEventCallback callback)
    {
        PlatformSetupContextEventCallback(context, callback);
    }

    static void SetContextLost(RenderContext* render_context, bool lost)
    {
        dmAtomicStoreRelease32(&render_context->m_IsContextLost, lost ? 1 : 0);
        dmGraphics::SetContextLost(render_context->m_GraphicsContext, lost);
        if (render_context->m_GraphicsService)
        {
            SetGraphicsServiceContextLost(render_context->m_GraphicsService, lost);
        }
    }

    void OnContextEvent(void* context, RenderContextEvent event_type)
    {
        RenderContext* render_context = (RenderContext*)context;
        if (event_type == dmRender::CONTEXT_LOST)
        {
            SetContextLost(render_context, true);

            // A reload in flight recreates into the lost context; the restore starts a new one.
            CancelResourceReload(render_context);
            render_context->m_RenderPauseReasons |= RENDER_PAUSE_REASON_CONTEXT_LOST;
            dmGraphics::InvalidateGraphicsHandles(render_context->m_GraphicsContext);
            // A loss before the reload of the previous restore began repeats nothing to the native listener
            if (render_context->m_ContextEventListener && !render_context->m_ContextLostNotified)
            {
                render_context->m_ContextEventListener(render_context->m_ContextEventListenerUserData, CONTEXT_LOST);
            }
            render_context->m_ContextLostNotified = 1;
            // NOTE: the matching CONTEXT_RESTORED is dispatched when the reload begins, once the
            // context is actually safe to use again, not at the raw platform restore event.
        }
        else if (event_type == dmRender::CONTEXT_RESTORED)
        {
            if (dmAtomicLoadAcquire32(&render_context->m_IsContextLost))
            {
                // Updates keep running while the context is lost, and objects created or uploaded then
                // got names of the lost context (WebGL hands out invalidated objects). Drop them too, so
                // they are created again on the restored context.
                dmGraphics::InvalidateGraphicsHandles(render_context->m_GraphicsContext);
            }

            // Allow resource rebuilding before drawing is explicitly resumed.
            SetContextLost(render_context, false);
        }

        if (render_context->m_Recording.m_CallbackInfo != 0x0)
        {
            dmScript::LuaCallbackInfo* cbk = render_context->m_Recording.m_CallbackInfo;
            if (!dmScript::IsCallbackValid(cbk))
            {
                return;
            }

            lua_State* L = dmScript::GetCallbackLuaContext(cbk);
            DM_LUA_STACK_CHECK(L, 0);

            if (!dmScript::SetupCallback(cbk))
            {
                return;
            }

            lua_pushinteger(L, event_type);
            int ret = dmScript::PCall(L, 2, 0);
            (void)ret;
            dmScript::TeardownCallback(cbk);
        }
    }

    void UpdateContextEvents(HRenderContext context)
    {
        switch (dmGraphics::PollContextEvent(context->m_GraphicsContext))
        {
            case dmGraphics::CONTEXT_EVENT_LOST:
            {
                OnContextEvent(context, CONTEXT_LOST);
                break;
            }
            case dmGraphics::CONTEXT_EVENT_RESTORED:
            {
                OnContextEvent(context, CONTEXT_RESTORED);
                break;
            }
            default:
            {
                break;
            }
        }
    }

    void SetRenderContextEventListener(HRenderContext context, RenderContextEventListener listener, void* user_data)
    {
        context->m_ContextEventListener = listener;
        context->m_ContextEventListenerUserData = user_data;
    }

    uint32_t GetGraphicsContextVersion(HRenderContext context)
    {
        return context->m_GraphicsContextVersion;
    }

    void SetRenderPause(HRenderContext context, uint8_t is_paused)
    {
        if (is_paused)
        {
            context->m_RenderPauseReasons |= RENDER_PAUSE_REASON_MANUAL;
            return;
        }

        context->m_RenderPauseReasons &= ~RENDER_PAUSE_REASON_MANUAL;
        // Resuming after a restore without render.reload_resources() is still allowed, but not while the context is lost
        if (!dmAtomicLoadAcquire32(&context->m_IsContextLost))
        {
            context->m_RenderPauseReasons &= ~RENDER_PAUSE_REASON_CONTEXT_LOST;
        }
    }

    bool IsRenderPaused(HRenderContext context)
    {
        // A reload in progress pauses too, so that partially reloaded resources are never drawn
        return context->m_RenderPauseReasons != 0 || context->m_ResourceReload != 0;
    }

}
