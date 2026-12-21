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

#ifndef DM_GRAPHICS_H
#define DM_GRAPHICS_H

#include <stdint.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/graphics/graphics.h>

#include <dlib/hash.h>
#include <dlib/jobsystem.h>
#include <dlib/opaque_handle_container.h>

#include <ddf/ddf.h>
#include <graphics/graphics_ddf.h>

#include <dmsdk/platform/window.h>

namespace dmGraphics
{
    /**
     * Callback function called when the window is requested to close.
     * @param user_data user data that was supplied when opening the window
     * @return whether the window should be closed or not
     */
    typedef bool (*WindowCloseCallback)(void* user_data);

    /**
     * Function used when in the application loop when performing a single iteration.
     * @param user_data user data that will be passed into the method when running the application loop.
     */
    typedef void (*WindowStepMethod)(void* user_data);

    /**
     * Function used to determine whether the application loop should continue running.
     * @param user_data user data used that will be passed into the method when making a determination.
     * @return a non-zero value will indicate that the application should continue running, whereas zero will
     *  lead to the application loop terminating.
     */
    typedef int32_t (*WindowIsRunning)(void* user_data);

    // See documentation in engine.h
    typedef void (*EngineInit)(void* ctx);
    typedef void (*EngineExit)(void* ctx);
    typedef void* (*EngineCreate)(int argc, char** argv);
    typedef void (*EngineDestroy)(void* engine);
    typedef int (*EngineUpdate)(void* engine);
    typedef void (*EngineGetResult)(void* engine, int* run_action, int* exit_code, int* argc, char*** argv);

    // Decorated asset handle with 21 bits meta | 32 bits opaque handle
    // Note: that we can only use a total of 53 bits out of the 64 due to how we expose the handles
    //       to the users via lua: http://lua-users.org/wiki/NumbersTutorial
    typedef uint64_t                HAssetHandle;
    typedef struct UniformBuffer*   HUniformBuffer; // Defined in graphics_private.h
    typedef struct GraphicsAdapter* HGraphicsAdapter;

    const static uint64_t MAX_ASSET_HANDLE_VALUE  = 0x20000000000000-1; // 2^53 - 1
    static const uint8_t  MAX_BUFFER_TYPE_COUNT   = 2 + MAX_BUFFER_COLOR_ATTACHMENTS;

    const static uint8_t DM_GRAPHICS_STATE_WRITE_R   = 0x1;
    const static uint8_t DM_GRAPHICS_STATE_WRITE_G   = 0x2;
    const static uint8_t DM_GRAPHICS_STATE_WRITE_B   = 0x4;
    const static uint8_t DM_GRAPHICS_STATE_WRITE_A   = 0x8;

    // These aliases are resolved before any asset lookup. The window texture is
    // borrowed and only valid for GetTextureInfo and ReadTexture.
    static const HRenderTarget DM_RENDER_TARGET_BACKBUFFER      = 0;
    static const HRenderTarget DM_RENDER_TARGET_CURRENTLY_BOUND = ~(HRenderTarget)0;
    static const HTexture      DM_TEXTURE_BACKBUFFER            = MAX_ASSET_HANDLE_VALUE + 1;

    enum AdapterFamilyPriority
    {
        ADAPTER_FAMILY_PRIORITY_NULL     = 32,
        ADAPTER_FAMILY_PRIORITY_OPENGL   = 2,
        ADAPTER_FAMILY_PRIORITY_OPENGLES = 2,
        ADAPTER_FAMILY_PRIORITY_VULKAN   = 1,
        ADAPTER_FAMILY_PRIORITY_VENDOR   = 0,
        ADAPTER_FAMILY_PRIORITY_WEBGPU   = 0,
        ADAPTER_FAMILY_PRIORITY_DIRECTX  = 0,
        ADAPTER_FAMILY_PRIORITY_METAL    = 0,
    };

    enum AssetType
    {
        ASSET_TYPE_NONE          = 0,
        ASSET_TYPE_TEXTURE       = 1,
        ASSET_TYPE_RENDER_TARGET = 2,
    };

    enum ContextFeature
    {
        CONTEXT_FEATURE_MULTI_TARGET_RENDERING = 0,
        CONTEXT_FEATURE_TEXTURE_ARRAY          = 1,
        CONTEXT_FEATURE_COMPUTE_SHADER         = 2,
        CONTEXT_FEATURE_STORAGE_BUFFER         = 3,
        CONTEXT_FEATURE_VSYNC                  = 4,
        CONTEXT_FEATURE_INSTANCING             = 5,
        CONTEXT_FEATURE_3D_TEXTURES            = 6,
        // ASTC for 2D array textures (paged atlases). Some WebGL/GLES drivers
        // fail array texture ASTC uploads while 2D ASTC works.
        CONTEXT_FEATURE_ASTC_ARRAY_TEXTURES    = 7,
        // GL_MIN/GL_MAX blend equations require GLES3+ or EXT_blend_minmax.
        CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX = 8,
        // BC (S3TC/RGTC/BPTC) for 2D array / 3D textures. WebGL2 forbids these
        // compressed families on array/3D targets while allowing them on 2D.
        CONTEXT_FEATURE_BC_ARRAY_TEXTURES      = 9,
        // Availability for the current surface; query after BeginFrame.
        CONTEXT_FEATURE_BACKBUFFER_READBACK    = 10,
        CONTEXT_FEATURE_UNIFORM_BUFFER         = 11,
        // Compute-written indexed draw arguments and vertex/storage-buffer aliasing.
        CONTEXT_FEATURE_INDIRECT_DRAW          = 12,
        MAX_CONTEXT_FEATURE_COUNT              = 13,
    };

