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

#ifndef DM_RENDER_H
#define DM_RENDER_H

#include <string.h>
#include <stdint.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/render/render.h>
#include <dmsdk/graphics/graphics.h>

#include <dlib/hash.h>
#include <script/script.h>
#include <script/lua_source_ddf.h>
#include <graphics/graphics.h>
#include "render/material_ddf.h"
#include "render_execution.h"

namespace dmRender
{
    // Immutable block data supplied by a render object. Resolved against the effective draw material.
    struct UniformBufferBinding
    {
        dmhash_t                        m_NameHash;
        dmGraphics::HUniformBuffer      m_Buffer;
        dmGraphics::UniformBufferLayout m_Layout;
        uint32_t                        m_Size;
    };

    extern const char* RENDER_SOCKET_NAME;

    static const uint32_t MAX_MATERIAL_TAG_COUNT = 32; // Max tag count per material

    // Keep only declarations to deduplicate symbols in binary
    // Definitions are in render.cpp
    extern const dmhash_t VERTEX_STREAM_POSITION;
    extern const dmhash_t VERTEX_STREAM_NORMAL;
    extern const dmhash_t VERTEX_STREAM_TANGENT;
    extern const dmhash_t VERTEX_STREAM_COLOR;
    extern const dmhash_t VERTEX_STREAM_TEXCOORD0;
    extern const dmhash_t VERTEX_STREAM_TEXCOORD1;
    extern const dmhash_t VERTEX_STREAM_PAGE_INDEX;
    extern const dmhash_t VERTEX_STREAM_WORLD_MATRIX;
    extern const dmhash_t VERTEX_STREAM_NORMAL_MATRIX;
    extern const dmhash_t VERTEX_STREAM_BONE_WEIGHTS;
    extern const dmhash_t VERTEX_STREAM_BONE_INDICES;
    extern const dmhash_t VERTEX_STREAM_ANIMATION_DATA;
    extern const dmhash_t VERTEX_STREAM_TEXTURE_TRANSFORM_2D;
    extern const dmhash_t VERTEX_STREAM_MORPH_TARGET_WEIGHTS;
    extern const dmhash_t SAMPLER_POSE_MATRIX_CACHE;
    extern const dmhash_t SAMPLER_MORPH_TARGETS;
    extern const dmhash_t CONSTANT_MORPH_TARGETS_WEIGHTS;

    typedef struct GraphicsService*         HGraphicsService;
    typedef struct RenderTargetSetup*       HRenderTargetSetup;
    typedef uint64_t                        HRenderType;
    typedef struct RenderScript*            HRenderScript;
    typedef struct RenderScriptInstance*    HRenderScriptInstance;
    typedef struct Predicate*               HPredicate;
    typedef struct ComputeProgram*          HComputeProgram;
    typedef uintptr_t                       HRenderBuffer;
    typedef struct BufferedRenderBuffer*    HBufferedRenderBuffer;
    typedef HOpaqueHandle                   HRenderCamera;
    typedef HOpaqueHandle                   HLightPrototype;
    typedef HOpaqueHandle                   HLightInstance;

    static const uint8_t RENDERLIST_MAX_DISPATCHES         = 255;
    static const uint8_t RENDERLIST_INVALID_DISPATCH       = RENDERLIST_MAX_DISPATCHES;
    static const HRenderType INVALID_RENDER_TYPE_HANDLE    = ~0ULL;
    static const uint32_t INVALID_SAMPLER_UNIT             = 0xffffffff;
    static const uint8_t  INVALID_MATERIAL_ATTRIBUTE_INDEX = 0xff;

    /**
     * Display profiles handle
     */
    typedef struct DisplayProfiles* HDisplayProfiles;

    enum RenderScriptResult
    {
        RENDER_SCRIPT_RESULT_FAILED = -1,
        RENDER_SCRIPT_RESULT_NO_FUNCTION = 0,
        RENDER_SCRIPT_RESULT_OK = 1
    };

    enum RenderResourceType
    {
        RENDER_RESOURCE_TYPE_INVALID       = 0,
        RENDER_RESOURCE_TYPE_MATERIAL      = 1,
        RENDER_RESOURCE_TYPE_RENDER_TARGET = 2,
        RENDER_RESOURCE_TYPE_COMPUTE       = 3,
    };

    enum RenderBufferType
    {
        RENDER_BUFFER_TYPE_VERTEX_BUFFER = 0,
        RENDER_BUFFER_TYPE_INDEX_BUFFER  = 1,
    };

    enum TextAlign
    {
        TEXT_ALIGN_LEFT = 0,
        TEXT_ALIGN_CENTER = 1,
        TEXT_ALIGN_RIGHT = 2
    };

    enum TextVAlign
    {
        TEXT_VALIGN_TOP = 0,
        TEXT_VALIGN_MIDDLE = 1,
        TEXT_VALIGN_BOTTOM = 2
    };

    enum RenderContextEvent
    {
        CONTEXT_LOST = 0,
        CONTEXT_RESTORED = 1
    };