    // Binding family for shader resources in a program.
    enum ShaderResourceBindingFamily
    {
        BINDING_FAMILY_GENERIC        = 0,
        BINDING_FAMILY_UNIFORM_BUFFER = 1,
        BINDING_FAMILY_STORAGE_BUFFER = 2,
        BINDING_FAMILY_TEXTURE        = 3,
    };

    // Caller-owned snapshot request, released with DeleteStorageBufferReadback.
    typedef struct AsyncBufferReadback* HAsyncBufferReadback;

    enum BufferReadbackStatus
    {
        BUFFER_READBACK_PENDING,
        BUFFER_READBACK_READY,
        BUFFER_READBACK_FAILED,
    };

    // Translation table to translate RenderTargetAttachment to BufferType
    struct AttachmentToBufferType
    {
        BufferType m_AttachmentToBufferType[MAX_ATTACHMENT_COUNT];
        AttachmentToBufferType();
    };

    struct GraphicsContextLimits
    {
        // Buffer limits — max bindable range, not the underlying buffer object size.
        uint64_t    m_MaxUniformBufferRange;
        uint64_t    m_MaxStorageBufferRange;

        // Texture limits (max dimension in texels — APIs report a dim, not a count)
        uint32_t    m_MaxTextureSize2D;
        uint32_t    m_MaxTextureSize3D;
        uint32_t    m_MaxTextureSizeCube;
        uint32_t    m_MaxTextureArrayLayers;

        // Framebuffer limits
        uint32_t    m_MaxFramebufferWidth;
        uint32_t    m_MaxFramebufferHeight;
        uint32_t    m_MaxColorAttachments;

        // Per-stage binding limits
        uint32_t    m_MaxSamplersPerStage;
        uint32_t    m_MaxTexturesPerStage;
        uint32_t    m_MaxStorageBuffersPerStage;
        uint32_t    m_MaxVertexAttributes;
        uint32_t    m_MaxVertexBuffers;

        // Compute limits
        uint32_t    m_MaxComputeWorkgroupSizeX;
        uint32_t    m_MaxComputeWorkgroupSizeY;
        uint32_t    m_MaxComputeWorkgroupSizeZ;
        uint32_t    m_MaxComputeWorkgroupInvocations;
        uint32_t    m_MaxComputeSharedMemorySize;
    };

    // Bit positions preserve the serialized SemanticType values. NONE represents generic
    // attributes with no engine semantic; an empty mask is zero.
    // TODO: Consider defining these bitmask flags directly in graphics_ddf.proto's
    // VertexAttribute.SemanticType enum instead of shifting the values at runtime.
    enum VertexAttributeSemanticFlags
    {
        SEMANTIC_FLAG_NONE                  = 1u << VertexAttribute::SEMANTIC_TYPE_NONE,
        SEMANTIC_FLAG_POSITION              = 1u << VertexAttribute::SEMANTIC_TYPE_POSITION,
        SEMANTIC_FLAG_TEXCOORD              = 1u << VertexAttribute::SEMANTIC_TYPE_TEXCOORD,
        SEMANTIC_FLAG_PAGE_INDEX            = 1u << VertexAttribute::SEMANTIC_TYPE_PAGE_INDEX,
        SEMANTIC_FLAG_COLOR                 = 1u << VertexAttribute::SEMANTIC_TYPE_COLOR,
        SEMANTIC_FLAG_NORMAL                = 1u << VertexAttribute::SEMANTIC_TYPE_NORMAL,
        SEMANTIC_FLAG_TANGENT               = 1u << VertexAttribute::SEMANTIC_TYPE_TANGENT,
        SEMANTIC_FLAG_WORLD_MATRIX          = 1u << VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX,
        SEMANTIC_FLAG_NORMAL_MATRIX         = 1u << VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX,
        SEMANTIC_FLAG_BONE_WEIGHTS          = 1u << VertexAttribute::SEMANTIC_TYPE_BONE_WEIGHTS,
        SEMANTIC_FLAG_BONE_INDICES          = 1u << VertexAttribute::SEMANTIC_TYPE_BONE_INDICES,
        SEMANTIC_FLAG_TEXTURE_TRANSFORM_2D  = 1u << VertexAttribute::SEMANTIC_TYPE_TEXTURE_TRANSFORM_2D,
        SEMANTIC_FLAG_MORPH_TARGET_WEIGHTS  = 1u << VertexAttribute::SEMANTIC_TYPE_MORPH_TARGET_WEIGHTS,
    };