    enum SortOrder
    {
        SORT_UNSPECIFIED   = 0,
        SORT_BACK_TO_FRONT = 1,
        SORT_FRONT_TO_BACK = 2,
        SORT_NONE          = 3
    };

    enum LightType
    {
        LIGHT_TYPE_DIRECTIONAL = 0,
        LIGHT_TYPE_POINT       = 1,
        LIGHT_TYPE_SPOT        = 2,
        LIGHT_TYPE_AMBIENT     = 3,
    };

    // NOTE: These enum values are duplicated in gamesys camera DDF (camera_ddf.proto)
    // Don't forget to change dmGamesysDDF::OrthoZoomMode if you change here
    enum OrthoZoomMode
    {
        ORTHO_MODE_FIXED        = 0,
        ORTHO_MODE_AUTO_FIT     = 1,
        ORTHO_MODE_AUTO_COVER   = 2,
    };

    struct Predicate
    {
        static const uint32_t MAX_TAG_COUNT = 32;
        dmhash_t m_Tags[MAX_TAG_COUNT];
        uint32_t m_TagCount;
    };

    struct Constant
    {
        dmVMath::Vector4*                       m_Values;
        dmhash_t                                m_NameHash;
        dmRenderDDF::MaterialDesc::ConstantType m_Type;         // TODO: Make this a uint16_t as well
        dmGraphics::HUniformLocation            m_Location;     // Vulkan encodes vs/fs location in the lower/upper bits
        uint16_t                                m_NumValues:15;
        uint16_t                                m_AllocatedValues:1; // If set, this constant owns the actual values

        Constant();
        Constant(dmhash_t name_hash, dmGraphics::HUniformLocation location);
    };

    struct RenderConstant
    {
        HConstant  m_Constant;
        dmhash_t   m_ElementIdsName[4];
    };

    struct RenderContextParams
    {
        RenderContextParams();

        dmScript::HContext              m_ScriptContext;
        HFontMap                        m_SystemFontMap;
        void*                           m_ShaderProgramDesc;
        /// Optional caller-owned service for this graphics context; currently inline only.
        /// Its execution context is borrowed and must outlive this renderer.
        HGraphicsService                m_GraphicsService;
        uint32_t                        m_MaxRenderTypes;
        uint32_t                        m_MaxInstances;
        uint32_t                        m_MaxRenderTargets;
        uint32_t                        m_ShaderProgramDescSize;
        uint32_t                        m_MaxCharacters;
        uint32_t                        m_MaxBatches;
        /// Curve bands per axis for vector font glyphs, 1-32. Defaults to 8.
        uint32_t                        m_VectorFontBands;
        uint32_t                        m_CommandBufferSize;
        /// Max debug vertex count
        /// NOTE: This is per debug-type and not the total sum
        uint32_t                        m_MaxDebugVertexCount;
        /// Enable GPU culling and indirect draws for eligible model instances.
        /// Unsupported contexts retain CPU culling and direct draws.
        uint8_t                         m_GpuDrivenInstancingEnabled : 1;
        /// Request threaded rendering. Defaults to false; subject to renderer capabilities.
        uint8_t                         m_UseThread : 1;
    };

    // True when this context has initialized the GPU culling program.
    bool IsGpuIndirectSupported(HRenderContext context);

    // Components declare geometry/layout eligibility. The renderer additionally
    // checks the current draw's material override and the item's bounds.
    void SetRenderItemGpuDriven(HRenderContext context, HRenderItem item, bool eligible);

    // True when the current pass can cull and draw this item on the GPU.
    bool IsRenderItemGpuDriven(HRenderContext context, HRenderItem item);

    // Byte stride and offsets in the instance stream. An absent matrix has offset -1.
    struct InstanceTransformLayout
    {
        uint32_t m_Stride;
        int32_t  m_WorldOffset;
        int32_t  m_NormalOffset;
        uint32_t m_NormalDimension; // 3 or 4 for a tightly packed normal matrix, 0 when absent.
    };

    // Resolve the packed instance stream for CPU and GPU draws. Only the CPU
    // writer can supply animation data, indicated by a nonnegative offset.
    bool GetMaterialInstanceTransformLayout(HMaterial material, InstanceTransformLayout* layout, int32_t* animation_offset);

    // Submits compatible, GPU-eligible persistent instances at vertex binding 1.
    // Slots are borrowed only during this call. Compaction buffers are reused per
    // draw and released with the render context. Storage-buffer failures fall back
    // to CPU culling and conventional instancing with the supplied layout.
    Result AddToRender(HRenderContext context, RenderObject* object, const uint32_t* slots, uint32_t count,
                       const InstanceTransformLayout& layout);

    struct RenderCameraData
    {
        dmVMath::Vector4 m_Viewport;
        float            m_AspectRatio;
        float            m_Fov;
        float            m_NearZ;
        float            m_FarZ;
        float            m_OrthographicZoom;
        // These bitfields are packed into a single byte
        uint8_t          m_AutoAspectRatio        : 1;
        uint8_t          m_OrthographicProjection : 1;
        uint8_t          m_OrthographicMode   : 2; // dmRender::OrthoZoomMode
    };

    struct MaterialProgramAttributeInfo
    {
        dmhash_t                               m_AttributeNameHash;
        const dmGraphics::VertexAttributeInfo* m_Attribute;
        const uint8_t*                         m_ValuePtr;
        dmhash_t                               m_ElementIds[4];
        uint32_t                               m_ElementIndex;
    };

    struct LightPrototypeParams
    {
        LightPrototypeParams();

        LightType        m_Type;
        dmVMath::Vector4 m_Color;
        float            m_Intensity;
        float            m_Range;
        float            m_InnerConeAngle;
        float            m_OuterConeAngle;
    };

    struct SamplerInfo
    {
        dmhash_t                     m_NameHash;
        dmGraphics::TextureType      m_TextureType;
        dmGraphics::HUniformLocation m_Location;
        dmGraphics::TextureWrap      m_UWrap;
        dmGraphics::TextureWrap      m_VWrap;
        dmGraphics::TextureWrap      m_WWrap;
        dmGraphics::TextureFilter    m_MinFilter;
        dmGraphics::TextureFilter    m_MagFilter;
        float                        m_MaxAnisotropy;
    };

    /**
     * Create a context with core tables, defaults, the @render socket and an owned graphics
     * service. It can be registered and used for native setup before Lua/gamesys exist.
     * Drawing and render-script calls require InitializeRenderer. The graphics context
     * must outlive this context. Unsupported execution modes log an error and return null.
     */
    HRenderContext NewRenderContext(dmGraphics::HContext graphics_context, const RenderContextParams& params, ExecutionMode mode, bool run_while_iconified);

    /**
     * Initialize Lua bindings, text and debug drawing once on the game owner. Uses the
     * script, text and debug parameters; core limits and execution are set at creation.
     * Preserves native registrations, messages and settings already stored in the context.
     */
    void InitializeRenderer(HRenderContext render_context, const RenderContextParams& params);

    /** Whether renderer subsystems are initialized, not whether the context exists. */
    bool IsRendererInitialized(HRenderContext render_context);

    /**
     * Create and initialize renderer state in one call. Borrow execution from m_GraphicsService
     * when supplied; otherwise create a local execution context. The current
     * integration is inline-only; unsupported modes log a diagnostic and return null
     * before initializing renderer state.
     */
    HRenderContext NewRenderContext(dmGraphics::HContext graphics_context, const RenderContextParams& params);

    /**
     * Set window dimensions for camera calculations without resizing the platform window.
     * Camera calculations retain the last complete positive size, including when no cameras exist.
     */
    void SetCameraWindowSize(HRenderContext render_context, uint32_t width, uint32_t height);

    /**
     * Drain owned graphics work and release drawing/Lua state while Lua is alive.
     * Component lifetimes and frame queues must already be shut down. The graphics
     * service and core context remain available for cleanup. Safe before initialization.
     */
    void FinalizeRenderer(HRenderContext render_context, dmScript::HContext script_context);

    /**
     * Finalize if needed, then delete core state and the owned graphics service/execution.
     * Call after resource and callback owners have finished submitting cleanup work.
     * Pass null for script_context if already finalized or never initialized.
     */
    Result DeleteRenderContext(HRenderContext render_context, dmScript::HContext script_context);

    /**
     * Borrow execution state for internal frame-queue and component-bridge setup.
     * The graphics service or render context owns its lifetime; callers must not delete it.
     * @param render_context Render context owning execution state
     * @return Borrowed execution context
     */
    HRenderExecution GetRenderExecution(HRenderContext render_context);

    /** Borrow the graphics service, or null for standalone contexts without a service. */
    HGraphicsService GetGraphicsService(HRenderContext render_context);

    /**
     * Whether the graphics context is usable and window policy allows graphics work.
     * Pausing drawing alone does not block graphics work.
     */
    bool CanExecuteGraphics(HRenderContext render_context);

    /**
     * Process graphics requests and deliver completion callbacks on the game owner.
     * Also called during resource loading and when no frame is rendered.
     */
    void UpdateGraphicsService(HRenderContext render_context);

    /**
     * Finish outstanding graphics requests and deliver their completion callbacks.
     * Keep callback data alive until this returns. Normally leaves the service open.
     * If graphics is suspended or the context is lost, stop accepting work and
     * cancel queued requests instead.
     * Null contexts and contexts borrowing a service do nothing.
     * Callers that supply a borrowed service are responsible for draining it.
     * Does not wait for GPU completion.
     */
    void DrainGraphicsService(HRenderContext render_context);

    dmScript::HContext GetScriptContext(HRenderContext render_context);

    /**
     * Save a dispatch position while building an inline list. A captured renderer
     * can fill this position later without changing the order of equal-depth draws.
     */
    HRenderListDispatch ReserveRenderListDispatch(HRenderContext context);