    // A more compact version of the dmGraphics::VertexAttribute (i.e the DDF type).
    // Should be used over the protobuf type when possible.
    struct VertexAttributeInfo
    {
        dmhash_t                       m_NameHash;
        VertexAttribute::SemanticType  m_SemanticType;
        VertexAttribute::DataType      m_DataType;
        VertexAttribute::VectorType    m_VectorType;
        dmGraphics::VertexStepFunction m_StepFunction;
        CoordinateSpace                m_CoordinateSpace;
        const uint8_t*                 m_ValuePtr;
        VertexAttribute::VectorType    m_ValueVectorType;
        uint32_t                       m_ElementCount;  // Number of vector/matrix elements (e.g. 1 for a single vec4, 4 for array of 4 vec4s)
        bool                           m_Normalize;
    };

    struct VertexAttributeInfos
    {
        VertexAttributeInfos()
        {
            memset(this, 0, sizeof(*this));
            m_StructSize = sizeof(*this);
        }

        const dmGraphics::VertexAttributeInfo* m_Infos;
        uint32_t                               m_NumInfos;
        uint32_t                               m_VertexStride;
        uint32_t                               m_StructSize;
        uint32_t                               m_SemanticFlags[VERTEX_STEP_FUNCTION_INSTANCE + 1]; // Indexed by VertexStepFunction.
    };

    struct VertexAttributeInfoMetadata
    {
        uint32_t m_HasAttributeWorldPosition      : 1;
        uint32_t m_HasAttributeLocalPosition      : 1;
        uint32_t m_HasAttributeNormal             : 1;
        uint32_t m_HasAttributeTangent            : 1;
        uint32_t m_HasAttributeColor              : 1;
        uint32_t m_HasAttributeTexCoord           : 1;
        uint32_t m_HasAttributePageIndex          : 1;
        uint32_t m_HasAttributeWorldMatrix        : 1;
        uint32_t m_HasAttributeNormalMatrix       : 1;
        uint32_t m_HasAttributeNone               : 1;
        uint32_t m_HasAttributeTextureTransform2D : 1;
        uint32_t m_HasAttributeMorphTargetWeights : 1;
        uint32_t m_SemanticFlags[VERTEX_STEP_FUNCTION_INSTANCE + 1]; // Indexed by VertexStepFunction.
    };

    struct WriteAttributeStreamDesc
    {
        const float** m_Data;
        // Data source vector types corresponding to each data source passed in.
        // The destination vector type is stored in the vertexattribute infos.
        VertexAttribute::VectorType m_VectorType;
        // Number of data "streams" for this attribute
        uint8_t m_StreamCount  : 7;
        // Some streams share the value across the entire mesh (page indices for example).
        // An alternative would be to replicate the data across all vertices in the mesh,
        // which would be cleaner but a bit of a waste. Perhaps it should be configurable by the write params?
        // Assume the data is not global by default
        uint8_t m_IsGlobalData : 1;
    };

    struct WriteAttributeParams
    {
        const VertexAttributeInfos* m_VertexAttributeInfos;
        WriteAttributeStreamDesc    m_WorldMatrix;
        WriteAttributeStreamDesc    m_NormalMatrix;
        WriteAttributeStreamDesc    m_PositionsLocalSpace;
        WriteAttributeStreamDesc    m_PositionsWorldSpace;
        WriteAttributeStreamDesc    m_Normals;
        WriteAttributeStreamDesc    m_Tangents;
        WriteAttributeStreamDesc    m_Colors;
        WriteAttributeStreamDesc    m_TexCoords;
        WriteAttributeStreamDesc    m_PageIndices;
        WriteAttributeStreamDesc    m_TextureTransform2D;
        WriteAttributeStreamDesc    m_MorphTargetWeights;
        VertexStepFunction          m_StepFunction;
    };

    struct VertexDeclaration
    {
        struct Stream
        {
            dmhash_t m_NameHash;
            int16_t  m_Location;
            uint16_t m_Size;
            uint16_t m_Offset;
            uint16_t m_Reserved0;
            Type     m_Type;
            bool     m_Normalize;
            uint8_t  m_Reserved1[3];
        };

        Stream*            m_Streams;
        dmhash_t           m_PipelineHash; // Shader-resolved vertex inputs and step function, set when bound.
        uint16_t           m_StreamCount;
        uint16_t           m_Stride;
        VertexStepFunction m_StepFunction;
        HProgram           m_BoundForProgram;     // OpenGL
        uint32_t           m_ModificationVersion; // OpenGL
    };

    struct Uniform
    {
        char*            m_Name; // Name, e.g "my_member" or "some_struct.my_member"
        dmhash_t         m_NameHash;
        HUniformLocation m_Location;
        Type             m_Type;
        uint32_t         m_Count;
    };

    // The uniform buffer layout is used to validate a uniform buffer
    // with a shader resource binding by comparing the layout hash of
    // the resource binding (i.e a ProgramResourceBinding) with the buffer layout.
    // If the buffer layout differs from the binding, it cannot be used.
    typedef uint32_t UniformBufferLayout;

    struct ShaderResourceType
    {
        union
        {
            ShaderDesc::ShaderDataType m_ShaderType;
            uint32_t                   m_TypeIndex;
        };
        uint8_t m_UseTypeIndex : 1;
    };

    struct ShaderResourceMember
    {
        const char*        m_Name;
        dmhash_t           m_NameHash;
        ShaderResourceType m_Type;
        uint32_t           m_ElementCount;
        uint32_t           m_Offset;
    };

    struct ShaderResourceTypeInfo
    {
        char*                 m_Name;
        dmhash_t              m_NameHash;
        ShaderResourceMember* m_Members;
        uint32_t              m_MemberCount;
    };

    // Read-only reflection owned by the program. Pointer fields remain valid until
    // the program is deleted or ReloadProgram is called, including a failed reload.
    struct UniformBufferBindingInfo
    {
        dmhash_t                      m_NameHash;
        const char*                   m_Name;
        const char*                   m_InstanceName;
        const ShaderResourceTypeInfo* m_Types;
        uint32_t                      m_NumTypes;
        uint32_t                      m_RootTypeIndex;
        uint32_t                      m_Size;
        UniformBufferLayout           m_Layout;
        uint16_t                      m_Set;
        uint16_t                      m_Binding;
    };

    // Look up a uniform block by its reflected block name, not its instance name.
    // The output is unchanged when the block is absent.
    bool GetUniformBufferBinding(HProgram program, dmhash_t name_hash, UniformBufferBindingInfo* out);

    // Unique across program creations and reload attempts within a graphics context.
    // Use to invalidate caches containing program-owned reflection or resolved binding locations.
    uint64_t GetProgramVersion(HProgram program);

    // Callback invoked for each resource binding in a program that matches the specified family.
    typedef void (*IterateProgramResourceBindingsCallback)(uint16_t set, uint16_t binding, const ShaderResourceTypeInfo* types, uint32_t num_types, uint32_t root_type_index, UniformBufferLayout* layout, void* user_data);

    // Iterate over all resource bindings for the given program that belong to the specified
    // binding family and invoke the supplied callback for each binding.
    void IterateProgramResourceBindings(HProgram program, ShaderResourceBindingFamily family, IterateProgramResourceBindingsCallback callback, void* user_data);

    /**
     * Starts the app that needs to control the update loop (iOS only)
     */
    void AppBootstrap(int argc, char** argv, void* init_ctx, EngineInit init_fn, EngineExit exit_fn, EngineCreate create_fn, EngineDestroy destroy_fn, EngineUpdate update_fn, EngineGetResult result_fn);

    /**
     * Get the number of registered graphics adapters. An adapter gets automatically registered when it is linked with an executable.
     * This however does not mean that it will be selected as the primary adapter, it just means that it is available for use by the engine.
     * @return The number of registered graphics adapters.
     */
    uint32_t GetRegisteredAdaptersCount();

    /**
     * Get the number of linked graphics adapters.
     * @return The number of linked graphics adapters.
     */
    uint32_t GetLinkedGraphicsAdapterCount();

    /**
     * Gets a graphics adapter at a specific index.
     * The list of adapters is sorted by priority, getting the adapter at index 0 will return the adapter with the highest priority.
     * @param index The graphics adapter to get.
     * @return The graphics adapter handle at the supplied index. NULL if not found.
     */
    const HGraphicsAdapter GetRegisteredAdapter(uint32_t index);

    /**
     * Gets the adapter family for a registered graphics adapter.
     * @param adapter The graphics adapter handle to inspect.
     * @return The adapter family for the supplied adapter, or ADAPTER_FAMILY_NONE if the handle is NULL.
     */
    AdapterFamily GetAdapterFamily(HGraphicsAdapter adapter);

    /**
     * Get the window refresh rate
     * @params context Graphics context handle
     * @return The window refresh rate, 0 if refresh rate could not be read.
     */
    uint32_t GetWindowRefreshRate(HContext context);

    /**
     * Get the window handle from the graphics context
     * @param context Graphics context handle
     * @return The window handle
     */
    HWindow GetWindow(HContext context);

    /**
     * Iconify the open window if any.
     * @param context Graphics context handle
     */
    void IconifyWindow(HContext context);

    /**
     * Get the graphics context limits from a graphics context handle.
     * @param context Graphics context handle
     * @param limits  Output. Will be populated with the current context's limits.
     */
    void GetGraphicsContextLimits(HContext context, GraphicsContextLimits& limits);

    /**
     * Get the installed graphics adapter's API version.
     * @param context Graphics context handle
     * @param major   Output. Major version number.
     * @param minor   Output. Minor version number.
     */
    void GetAdapterVersion(HContext context, uint16_t& major, uint16_t& minor);

    /**
     * Retrieve current state of the opened window, if any.
     * @param context Graphics context handle
     * @param state Aspect of the window state to query for
     * @return State of the supplied aspect. If no window is opened, 0 is always returned.
     */
    uint32_t GetWindowStateParam(HContext context, WindowState state);

    /**
     * Returns the specified dpi of default monitor.
     *
     * @param context Graphics context handle
     * @return Specified dpi of the default display. If not supported, 0 is returned
     */
    uint32_t GetDisplayDpi(HContext context);