    /**
     * Submit at a reserved position, or append when reserved is RENDERLIST_INVALID_DISPATCH.
     * Captured items can use their user data as the submission order within each
     * material tag group when their storage slots do not reflect that order.
     */
    void SubmitRenderListDispatchWithOrder(HRenderContext context, HRenderItemDispatch dispatch, HRenderListDispatch reserved, bool order_by_user_data);

    /**
     * Order items with identical sort keys by user data within the current batch.
     * This keeps draw order independent of the slots used to store render items.
     */
    void SortRenderListBatchByUserData(const RenderListDispatchParams& params);

    /**
     * Enable a captured render item and update its sort keys, user data and transform.
     * Returns true when the item was disabled or moved and needs fresh bounds.
     * Callers must also refresh bounds when the local geometry changes.
     */
    bool UpdateRenderItem(HRenderContext context, HRenderItem item, const dmVMath::Matrix4& world_transform, uint32_t tag_list_key, uint32_t batch_key, uint64_t user_data);

    void RenderListBegin(HRenderContext render_context);
    void RenderListEnd(HRenderContext render_context);

    void SetSystemFontMap(HRenderContext render_context, HFontMap font_map);

    dmGraphics::HContext GetGraphicsContext(HRenderContext render_context);

    const dmVMath::Matrix4& GetViewProjectionMatrix(HRenderContext render_context);
    dmVMath::Matrix4 GetNormalMatrix(HRenderContext render_context, const dmVMath::Matrix4& world_matrix);

    void SetViewMatrix(HRenderContext render_context, const dmVMath::Matrix4& view);
    void SetProjectionMatrix(HRenderContext render_context, const dmVMath::Matrix4& projection);

    // Begin inline frame preparation by setting recording/execution time and delta-time
    // (in seconds) and resetting per-frame renderer state such as submitted lights.
    void BeginFrame(HRenderContext render_context, float time, float dt);

    HMaterial GetContextMaterial(HRenderContext render_context);

    Result ClearRenderObjects(HRenderContext context);

    // Takes the contents of the render list, sorts by view and inserts all the objects in the
    // render list, unless they already are in place from a previous call.
    Result DrawRenderList(HRenderContext context, HPredicate predicate, HNamedConstantBuffer constant_buffer, const FrustumOptions* frustum_options, SortOrder sort_order);

    Result Draw(HRenderContext context, HPredicate predicate, HNamedConstantBuffer constant_buffer);
    Result DrawDebug3d(HRenderContext context, const FrustumOptions* frustum_options);

    void SetRenderPause(HRenderContext context, uint8_t is_paused);
    bool IsRenderPaused(HRenderContext context);

    /**
     * Native listener for graphics context loss/restore, used by the engine to forward the events
     * to extensions. CONTEXT_LOST is dispatched right after rendering has been paused and the
     * graphics handles invalidated. CONTEXT_RESTORED is dispatched at the point where the context
     * is safe to use again — after the context-level objects (extensions, VAO, render targets)
     * have been recreated at the start of a resource reload — NOT at the raw platform restore
     * event (the GPU objects are still dead there). The two events alternate: a loss before the reload of the
     * previous restore began is not reported again, and a reload without a loss reports no restore.
     */
    typedef void (*RenderContextEventListener)(void* user_data, RenderContextEvent event);
    void SetRenderContextEventListener(HRenderContext context, RenderContextEventListener listener, void* user_data);

    /**
     * Get the version of the graphics context. It changes once when a lost context can be used again, just before the
     * listener gets CONTEXT_RESTORED, and not for a reload without a loss. GPU data uploaded only when its source
     * changes must be uploaded again when the version differs from the one it was uploaded with.
     */
    uint32_t GetGraphicsContextVersion(HRenderContext context);

    /**
     * Start recreating, in chunks across frames, all GPU resources that were created from resource
     * files (textures, shaders, buffers, meshes, render targets). Intended to be called from a render
     * script after a graphics context has been restored (e.g. WebGL context restore on HTML5).
     * The reload is only queued here; its GPU work begins in the next UpdateResourceReload.
     * The two callbacks are owned by the render context until the reload finishes:
     *   - finish_callback(self) is invoked once when all resources have been recreated.
     *   - progress_callback(self, done, total) is invoked each frame with the running progress (optional, may be 0).
     * Rendering stays paused until the reload completes, at which point it is automatically un-paused.
     * A context loss cancels a reload in flight without invoking its callbacks.
     * @return true if the reload was started, false if one is already in flight or the context is
     * lost and not yet restored.
     */
    bool StartResourceReload(HRenderContext context, dmScript::LuaCallbackInfo* finish_callback, dmScript::LuaCallbackInfo* progress_callback);

    /**
     * Advances an in-flight resource reload by one chunk (bounded by a per-frame time budget). Safe to
     * call every frame regardless of state; it is a no-op when no reload is in flight. Must be driven
     * even while rendering is paused (i.e. from the main loop, outside the normal render update).
     */
    void UpdateResourceReload(HRenderContext context, float dt);

    /**
     * Forwards a context loss or restore detected by the graphics adapter itself (e.g. a lost WebGPU
     * device) like the platform context events. Must be called every frame, also while paused.
     */
    void UpdateContextEvents(HRenderContext context);

    /**
     * Render debug square. The upper left corner of the screen is (-1,-1) and the bottom right is (1,1).
     * @param context Render context handle
     * @param x0 x coordinate of the left edge of the square
     * @param y0 y coordinate of the upper edge of the square
     * @param x1 x coordinate of the right edge of the square
     * @param y1 y coordinate of the bottom edge of the square
     * @param color Color
     */
    void Square2d(HRenderContext context, float x0, float y0, float x1, float y1, dmVMath::Vector4 color);

    /**
     * Maps screen coordinates to a world-space point along the pixel ray.
     * The mapping is viewport-aware and woks for both perspective and orthographic cameras.
     *
     * z is interpreted as view depth in world units measured from the camera plane,
     * along the camera forward axis. The returned point lies on the ray passing through
     * (screen_x, screen_y) at the specified view depth. The point is guaranteed to be
     * inside the camera frustum only if z is between the camera near and far planes.
     *
     * @param render_context Render context handle
     * @param camera         Camera handle
     * @param screen_x       X coordinate in window pixels
     * @param screen_y       Y coordinate in window pixels
     * @param z              View depth in world units from the camera plane
     * @param out_world      Output world-space position
     * @return Result        RESULT_OK on success, error otherwise
     */
    Result CameraScreenToWorld(HRenderContext render_context, HRenderCamera camera, float screen_x, float screen_y, float z, dmVMath::Vector3* out_world);

    /**
     * Maps a world-space position to screen coordinates.
     * The mapping is viewport-aware and works for both perspective and orthographic cameras.
     *
     * Returns screen-space X and Y in window pixels and Z as the view depth in world units
     * measured from the camera plane along the camera forward axis. The value of Z can be
     * used with CameraScreenToWorld to reconstruct the world position on the same pixel ray.
     *
     * @param render_context Render context handle
     * @param camera         Camera handle
     * @param world          World-space position
     * @param out_screen     Output screen-space position (x,y in pixels, z is view depth)
     * @return Result        RESULT_OK on success, error otherwise
     */
    Result CameraWorldToScreen(HRenderContext render_context, HRenderCamera camera, const dmVMath::Vector3& world, dmVMath::Vector3* out_screen);

    /**
     * Render debug triangle in world space.
     * @param context Render context handle
     * @param vertices Vertices of the triangle, CW winding
     * @param color Color
     */
    void Triangle3d(HRenderContext context, dmVMath::Point3 vertices[3], dmVMath::Vector4 color);

    /**
     * Render debug line. The upper left corner of the screen is (-1,-1) and the bottom right is (1,1).
     * @param context Render context handle
     * @param x0 x coordinate of the start of the line
     * @param y0 y coordinate of the start of the line
     * @param x1 x coordinate of the end of the line
     * @param y1 y coordinate of the end of the line
     * @param color0 Color of the start of the line
     * @param color1 Color of the end of the line
     */
    void Line2D(HRenderContext context, float x0, float y0, float x1, float y1, dmVMath::Vector4 color0, dmVMath::Vector4 color1);

    /**
     * Line3D Render debug line
     * @param context Render context handle
     * @param start Start point
     * @param end End point
     * @param color Color
     */
    void Line3D(HRenderContext context, dmVMath::Point3 start, dmVMath::Point3 end, dmVMath::Vector4 start_color, dmVMath::Vector4 end_color);

    HRenderScript   NewRenderScript(HRenderContext render_context, dmLuaDDF::LuaSource *source);

    bool            ReloadRenderScript(HRenderContext render_context, HRenderScript render_script, dmLuaDDF::LuaSource *source);

    void            DeleteRenderScript(HRenderContext render_context, HRenderScript render_script);

    HRenderScriptInstance   NewRenderScriptInstance(HRenderContext render_context, HRenderScript render_script);
    void                    DeleteRenderScriptInstance(HRenderScriptInstance render_script_instance);
    void                    SetRenderScriptInstanceRenderScript(HRenderScriptInstance render_script_instance, HRenderScript render_script);

    void                    AddRenderScriptInstanceRenderResource(HRenderScriptInstance render_script_instance, const char* name, uint64_t resource, RenderResourceType type);
    void                    ClearRenderScriptInstanceRenderResources(HRenderScriptInstance render_script_instance);

    RenderScriptResult      InitRenderScriptInstance(HRenderScriptInstance render_script_instance);
    RenderScriptResult      DispatchRenderScriptInstance(HRenderScriptInstance render_script_instance);
    RenderScriptResult      UpdateRenderScriptInstance(HRenderScriptInstance render_script_instance, float dt);
    void                    OnReloadRenderScriptInstance(HRenderScriptInstance render_script_instance);