    /**
     * Set the size of the opened window, if any. If no window is opened, this function does nothing. If successfull,
     * the WindowResizeCallback will be called, if any was supplied when the window was opened.
     * @param context Graphics context handle
     * @param width New width of the window
     * @param height New height of the window
     */
    void SetWindowSize(HContext context, uint32_t width, uint32_t height);

    /**
     * Resizes a previously opened window. Only the window width and height will be changed with its framebuffer size
     * changed accordingly. The game width and height will be kept as specified from initial boot.
     * @param context Graphics context handle
     * @param width New width of the window
     * @param height New height of the window
     */
    void ResizeWindow(HContext context, uint32_t width, uint32_t height);

    /**
     * Return the default texture filtering modes.
     * @param context Graphics context handle
     * @param out_min_filter Out parameter to write the default min filtering mode to
     * @param out_mag_filter Out parameter to write the default mag filtering mode to
     */
    void GetDefaultTextureFilters(HContext context, TextureFilter& out_min_filter, TextureFilter& out_mag_filter);

    /**
     * Set buffer swap interval.
     * 1 for base frequency, eg every frame (60hz)
     * 2 for every second frame
     * etc
     * @param context Graphics context
     * @param swap_interval swap interval
     *
     */
    void SetSwapInterval(HContext context, uint32_t swap_interval);