    // Material
    uint32_t                        GetMaterialVertexLayoutVersion(HMaterial material);
    // Replace program-dependent state while preserving handles already recorded in render commands.
    bool                            ReloadMaterial(HMaterial material, dmGraphics::HProgram program);
    dmGraphics::HProgram            GetMaterialProgram(HMaterial material);
    void                            SetMaterialProgramConstantType(HMaterial material, dmhash_t name_hash, dmRenderDDF::MaterialDesc::ConstantType type);
    bool                            GetMaterialProgramConstant(HMaterial, dmhash_t name_hash, HConstant& out_value);

    Result                          SetConstantValuesRef(HConstant constant, dmVMath::Vector4* values, uint32_t num_values);
    bool                            GetSamplerInfo(HSampler sampler, SamplerInfo* info);

    dmGraphics::HVertexDeclaration  GetVertexDeclaration(HMaterial material);
    dmGraphics::HVertexDeclaration  GetVertexDeclaration(HMaterial material, dmGraphics::VertexStepFunction step_function);
    bool                            GetMaterialProgramAttributeInfo(HMaterial material, dmhash_t name_hash, MaterialProgramAttributeInfo& info);
    void                            GetMaterialProgramAttributes(HMaterial material, const dmGraphics::VertexAttributeInfo** attributes, uint32_t* attribute_count);
    void                            GetMaterialProgramAttributeValues(HMaterial material, uint32_t index, const uint8_t** value_ptr, uint32_t* num_values);
    void                            SetMaterialProgramAttributes(HMaterial material, const dmGraphics::VertexAttribute* attributes, uint32_t attributes_count);
    void                            GetMaterialProgramAttributeMetadata(HMaterial material, dmGraphics::VertexAttributeInfoMetadata* metadata);
    void                            GetMaterialProgramVertexAttributeInfos(HMaterial material, const dmGraphics::VertexAttributeInfo** attribute_infos, uint32_t* num_attribute_infos);
    uint8_t                         GetMaterialAttributeIndex(HMaterial material, dmhash_t name_hash);
    bool                            GetMaterialHasSkinnedAttributes(HMaterial material);
    bool                            GetMaterialHasSkinnedMatrixCache(HMaterial material);
    bool                            GetMaterialHasMorphTargetsSampler(HMaterial material);
    bool                            GetMaterialHasMorphTargetWeightsAttribute(HMaterial material);
    // Checks the instance inputs and constants for both model materials and
    // render-script overrides. The caller checks vertex data sharing separately.
    bool                            CanUseGpuInstanceMaterial(HMaterial material);

    // Compute
    HComputeProgram                 NewComputeProgram(HRenderContext render_context, dmGraphics::HProgram program);
    void                            DeleteComputeProgram(dmRender::HRenderContext render_context, HComputeProgram program);
    HSampler                        GetComputeProgramSampler(HComputeProgram program, uint32_t unit);
    HRenderContext                  GetProgramRenderContext(HComputeProgram program);
    dmGraphics::HProgram            GetComputeProgram(HComputeProgram program);
    uint32_t                        GetComputeProgramConstantCount(HComputeProgram program);
    bool                            GetComputeProgramConstantNameHash(HComputeProgram program, uint32_t index, dmhash_t* out_name_hash);
    void                            SetComputeProgramConstant(HComputeProgram compute_program, dmhash_t name_hash, dmVMath::Vector4* values, uint32_t count);
    void                            SetComputeProgramConstantType(HComputeProgram compute_program, dmhash_t name_hash, dmRenderDDF::MaterialDesc::ConstantType type);
    bool                            SetComputeProgramSampler(HComputeProgram compute_program, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy);
    bool                            SetComputeProgramSampler(HComputeProgram compute_program, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureWrap w_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy);
    uint32_t                        GetComputeProgramSamplerUnit(HComputeProgram compute_program, dmhash_t name_hash);
    bool                            GetComputeProgramConstant(HComputeProgram compute_program, dmhash_t name_hash, HConstant& out_value);

    /** Retrieve info about a hash related to a program constant
     * The function checks if the hash matches a constant or any element of it.
     * In the former case, the available element ids are returned.
     * In the latter, the index of the element is returned (~0u otherwise).
     * @param material Material to search for constants
     * @param name_hash Hash of the constant name or element id
     * @param out_constant_id Hash of the constant name
     * @param out_element_ids List of 4 element ids, only set if the hash matched a constant
     * @param out_element_index Set if the hash matched an element
     * @return True if a constant or element was found
     */
    bool                            GetMaterialProgramConstantInfo(HMaterial material, dmhash_t name_hash, dmhash_t* out_constant_id, dmhash_t* out_element_ids[4], uint32_t* out_element_index, uint16_t* out_num_components);

    void                            SetMaterialProgramConstant(HMaterial material, dmhash_t name_hash, dmVMath::Vector4* constant, uint32_t count);
    dmGraphics::HUniformLocation    GetMaterialConstantLocation(HMaterial material, dmhash_t name_hash);
    uint32_t                        GetMaterialConstantCount(HMaterial material);
    bool                            GetMaterialConstantNameHash(HMaterial material, uint32_t index, dmhash_t* out_name_hash);
    bool                            SetMaterialSampler(HMaterial material, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy);
    bool                            SetMaterialSampler(HMaterial material, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureWrap w_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy);
    HRenderContext                  GetMaterialRenderContext(HMaterial material);
    void                            SetMaterialVertexSpace(HMaterial material, dmRenderDDF::MaterialDesc::VertexSpace vertex_space);

    void                            ApplyNamedConstantBuffer(dmRender::HRenderContext render_context, HMaterial material, HNamedConstantBuffer buffer, const RenderObject* render_object);
    void                            ApplyNamedConstantBuffer(dmRender::HRenderContext render_context, HComputeProgram program, HNamedConstantBuffer buffer);

    HPredicate                      NewPredicate();
    void                            DeletePredicate(HPredicate predicate);
    Result                          AddPredicateTag(HPredicate predicate, dmhash_t tag);

    HConstant                       NewConstant(dmhash_t name_hash);

    /** PBR properties
     *
     */
    void SetMaterialPBRParameters(HMaterial material, const dmRenderDDF::MaterialDesc::PbrParameters* parameters);
    void GetMaterialPBRParameters(HMaterial material, dmRenderDDF::MaterialDesc::PbrParameters* parameters);

    /** Buffered render buffers
     * A render buffer is a thin wrapper around vertex and index buffers that, depending on graphics context,
     * can allocate more backing storage if needed. E.g for Vulkan and vendor adapters, we cannot reuse the same
     * vertex buffer during one scene since we will rewrite the data from the previous draw call during the frame.
     *
     * A typical usage scenario will look like this:
     * // During a frame
     * HRenderBuffer draw_call_1 = AddRenderBuffer(ctx, buffer);
     * HRenderBuffer draw_call_2 = AddRenderBuffer(ctx, buffer);
     * ...
     *
     * // After all draw calls have been submitted
     * TrimBuffer(ctx, buffer);
     * RewindBuffer(ctx, buffer);
     *
     * Note on trimming and rewind:
     * Trimming the buffer means that we will resize the buffer count to
     * however many internal render buffers were used since last Rewind call.
     * This can be used to reduce the amount of unused buffers between consecutive calls,
     * as well as to avoid excessive buffer allocations between frames.
     * Rewinding the buffer means that we set the buffer index to the head of the buffer list,
     * to prepare for setting data to the beginning of the buffer list again.
     */
    HBufferedRenderBuffer           NewBufferedRenderBuffer(HRenderContext render_context, RenderBufferType type);
    void                            DeleteBufferedRenderBuffer(HRenderContext render_context, HBufferedRenderBuffer buffer);
    HRenderBuffer                   AddRenderBuffer(HRenderContext render_context, HBufferedRenderBuffer buffer);
    HRenderBuffer                   GetBuffer(HRenderContext render_context, HBufferedRenderBuffer buffer);
    int32_t                         GetBufferIndex(HRenderContext render_context, HBufferedRenderBuffer buffer);
    void                            SetBufferData(HRenderContext render_context, HBufferedRenderBuffer buffer, uint32_t size, void* data, dmGraphics::BufferUsage buffer_usage);
    void                            SetBufferSubData(HRenderContext render_context, HBufferedRenderBuffer buffer, uint32_t offset, uint32_t size, void* data);
    void                            TrimBuffer(HRenderContext render_context, HBufferedRenderBuffer buffer);
    void                            RewindBuffer(HRenderContext render_context, HBufferedRenderBuffer buffer);

    /** Render cameras
     * A render camera is a wrapper around common camera properties such as fov, near and far planes, viewport and aspect ratio.
     * Within the engine, the render cameras are "owned" by the renderer, but they can be manipulated elsewhere.
     * The render script can set current camera used for rendering by using render.set_camera(...), which will automatically
     * take precedence over the view and projection matrices set by render.set_view() and render.set_projection().
     */
    HRenderCamera                   NewRenderCamera(HRenderContext context);
    void                            DeleteRenderCamera(HRenderContext context, HRenderCamera camera);
    void                            SetRenderCameraURL(HRenderContext render_context, HRenderCamera camera, const dmMessage::URL* camera_url);
    void                            GetRenderCameraView(HRenderContext render_context, HRenderCamera camera, dmVMath::Matrix4* mtx);
    void                            GetRenderCameraProjection(HRenderContext render_context, HRenderCamera camera, dmVMath::Matrix4* mtx);
    void                            SetRenderCameraData(HRenderContext render_context, HRenderCamera camera, const RenderCameraData* data);
    void                            GetRenderCameraData(HRenderContext render_context, HRenderCamera camera, RenderCameraData* data);
    void                            SetRenderCameraEnabled(HRenderContext render_context, HRenderCamera camera, bool value);
    void                            UpdateRenderCamera(HRenderContext render_context, HRenderCamera camera, const dmVMath::Point3* position, const dmVMath::Quat* rotation);
    float                           GetRenderCameraEffectiveAspectRatio(HRenderContext render_context, HRenderCamera camera);
    float                           GetRenderCameraOrthographicAutoZoom(HRenderContext render_context, HRenderCamera camera);