    // stream_offsets supplies one byte offset per stream in declaration order.
    HVertexDeclaration NewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride, const uint32_t* stream_offsets);
    bool               SetStreamOffset(HVertexDeclaration vertex_declaration, uint32_t stream_index, uint16_t offset);
    void               HashVertexDeclaration(HashState32 *state, HVertexDeclaration vertex_declaration);
    void               HashVertexDeclarationWithStride(HashState64* state, const VertexDeclaration* declaration);
    uint32_t           GetVertexDeclarationStride(HVertexDeclaration vertex_declaration);
    uint32_t           GetVertexDeclarationStreamCount(HVertexDeclaration vertex_declaration);

    uint32_t GetVertexBufferSize(HVertexBuffer vertex_buffer);
    uint32_t GetIndexBufferSize(HIndexBuffer buffer);

    void     DrawElements(HContext context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count);
    void     DispatchCompute(HContext context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z);
    // Prepare the compute pipeline for an indirect draw without binding the
    // program or dispatching work. Returns false if the pipeline is unavailable.
    bool     PrepareComputePipeline(HContext context, HProgram program);

    // Returns the currently bound buffer without changing the binding, or zero for an empty slot.
    HStorageBuffer GetBoundStorageBuffer(HContext context, uint32_t set, uint32_t binding);
    // Borrows the storage allocation as a vertex buffer. The storage owner retains
    // lifetime; do not delete or update this borrowed handle as a vertex buffer.
    HVertexBuffer GetStorageBufferVertexView(HContext context, HStorageBuffer buffer);
    // Arguments are five 32-bit words: index count, instance count, first index,
    // signed base vertex, base instance. Requires CONTEXT_FEATURE_INDIRECT_DRAW.
    void DrawElementsIndirect(HContext context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset);

    // Load the optional vertex-fetch companion for a material whose instanced
    // world-matrix attribute matches the shader input. Call during material setup.
    // The original program owns the companion; reload/delete invalidate it.
    void LoadVisibleInstanceProgram(HContext context, HProgram program, dmhash_t world_attribute);
    // Return the loaded companion without creating a GPU program, or zero when
    // the material does not match or loading failed.
    HProgram GetVisibleInstanceProgram(HProgram program, dmhash_t world_attribute);

    // Encodes a snapshot copy in the current frame without submitting or waiting.
    // Offset and size must be multiples of four bytes, and size must be nonzero.
    // Returns zero for unsupported requests, invalid ranges or allocation failure.
    // Caller owns the request and must delete it, including after a failed read.
    HAsyncBufferReadback RequestStorageBufferReadback(HContext context, HStorageBuffer buffer, uint32_t offset, uint32_t size);
    // Never waits. Only READY writes the requested byte count to data.
    // Poll again only while PENDING. A failed request must be discarded.
    BufferReadbackStatus PollStorageBufferReadback(HAsyncBufferReadback request, void* data);
    // Releases the request even if the snapshot is still pending.
    void DeleteStorageBufferReadback(HAsyncBufferReadback request);

    bool                 IsShaderLanguageSupported(HContext _context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type);
    ShaderDesc::Language GetProgramLanguage(HProgram program);

    bool                 ReloadProgram(HContext context, HProgram program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size);

    // Attributes
    uint32_t         GetAttributeCount(HProgram prog);
    void             GetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location);
    void             GetAttributeValues(const VertexAttribute& attribute, const uint8_t** data_ptr, uint32_t* data_size);
    void             GetAttributeValues(const VertexAttributeInfo& info, const uint8_t** data_ptr, uint32_t* data_size);
    Type             GetGraphicsType(VertexAttribute::DataType data_type);

    float            VertexAttributeDataTypeToFloat(const dmGraphics::VertexAttribute::DataType data_type, const uint8_t* value_ptr);
    uint8_t*         WriteVertexAttributeFromFloat(uint8_t* value_write_ptr, float value, dmGraphics::VertexAttribute::DataType data_type);
    uint8_t*         WriteAttributes(uint8_t* write_ptr, uint32_t vertex_index, uint32_t vertex_count, const WriteAttributeParams& params);

    // Uniforms
    uint32_t         GetUniformCount(HProgram prog);
    void             GetUniform(HProgram prog, uint32_t index, Uniform* uniform);

    // Uniform buffers
    void                UpdateShaderTypesOffsets(ShaderResourceTypeInfo* type_infos, uint32_t num_type_infos);
    UniformBufferLayout GetUniformBufferLayout(uint32_t root_type_index, const ShaderResourceTypeInfo* types, uint32_t num_types);
    uint32_t            GetUniformBufferTypeSize(uint32_t root_type_index, const ShaderResourceTypeInfo* types, uint32_t num_types);
    bool                IsUniformBufferLayoutCompatible(UniformBufferLayout bound_layout, uint32_t bound_size, UniformBufferLayout program_layout, uint32_t program_size);
    HUniformBuffer      NewUniformBuffer(HContext context, UniformBufferLayout layout, uint32_t size);
    void                DeleteUniformBuffer(HContext context, HUniformBuffer uniform_buffer);
    void                SetUniformBuffer(HContext context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data);
    // A null buffer clears just this binding, without disturbing other bindings.
    void                EnableUniformBuffer(HContext context, HUniformBuffer uniform_buffer, uint32_t set, uint32_t binding);
    void                DisableUniformBuffer(HContext context, HUniformBuffer uniform_buffer);
    HUniformBuffer      GetBoundUniformBuffer(HContext context, uint32_t set, uint32_t binding);
    // Report upload failure where the backend can detect it (currently Vulkan).
    bool                TrySetStorageBufferSubData(HContext context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data);

    void SetConstantV4(HContext context, const dmVMath::Vector4* data, int count, HUniformLocation base_location);
    void SetConstantM4(HContext context, const dmVMath::Vector4* data, int count, HUniformLocation base_location);

    void SetFaceWinding(HContext context, FaceWinding face_winding);
    void SetPolygonOffset(HContext context, float factor, float units);

    uint32_t      GetBufferTypeIndex(BufferType buffer_type);
    BufferType    GetBufferTypeFromIndex(uint32_t index);
    const char*   GetBufferTypeLiteral(BufferType buffer_type);
    bool          IsContextFeatureSupported(HContext context, ContextFeature feature);

    bool          IsTextureFormatSupportedForType(HContext context, TextureType type, TextureFormat format);
    TextureFormat GetSupportedCompressionFormatForType(HContext context, TextureFormat format, uint32_t width, uint32_t height, TextureType type);
    TextureFormat GetSupportedCompressionFormat(HContext context, TextureFormat format, uint32_t width, uint32_t height);
    bool          GetAstcTextureFormat(const void* mem, uint32_t memsize, dmGraphics::TextureFormat* out);
    uint32_t      GetTextureFormatBitsPerPixel(TextureFormat format);
    // Size in bytes of a single image slice, compressed or not
    uint32_t      GetTextureFormatDataSize(TextureFormat format, uint32_t width, uint32_t height);
    uint16_t      GetTexturePageCount(HTexture texture);

    struct TextureInfo
    {
        TextureType   m_Type;
        TextureFormat m_Format;
        uint32_t      m_UsageHintFlags;
        uint16_t      m_Width;
        uint16_t      m_Height;
        uint16_t      m_Depth;
        uint16_t      m_PageCount;
        uint8_t       m_MipMapCount;
    };

    // The origin applies to both the crop and the order of the returned rows.
    enum ReadbackOrigin
    {
        READBACK_ORIGIN_TEXTURE,  // Upload order. Row zero of a rendered image is the bottom row.
        READBACK_ORIGIN_TOP_LEFT, // Top row first, including on the backbuffer.
    };

    // Coordinates are relative to the selected mip. Zero width/height reads the remaining extent.
    struct ReadbackParams
    {
        ReadbackParams()
        : m_X(0)
        , m_Y(0)
        , m_Z(0)
        , m_Width(0)
        , m_Height(0)
        , m_Depth(1)
        , m_Slice(0)
        , m_LayerCount(1)
        , m_MipMap(0)
        , m_CubeMapFace(CUBEMAP_FACE_POSITIVE_X)
        , m_Origin(READBACK_ORIGIN_TEXTURE)
        {
        }

        uint32_t       m_X;
        uint32_t       m_Y;
        uint32_t       m_Z;          // First 3D depth slice
        uint32_t       m_Width;
        uint32_t       m_Height;
        uint32_t       m_Depth;      // Number of 3D slices
        uint32_t       m_Slice;      // First array layer
        uint32_t       m_LayerCount;
        uint32_t       m_MipMap;
        CubeMapFace    m_CubeMapFace;
        ReadbackOrigin m_Origin;
    };

    // Copies metadata without retaining the texture. The by-value overload returns
    // zero dimensions for invalid handles. The virtual backbuffer reads as BGRA8.
    Result      GetTextureInfo(HContext context, HTexture texture, TextureInfo* info_out);
    TextureInfo GetTextureInfo(HContext context, HTexture texture);

    // Select a color attachment for readback, including the backbuffer or currently
    // bound target. The optional face is captured together with the resolved texture.
    Result GetRenderTargetTexture(HContext context, HRenderTarget render_target, BufferType attachment, HTexture* texture_out, CubeMapFace* face_out);

    // Between BeginFrame and Flip, wait for preceding writes and read tightly packed
    // pixels in the reported format, in increasing slice order. Read in the active
    // pass or store the attachment for later reads. Discarded contents are undefined.
    // Compressed, memoryless and depth/stencil reads are unsupported.
    Result ReadTexture(HContext context, HTexture texture, const ReadbackParams& params, void* buffer, uint32_t buffer_size);

    /**
     * Check a 2D upload against the texture's current size and allocated mip levels.
     * Partial updates require existing storage. Full uploads may allocate storage,
     * depending on the adapter. Call on the graphics owner immediately before SetTexture;
     * this does not check the source bytes or guarantee that GPU allocation will succeed.
     */
    bool IsTextureUploadValid(HContext context, HTexture texture, const TextureParams& params);

    // Calculating mipmap info helpers
    uint16_t    GetMipmapSize(uint16_t size_0, uint8_t mipmap);
    uint8_t     GetMipmapCount(uint16_t size);

    // Asset handle helpers
    const char* GetAssetTypeLiteral(AssetType type);
    bool        IsAssetHandleValid(HContext context, HAssetHandle asset_handle);
    void        InvalidateGraphicsHandles(HContext context);

    /** checks if the texture format is compressed
     * @name IsFormatTranscoded
     * @param format TextureImage::CompressionType
     * @return true if the format is compressed
     */
    bool IsFormatTranscoded(TextureImage::CompressionType format);

    /** checks if the texture format is compressed
     * @name Transcode
     * @param path The path of the texture
     * @param image The input image
     * @param format The desired output format
     * @param images An array of transcoded mipmaps
     * @param sizes An array of transcoded mipmap sizes
     * @param num_transcoded_mips (in) the size of the input arrays, (out) the number of mipmaps stored in the arrays
     * @param format TextureImage::CompressionType
     * @return true if the format is transcoded
     */
    bool Transcode(const char* path, TextureImage::Image* image, uint8_t image_count, uint8_t* image_bytes, TextureFormat format, uint8_t** images, uint32_t* sizes, uint32_t* num_transcoded_mips);

    uint32_t    GetTypeSize(Type type);
    const char* GetGraphicsTypeLiteral(Type type);

    static inline HAssetHandle MakeAssetHandle(HOpaqueHandle opaque_handle, AssetType asset_type)
    {
        assert(asset_type != ASSET_TYPE_NONE && "Invalid asset type");
        uint64_t handle = ((uint64_t) asset_type) << 32 | opaque_handle;
        assert(handle <= MAX_ASSET_HANDLE_VALUE);
        return handle;
    }

    static inline AssetType GetAssetType(HAssetHandle asset_handle)
    {
        return (AssetType) (asset_handle >> 32);
    }

    static inline HOpaqueHandle GetOpaqueHandle(HAssetHandle asset_handle)
    {
        return (HOpaqueHandle) asset_handle & 0xFFFFFFFF;
    }

    static inline bool IsColorBufferType(BufferType buffer_type)
    {
        return buffer_type == BUFFER_TYPE_COLOR0_BIT ||
               buffer_type == BUFFER_TYPE_COLOR1_BIT ||
               buffer_type == BUFFER_TYPE_COLOR2_BIT ||
               buffer_type == BUFFER_TYPE_COLOR3_BIT;
    }

    static inline void SetWriteAttributeStreamDesc(WriteAttributeStreamDesc* stream, const float** data, VertexAttribute::VectorType vector_type, uint8_t stream_count, bool is_global_data)
    {
        stream->m_Data = data;
        stream->m_VectorType = vector_type;
        stream->m_StreamCount = stream_count;
        stream->m_IsGlobalData = is_global_data;
    }

    static inline void VertexAttributeInfoMetadataMember(VertexAttributeInfoMetadata& metadata, VertexAttribute::SemanticType semantic_type, CoordinateSpace coordinate_space, VertexStepFunction step_function)
    {
        metadata.m_SemanticFlags[step_function] |= 1u << semantic_type;
        switch(semantic_type)
        {
        case VertexAttribute::SEMANTIC_TYPE_POSITION:
            metadata.m_HasAttributeWorldPosition |= coordinate_space == COORDINATE_SPACE_WORLD;
            metadata.m_HasAttributeLocalPosition |= coordinate_space == COORDINATE_SPACE_LOCAL;
            break;
        case VertexAttribute::SEMANTIC_TYPE_TEXCOORD:
            metadata.m_HasAttributeTexCoord = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_PAGE_INDEX:
            metadata.m_HasAttributePageIndex = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_NORMAL:
            metadata.m_HasAttributeNormal = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_TANGENT:
            metadata.m_HasAttributeTangent = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_COLOR:
            metadata.m_HasAttributeColor = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX:
            metadata.m_HasAttributeWorldMatrix = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX:
            metadata.m_HasAttributeNormalMatrix = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_NONE:
            metadata.m_HasAttributeNone = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_TEXTURE_TRANSFORM_2D:
            metadata.m_HasAttributeTextureTransform2D = true;
            break;
        case VertexAttribute::SEMANTIC_TYPE_MORPH_TARGET_WEIGHTS:
            metadata.m_HasAttributeMorphTargetWeights = true;
            break;
        default:
            break;
        }
    }

    static inline VertexAttributeInfoMetadata GetVertexAttributeInfosMetaData(const VertexAttributeInfos& attribute_infos)
    {
        VertexAttributeInfoMetadata metadata = {};
        for (int i = 0; i < attribute_infos.m_NumInfos; ++i)
        {
            const VertexAttributeInfo& info = attribute_infos.m_Infos[i];
            VertexAttributeInfoMetadataMember(metadata, info.m_SemanticType, info.m_CoordinateSpace, info.m_StepFunction);
        }
        return metadata;
    }

    static inline bool IsTypeTextureType(Type type)
    {
        return type == TYPE_SAMPLER_2D ||
               type == TYPE_SAMPLER_2D_ARRAY ||
               type == TYPE_TEXTURE_2D ||
               type == TYPE_TEXTURE_2D_ARRAY ||
               type == TYPE_IMAGE_2D ||

               type == TYPE_SAMPLER_3D ||
               type == TYPE_SAMPLER_3D_ARRAY ||
               type == TYPE_TEXTURE_3D ||
               type == TYPE_IMAGE_3D ||

               type == TYPE_SAMPLER_CUBE ||
               type == TYPE_TEXTURE_CUBE;
    }

    static inline bool IsTextureType3D(TextureType type)
    {
        return type == TEXTURE_TYPE_3D || type == TEXTURE_TYPE_IMAGE_3D;
    }

    static inline uint32_t GetLayerCount(TextureType type)
    {
        return type == TEXTURE_TYPE_CUBE_MAP ? 6 : 1;
    }

    static inline TextureType TypeToTextureType(Type type)
    {
        switch(type)
        {
            case TYPE_SAMPLER_2D:       return TEXTURE_TYPE_2D;
            case TYPE_SAMPLER_3D:       return TEXTURE_TYPE_3D;
            case TYPE_SAMPLER_2D_ARRAY: return TEXTURE_TYPE_2D_ARRAY;
            case TYPE_SAMPLER_CUBE:     return TEXTURE_TYPE_CUBE_MAP;
            case TYPE_IMAGE_2D:         return TEXTURE_TYPE_IMAGE_2D;
            case TYPE_IMAGE_3D:         return TEXTURE_TYPE_IMAGE_3D;
            case TYPE_TEXTURE_2D:       return TEXTURE_TYPE_TEXTURE_2D;
            case TYPE_TEXTURE_3D:       return TEXTURE_TYPE_TEXTURE_3D;
            case TYPE_TEXTURE_2D_ARRAY: return TEXTURE_TYPE_TEXTURE_2D_ARRAY;
            case TYPE_TEXTURE_CUBE:     return TEXTURE_TYPE_TEXTURE_CUBE;
            case TYPE_SAMPLER:          return TEXTURE_TYPE_SAMPLER;
            default:break;
        }
        assert(0);
        return (TextureType) -1;
    }

    static inline uint32_t VectorTypeToElementCount(VertexAttribute::VectorType vector_type)
    {
        switch(vector_type)
        {
            case VertexAttribute::VECTOR_TYPE_SCALAR: return 1;
            case VertexAttribute::VECTOR_TYPE_VEC2:   return 2;
            case VertexAttribute::VECTOR_TYPE_VEC3:   return 3;
            case VertexAttribute::VECTOR_TYPE_VEC4:   return 4;
            case VertexAttribute::VECTOR_TYPE_MAT2:   return 4;
            case VertexAttribute::VECTOR_TYPE_MAT3:   return 9;
            case VertexAttribute::VECTOR_TYPE_MAT4:   return 16;
        }
        return 0;
    }

    static inline uint32_t DataTypeToByteWidth(VertexAttribute::DataType data_type)
    {
        switch(data_type)
        {
            case dmGraphics::VertexAttribute::TYPE_BYTE:           return 1;
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE:  return 1;
            case dmGraphics::VertexAttribute::TYPE_SHORT:          return 2;
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT: return 2;
            case dmGraphics::VertexAttribute::TYPE_INT:            return 4;
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT:   return 4;
            case dmGraphics::VertexAttribute::TYPE_FLOAT:          return 4;
            default: break;
        }
        return 0;
    }

    // Test functions:
    void* MapVertexBuffer(HContext context, HVertexBuffer buffer, BufferAccess access);
    bool  UnmapVertexBuffer(HContext context, HVertexBuffer buffer);
    void* MapIndexBuffer(HContext context, HIndexBuffer buffer, BufferAccess access);
    bool  UnmapIndexBuffer(HContext context, HIndexBuffer buffer);
}

#endif // DM_GRAPHICS_H