    /** Lights
     * A light prototype is essentially the data that represents the light and has a set of basic parameters,
     * such as color, range and whatnot. A light 'instance' on the other hand is what exists in the game world,
     * and is the basis for what's being written into the light buffer. It has a position and a rotation (direction),
     * and in the future it is likely that a light instance can override certain parameters of the light prototype.
     * A light prototype can be used across many light instances, and must live as long as the lights live.
     * Instance data persists between frames; SubmitLightInstance selects which instances participate in the
     * current frame's light buffer.
     *
     * Programs opt in to the engine-owned light UBO by declaring this exact std140 layout:
     *
     * struct Light {
     *     vec4 position;
     *     vec4 color;
     *     vec4 direction_range;
     *     vec4 params;
     * };
     * uniform LightBuffer {
     *     vec4 light_info;
     *     Light lights[MAX_LIGHT_COUNT];
     * };
     *
     * light_info.xyz contains accumulated ambient color and light_info.w contains the number of
     * non-ambient lights in the engine-owned buffer. Programs must clamp this count to their
     * declared array capacity before indexing lights, for example:
     *
     * int light_count = min(int(light_info.w), MAX_LIGHT_COUNT);
     *
     * Light data is in world space. params contains type, intensity, inner cone angle, and outer
     * cone angle. Cone angles are in radians and type is 0 for directional, 1 for point, and 2 for
     * spot lights. Entry order is unspecified. The renderer binds the block automatically for
     * graphics and compute programs.
     */
    HLightPrototype NewLightPrototype(HRenderContext render_context, const LightPrototypeParams& params);
    void            SetLightPrototype(HRenderContext render_context, HLightPrototype light_prototype, const LightPrototypeParams& params);
    void            DeleteLightPrototype(HRenderContext render_context, HLightPrototype light_prototype);
    LightType       GetLightType(HRenderContext render_context, HLightPrototype light_prototype);
    dmVMath::Vector4 GetLightColor(HRenderContext render_context, HLightPrototype light_prototype);
    float           GetLightIntensity(HRenderContext render_context, HLightPrototype light_prototype);
    HLightInstance  NewLightInstance(HRenderContext render_context, HLightPrototype light_prototype);
    void            DeleteLightInstance(HRenderContext render_context, HLightInstance light_instance);
    void            SetLightInstance(HRenderContext render_context, HLightInstance light_instance, dmVMath::Point3 position, dmVMath::Quat rotation, float scale);
    void            SubmitLightInstance(HRenderContext render_context, HLightInstance light_instance);
    void            SetLightBufferCount(HRenderContext render_context, uint32_t max_lights);

    static inline dmGraphics::TextureWrap WrapFromDDF(dmRenderDDF::MaterialDesc::WrapMode wrap_mode)
    {
        switch(wrap_mode)
        {
            case dmRenderDDF::MaterialDesc::WRAP_MODE_REPEAT:          return dmGraphics::TEXTURE_WRAP_REPEAT;
            case dmRenderDDF::MaterialDesc::WRAP_MODE_MIRRORED_REPEAT: return dmGraphics::TEXTURE_WRAP_MIRRORED_REPEAT;
            case dmRenderDDF::MaterialDesc::WRAP_MODE_CLAMP_TO_EDGE:   return dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE;
            default:break;
        }
        return dmGraphics::TEXTURE_WRAP_REPEAT;
    }

    static inline dmGraphics::TextureFilter FilterMinFromDDF(dmRenderDDF::MaterialDesc::FilterModeMin min_filter)
    {
        switch(min_filter)
        {
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_NEAREST:                return dmGraphics::TEXTURE_FILTER_NEAREST;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_LINEAR:                 return dmGraphics::TEXTURE_FILTER_LINEAR;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_NEAREST_MIPMAP_NEAREST: return dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_NEAREST_MIPMAP_LINEAR:  return dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_LINEAR_MIPMAP_NEAREST:  return dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_LINEAR_MIPMAP_LINEAR:   return dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MIN_DEFAULT:                return dmGraphics::TEXTURE_FILTER_DEFAULT;
            default:break;
        }
        return dmGraphics::TEXTURE_FILTER_DEFAULT;
    }

    static inline dmGraphics::TextureFilter FilterMagFromDDF(dmRenderDDF::MaterialDesc::FilterModeMag mag_filter)
    {
        switch(mag_filter)
        {
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MAG_NEAREST: return dmGraphics::TEXTURE_FILTER_NEAREST;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MAG_LINEAR:  return dmGraphics::TEXTURE_FILTER_LINEAR;
            case dmRenderDDF::MaterialDesc::FILTER_MODE_MAG_DEFAULT: return dmGraphics::TEXTURE_FILTER_DEFAULT;
            default:break;
        }
        return dmGraphics::TEXTURE_FILTER_DEFAULT;
    }
}

#endif /* DM_RENDER_H */
