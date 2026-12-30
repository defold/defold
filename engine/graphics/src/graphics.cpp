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

#include "graphics.h"
#include "graphics_private.h"
#include "graphics_adapter.h"
#include "graphics_util.h"
#include <platform/window.hpp>

#if defined(DM_PLATFORM_IOS)
#include <platform/platform_app.h>
#endif
#include <string.h>
#include <assert.h>

#include <dlib/memprofile.h>
#include <dlib/dalloca.h>
#include <dlib/profile.h>
#include <dlib/math.h>
#include <dlib/image.h>

#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/static_assert.h>

DM_PROPERTY_GROUP(rmtp_Graphics, "Graphics", 0);
DM_PROPERTY_U32(rmtp_DrawCalls, 0, PROFILE_PROPERTY_FRAME_RESET, "# vertices", &rmtp_Graphics);
DM_PROPERTY_U32(rmtp_DispatchCalls, 0, PROFILE_PROPERTY_FRAME_RESET, "# dispatches", &rmtp_Graphics);

#include <dlib/log.h>
#include <dlib/dstrings.h>

namespace dmGraphics
{
    struct VisibleInstanceProgram
    {
        HProgram m_Program;
        dmhash_t m_Attribute;
        uint8_t* m_Bytes;
        uint32_t m_ByteCount;
    };

    static GraphicsAdapter*             g_adapter_list = 0;
    static GraphicsAdapter*             g_adapter = 0;
    static GraphicsAdapterFunctionTable g_functions;

    #define GRAPHICS_ENUM_TO_STR_CASE(x) case x: return #x;

    const char* GetAdapterFamilyLiteral(AdapterFamily family)
    {
        switch (family)
        {
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_NONE);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_NULL);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_OPENGL);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_OPENGLES);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_VULKAN);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_VENDOR);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_WEBGPU);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_DIRECTX);
        GRAPHICS_ENUM_TO_STR_CASE(ADAPTER_FAMILY_METAL);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::AdapterFamily>";
    }

    void RegisterGraphicsAdapter(GraphicsAdapter* adapter,
                                 GraphicsAdapterIsSupportedCb              is_supported_cb,
                                 GraphicsAdapterRegisterFunctionsCb        register_functions_cb,
                                 GraphicsAdapterGetContextCb               get_context_cb,
                                 int8_t                                    priority)
    {
        for (GraphicsAdapter* registered = g_adapter_list; registered; registered = registered->m_Next)
        {
            if (registered->m_Family == adapter->m_Family)
            {
                dmLogError("Cannot register graphics adapter '%s' because an adapter for this family is already registered.", GetAdapterFamilyLiteral(adapter->m_Family));
                return;
            }
        }

        adapter->m_IsSupportedCb = is_supported_cb;
        adapter->m_RegisterCb    = register_functions_cb;
        adapter->m_GetContextCb  = get_context_cb;
        adapter->m_Priority      = priority;

        // Lower values have higher priority. New registrations win ties, as before.
        GraphicsAdapter** next = &g_adapter_list;
        while (*next && (*next)->m_Priority < priority)
        {
            next = &(*next)->m_Next;
        }

        adapter->m_Next = *next;
        *next = adapter;
    }

    // FWD declarations:
    static uint32_t CalculateStd140StructSize(const ShaderResourceTypeInfo* type_infos, uint32_t type_index, bool update_offsets);

    uint32_t GetLinkedGraphicsAdapterCount()
    {
        uint32_t adapter_count = 0;
        GraphicsAdapter* next = g_adapter_list;
        while (next)
        {
            ++adapter_count;
            next = next->m_Next;
        }

        return adapter_count;
    }

    AdapterFamily GetAdapterFamily(const char* adapter_name)
    {
        if (adapter_name == 0)
        {
            return ADAPTER_FAMILY_NONE;
        }

        if (dmStrCaseCmp("null", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_NULL;
        }

        if (dmStrCaseCmp("opengl", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_OPENGL;
        }

        if (dmStrCaseCmp("opengles", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_OPENGLES;
        }

        if (dmStrCaseCmp("vulkan", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_VULKAN;
        }

        if (dmStrCaseCmp("webgpu", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_WEBGPU;
        }

        if (dmStrCaseCmp("vendor", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_VENDOR;
        }

        if (dmStrCaseCmp("dx12", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_DIRECTX;
        }

        if (dmStrCaseCmp("metal", adapter_name) == 0)
        {
            return ADAPTER_FAMILY_METAL;
        }

        assert(0 && "Adapter type not supported?");
        return ADAPTER_FAMILY_NONE;
    }

    const char* GetTextureTypeLiteral(TextureType texture_type)
    {
        switch (texture_type)
        {
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_TYPE_2D);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_TYPE_2D_ARRAY);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_TYPE_CUBE_MAP);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_TYPE_IMAGE_2D);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::TextureType>";
    }

    const char* GetBufferTypeLiteral(BufferType buffer_type)
    {
        switch (buffer_type)
        {
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_COLOR0_BIT);
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_COLOR1_BIT);
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_COLOR2_BIT);
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_COLOR3_BIT);
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_DEPTH_BIT);
        GRAPHICS_ENUM_TO_STR_CASE(BUFFER_TYPE_STENCIL_BIT);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::BufferType>";
    }

    const char* GetGraphicsTypeLiteral(Type type)
    {
        switch (type)
        {
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_BYTE);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_UNSIGNED_BYTE);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_SHORT);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_UNSIGNED_SHORT);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_INT);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_UNSIGNED_INT);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_VEC4);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_MAT4);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_SAMPLER_2D);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_SAMPLER_CUBE);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_SAMPLER_2D_ARRAY);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_VEC2);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_VEC3);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_MAT2);
        GRAPHICS_ENUM_TO_STR_CASE(TYPE_FLOAT_MAT3);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::Type>";
    }

    const char* GetAssetTypeLiteral(AssetType type)
    {
        switch (type)
        {
        GRAPHICS_ENUM_TO_STR_CASE(ASSET_TYPE_NONE);
        GRAPHICS_ENUM_TO_STR_CASE(ASSET_TYPE_TEXTURE);
        GRAPHICS_ENUM_TO_STR_CASE(ASSET_TYPE_RENDER_TARGET);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::AssetType>";
    }

    const char* GetTextureFormatLiteral(TextureFormat format)
    {
        switch (format)
        {
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_LUMINANCE);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_LUMINANCE_ALPHA);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB_16BPP);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_16BPP);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_DEPTH);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_STENCIL);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB_PVRTC_2BPPV1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB_PVRTC_4BPPV1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB_ETC1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ETC2);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB_BC1);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_BC3);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_R_BC4);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RG_BC5);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_BC7);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB16F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGB32F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA16F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA32F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_R16F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RG16F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_R32F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RG32F);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA32UI);

        // ASTC
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_4X4);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_5X5);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_6X5);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_6X6);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_8X5);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_8X6);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_8X8);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_10X5);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_10X6);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_10X8);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_10X10);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_12X10);
        GRAPHICS_ENUM_TO_STR_CASE(TEXTURE_FORMAT_RGBA_ASTC_12X12);
            default:
            {
                break;
            }
        }

        return "<unknown dmGraphics::TextureFormat>";
    }

    #undef GRAPHICS_ENUM_TO_STR_CASE

    AttachmentToBufferType::AttachmentToBufferType()
    {
        memset(m_AttachmentToBufferType, 0x0, sizeof(m_AttachmentToBufferType));
        m_AttachmentToBufferType[ATTACHMENT_COLOR] = BUFFER_TYPE_COLOR0_BIT;
        m_AttachmentToBufferType[ATTACHMENT_DEPTH] = BUFFER_TYPE_DEPTH_BIT;
        m_AttachmentToBufferType[ATTACHMENT_STENCIL] = BUFFER_TYPE_STENCIL_BIT;
    }

    ContextParams::ContextParams()
    : m_Window(0)
    , m_JobContext(0)
    , m_DefaultTextureMinFilter(TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST)
    , m_DefaultTextureMagFilter(TEXTURE_FILTER_LINEAR)
    , m_Width(0)
    , m_Height(0)
    , m_GraphicsMemorySize(0)
    , m_SwapInterval(1)
    , m_GraphicsApiVersionMajorHint(0)
    , m_GraphicsApiVersionMinorHint(0)
    , m_VerifyGraphicsCalls(0)
    , m_PrintDeviceInfo(0)
    , m_UseValidationLayers(0)
    , m_DisableDepthStencil(0)
    {
    }

    static bool g_TrackMemory = false;

    void SetMemoryTrackingEnabled(bool enabled)
    {
        g_TrackMemory = enabled;
    }

#if defined(DM_MEMORY_SCOPES)
    // Only the detailed report needs to map the GPU counters to scope rows.
    static const char* const MEMORY_TYPE_NAMES[] = {
        "Texture", "RenderTarget", "VertexBuffer", "IndexBuffer", "UniformBuffer", "StorageBuffer"
    };
    DM_STATIC_ASSERT(DM_ARRAY_SIZE(MEMORY_TYPE_NAMES) == MEMORY_TYPE_COUNT, Invalid_Memory_Type_Count);
#endif

    void MemoryTracker::Initialize()
    {
        memset(m_Bytes, 0, sizeof(m_Bytes));
        m_Enabled = g_TrackMemory;
#if defined(DM_MEMORY_SCOPES)
        // The profiler snapshots the list of scopes before it asks for GPU bytes.
        if (m_Enabled)
        {
            HMemoryScope graphics = MemoryScopeRegister(0, "Graphics");
            for (uint32_t i = 0; i < MEMORY_TYPE_COUNT; ++i)
            {
                MemoryScopeRegister(graphics, MEMORY_TYPE_NAMES[i]);
            }
        }

#endif
    }

    // Resource creation and deferred destruction can run on different threads.
    // These counters publish no other state. Only update them at allocation boundaries.
    static inline void AddMemoryBytes(uint64_t* counter, int64_t delta)
    {
#if defined(_MSC_VER)
        InterlockedExchangeAdd64((volatile LONG64*) counter, delta);
#else
        __atomic_fetch_add(counter, delta, __ATOMIC_RELAXED);
#endif
    }

    static inline uint64_t LoadMemoryBytes(const uint64_t* counter)
    {
#if defined(_MSC_VER)
        return InterlockedCompareExchange64((volatile LONG64*) counter, 0, 0);
#else
        return __atomic_load_n(counter, __ATOMIC_RELAXED);
#endif
    }

    void MemoryTracker::Add(MemoryType type, int64_t delta)
    {
        if (m_Enabled)
        {
            AddMemoryBytes(&m_Bytes[type], delta);
        }
    }

    void MemoryTracker::Snapshot(MemoryStats* stats, uint64_t* scope_bytes, uint32_t scope_count) const
    {
        for (uint32_t i = 0; i < MEMORY_TYPE_COUNT; ++i)
        {
            stats->m_Bytes[i] = LoadMemoryBytes(&m_Bytes[i]);
        }

        if (!scope_count)
        {
            return;
        }

        // Derive both views from one snapshot. Missing categories fall back to Unscoped.
        assert(scope_bytes && scope_count <= dmMemProfile::MAX_SCOPES);
        memset(scope_bytes, 0, sizeof(uint64_t) * scope_count);
#if defined(DM_MEMORY_SCOPES)
        HMemoryScope graphics = m_Enabled && scope_count > 1 ? MemoryScopeRegister(0, "Graphics") : 0;
#endif
        for (uint32_t i = 0; i < MEMORY_TYPE_COUNT; ++i)
        {
            HMemoryScope scope = 0;
#if defined(DM_MEMORY_SCOPES)
            if (graphics)
            {
                scope = MemoryScopeRegister(graphics, MEMORY_TYPE_NAMES[i]);
            }

#endif
            scope_bytes[scope < scope_count ? scope : 0] += stats->m_Bytes[i];
        }
    }

    uint64_t MemoryStats::GetTotalBytes() const
    {
        uint64_t total = 0;
        for (uint32_t i = 0; i < MEMORY_TYPE_COUNT; ++i)
        {
            total += m_Bytes[i];
        }

        return total;
    }

    bool GetMemoryStats(MemoryStats* stats, uint64_t* scope_bytes, uint32_t scope_count)
    {
        GraphicsContext* context = g_TrackMemory && g_adapter && g_adapter->m_GetContextCb ? (GraphicsContext*) GetInstalledContext() : 0;
        if (!context || !context->m_Memory.m_Enabled)
        {
            memset(stats, 0, sizeof(*stats));
            if (scope_bytes)
            {
                memset(scope_bytes, 0, sizeof(uint64_t) * scope_count);
            }

            return false;
        }

        context->m_Memory.Snapshot(stats, scope_bytes, scope_count);
        return true;
    }

    HContext NewContext(const ContextParams& params)
    {
        DM_MEMORY_SCOPE("Graphics");
        return g_functions.m_NewContext(params);
    }

    HContext GetInstalledContext()
    {
        assert(g_adapter && "No graphics adapter installed");
        return g_adapter->m_GetContextCb();
    }

    static inline BufferType GetAttachmentBufferType(RenderTargetAttachment attachment)
    {
        static AttachmentToBufferType g_AttachmentToBufferType;
        assert(attachment < MAX_ATTACHMENT_COUNT);
        return g_AttachmentToBufferType.m_AttachmentToBufferType[attachment];
    }

    static inline bool ValidateRenderTargetAttachmentDimensions(const TextureParams& params, BufferType buffer_type, TextureType texture_type, uint32_t& target_size)
    {
        if (params.m_Width == 0 || params.m_Height == 0)
        {
            dmLogError("Render target attachment %s must have non-zero dimensions (got %ux%u).",
                       GetBufferTypeLiteral(buffer_type), params.m_Width, params.m_Height);
            return false;
        }

        if (texture_type == TEXTURE_TYPE_CUBE_MAP)
        {
            if (params.m_Width != params.m_Height || (target_size != 0 && target_size != params.m_Width))
            {
                dmLogError("Cubemap render target attachment %s must be square and match the other attachments (got %ux%u).",
                           GetBufferTypeLiteral(buffer_type), params.m_Width, params.m_Height);
                return false;
            }

            target_size = params.m_Width;
        }

        return true;
    }

    // Render targets must be 2D or cubemaps and have at least one attachment.
    // Every selected color, depth, and stencil attachment must have non-zero dimensions;
    // unselected attachments are ignored. Cubemap attachments must also be square and equally sized.
    // After validation, normalize selected cubemap attachments to the cubemap type and face count.
    static bool PrepareRenderTargetParams(uint32_t buffer_type_flags, const RenderTargetCreationParams& params, RenderTargetCreationParams& normalized_params)
    {
        if (buffer_type_flags == 0)
        {
            dmLogError("Render targets must have at least one attachment.");
            return false;
        }

        if (params.m_TextureType != TEXTURE_TYPE_2D && params.m_TextureType != TEXTURE_TYPE_CUBE_MAP)
        {
            dmLogError("Render target texture type %s is not supported.", GetTextureTypeLiteral(params.m_TextureType));
            return false;
        }

        uint32_t target_size = 0;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            BufferType buffer_type = GetBufferTypeFromIndex(i);
            if ((buffer_type_flags & buffer_type) && !ValidateRenderTargetAttachmentDimensions(params.m_ColorBufferParams[i], buffer_type, params.m_TextureType, target_size))
            {
                return false;
            }
        }

        if ((buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) && !ValidateRenderTargetAttachmentDimensions(params.m_DepthBufferParams, BUFFER_TYPE_DEPTH_BIT, params.m_TextureType, target_size))
        {
            return false;
        }

        if ((buffer_type_flags & BUFFER_TYPE_STENCIL_BIT) && !ValidateRenderTargetAttachmentDimensions(params.m_StencilBufferParams, BUFFER_TYPE_STENCIL_BIT, params.m_TextureType, target_size))
        {
            return false;
        }

        normalized_params = params;
        if (params.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if ((buffer_type_flags & GetBufferTypeFromIndex(i)) == 0)
                {
                    continue;
                }

                normalized_params.m_ColorBufferCreationParams[i].m_Type       = TEXTURE_TYPE_CUBE_MAP;
                normalized_params.m_ColorBufferCreationParams[i].m_LayerCount = CUBEMAP_FACE_COUNT;
                normalized_params.m_ColorBufferParams[i].m_LayerCount         = CUBEMAP_FACE_COUNT;
            }

            if (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT)
            {
                normalized_params.m_DepthBufferCreationParams.m_Type       = TEXTURE_TYPE_CUBE_MAP;
                normalized_params.m_DepthBufferCreationParams.m_LayerCount = CUBEMAP_FACE_COUNT;
                normalized_params.m_DepthBufferParams.m_LayerCount         = CUBEMAP_FACE_COUNT;
            }

            if (buffer_type_flags & BUFFER_TYPE_STENCIL_BIT)
            {
                normalized_params.m_StencilBufferCreationParams.m_Type       = TEXTURE_TYPE_CUBE_MAP;
                normalized_params.m_StencilBufferCreationParams.m_LayerCount = CUBEMAP_FACE_COUNT;
                normalized_params.m_StencilBufferParams.m_LayerCount         = CUBEMAP_FACE_COUNT;
            }
        }

        return true;
    }

    static ShaderDesc::Shader* HasShader(ShaderDesc* shader_desc, ShaderDesc::ShaderType shader_type)
    {
        for (uint32_t i = 0; i < shader_desc->m_Shaders.m_Count; ++i)
        {
            ShaderDesc::Shader* shader = &shader_desc->m_Shaders.m_Data[i];
            if (shader->m_ShaderType == shader_type)
            {
                return shader;
            }
        }

        return 0;
    }

    static ShaderDesc::Shader* GetShader(HContext context, ShaderDesc* shader_desc, ShaderDesc::ShaderType shader_type)
    {
        ShaderDesc::Shader* selected_shader = 0x0;

        for (uint32_t i = 0; i < shader_desc->m_Shaders.m_Count; ++i)
        {
            ShaderDesc::Shader* shader = &shader_desc->m_Shaders.m_Data[i];
            if (shader->m_ShaderType != shader_type || !IsShaderLanguageSupported(context, shader->m_Language, shader->m_ShaderType))
            {
                continue;
            }

            if (shader->m_VariantTextureArray)
            {
                // Only select this variant if we don't support texture arrays natively
                if (!IsContextFeatureSupported(context, CONTEXT_FEATURE_TEXTURE_ARRAY))
                {
                    return shader;
                }
            }
            else
            {
                selected_shader = shader;
            }
        }

        return selected_shader;
    }

    bool GetShaderProgram(HContext context, ShaderDesc* shader_desc, ShaderDesc::Shader** vp, ShaderDesc::Shader** fp, ShaderDesc::Shader** cp)
    {
        assert(shader_desc);
        ShaderDesc::Shader* selected_shader_vp = GetShader(context, shader_desc, ShaderDesc::SHADER_TYPE_VERTEX);
        ShaderDesc::Shader* selected_shader_fp = GetShader(context, shader_desc, ShaderDesc::SHADER_TYPE_FRAGMENT);

        if (selected_shader_vp && selected_shader_fp)
        {
            *vp = selected_shader_vp;
            *fp = selected_shader_fp;
            return true;
        }

        ShaderDesc::Shader* selected_shader = GetShader(context, shader_desc, ShaderDesc::SHADER_TYPE_COMPUTE);
        if (selected_shader)
        {
            *cp = selected_shader;
            return true;
        }

        const char* extra_msg = "";
        if (HasShader(shader_desc, ShaderDesc::SHADER_TYPE_COMPUTE) != 0x0 && !IsContextFeatureSupported(context, CONTEXT_FEATURE_COMPUTE_SHADER))
        {
            extra_msg = "Reason: Compute shaders are not supported.";
        }

        dmLogError("Unable to get a valid shader from a ShaderDesc for this context. %s", extra_msg);
        return 0;
    }

    uint32_t GetBufferTypeIndex(BufferType buffer_type)
    {
        switch (buffer_type)
        {
            case BUFFER_TYPE_COLOR0_BIT:
            {
                return 0;
            }
            case BUFFER_TYPE_COLOR1_BIT:
            {
                return 1;
            }
            case BUFFER_TYPE_COLOR2_BIT:
            {
                return 2;
            }
            case BUFFER_TYPE_COLOR3_BIT:
            {
                return 3;
            }
            case BUFFER_TYPE_DEPTH_BIT:
            {
                return 4;
            }
            case BUFFER_TYPE_STENCIL_BIT:
            {
                return 5;
            }
            default:
            {
                break;
            }
        }

        return ~0u;
    }

    BufferType GetBufferTypeFromIndex(uint32_t index)
    {
        switch (index)
        {
            case 0:
            {
                return BUFFER_TYPE_COLOR0_BIT;
            }
            case 1:
            {
                return BUFFER_TYPE_COLOR1_BIT;
            }
            case 2:
            {
                return BUFFER_TYPE_COLOR2_BIT;
            }
            case 3:
            {
                return BUFFER_TYPE_COLOR3_BIT;
            }
            case 4:
            {
                return BUFFER_TYPE_DEPTH_BIT;
            }
            case 5:
            {
                return BUFFER_TYPE_STENCIL_BIT;
            }
            default:
            {
                break;
            }
        }

        return (BufferType) ~0u;
    }

    uint32_t GetTypeSize(dmGraphics::Type type)
    {
        if (type == dmGraphics::TYPE_BYTE || type == dmGraphics::TYPE_UNSIGNED_BYTE)
        {
            return 1;
        }
        else if (type == dmGraphics::TYPE_SHORT || type == dmGraphics::TYPE_UNSIGNED_SHORT)
        {
            return 2;
        }
        else if (type == dmGraphics::TYPE_INT || type == dmGraphics::TYPE_UNSIGNED_INT || type == dmGraphics::TYPE_FLOAT)
        {
            return 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_VEC2)
        {
            return 2 * 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_VEC3)
        {
            return 3 * 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_VEC4)
        {
            return 4 * 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_MAT2)
        {
            return 2 * 4 * 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_MAT3)
        {
            return 3 * 4 * 4;
        }
        else if (type == dmGraphics::TYPE_FLOAT_MAT4)
        {
            return 4 * 4 * 4;
        }

        return 0;
    }

    uint32_t GetShaderTypeSize(ShaderDesc::ShaderDataType type)
    {
        switch (type)
        {
            case ShaderDesc::SHADER_TYPE_INT:
            {
                return 4;
            }
            case ShaderDesc::SHADER_TYPE_UINT:
            {
                return 4;
            }
            case ShaderDesc::SHADER_TYPE_FLOAT:
            {
                return 4;
            }
            case ShaderDesc::SHADER_TYPE_VEC2:
            {
                return 8;
            }
            case ShaderDesc::SHADER_TYPE_VEC3:
            {
                return 12;
            }
            case ShaderDesc::SHADER_TYPE_VEC4:
            {
                return 16;
            }
            case ShaderDesc::SHADER_TYPE_MAT2:
            {
                return 16;
            }
            case ShaderDesc::SHADER_TYPE_MAT3:
            {
                return 36;
            }
            case ShaderDesc::SHADER_TYPE_MAT4:
            {
                return 64;
            }
            case ShaderDesc::SHADER_TYPE_UVEC2:
            {
                return 16;
            }
            case ShaderDesc::SHADER_TYPE_UVEC3:
            {
                return 36;
            }
            case ShaderDesc::SHADER_TYPE_UVEC4:
            {
                return 64;
            }
            default:
            {
                break;
            }
        }

        return 0;
    }

    dmGraphics::Type GetGraphicsType(dmGraphics::VertexAttribute::DataType data_type)
    {
        switch (data_type)
        {
            case dmGraphics::VertexAttribute::TYPE_BYTE:
            {
                return dmGraphics::TYPE_BYTE;
            }
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE:
            {
                return dmGraphics::TYPE_UNSIGNED_BYTE;
            }
            case dmGraphics::VertexAttribute::TYPE_SHORT:
            {
                return dmGraphics::TYPE_SHORT;
            }
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT:
            {
                return dmGraphics::TYPE_UNSIGNED_SHORT;
            }
            case dmGraphics::VertexAttribute::TYPE_INT:
            {
                return dmGraphics::TYPE_INT;
            }
            case dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT:
            {
                return dmGraphics::TYPE_UNSIGNED_INT;
            }
            case dmGraphics::VertexAttribute::TYPE_FLOAT:
            {
                return dmGraphics::TYPE_FLOAT;
            }
            default:
            {
                assert(0 && "Unsupported dmGraphics::VertexAttribute::DataType");
            }
        }

        return (dmGraphics::Type) -1;
    }

    Type ShaderDataTypeToGraphicsType(ShaderDesc::ShaderDataType shader_type)
    {
        switch (shader_type)
        {
            case ShaderDesc::SHADER_TYPE_INT:
            {
                return TYPE_INT;
            }
            case ShaderDesc::SHADER_TYPE_UINT:
            {
                return TYPE_UNSIGNED_INT;
            }
            case ShaderDesc::SHADER_TYPE_FLOAT:
            {
                return TYPE_FLOAT;
            }
            case ShaderDesc::SHADER_TYPE_VEC2:
            {
                return TYPE_FLOAT_VEC2;
            }
            case ShaderDesc::SHADER_TYPE_VEC3:
            {
                return TYPE_FLOAT_VEC3;
            }
            case ShaderDesc::SHADER_TYPE_VEC4:
            {
                return TYPE_FLOAT_VEC4;
            }
            case ShaderDesc::SHADER_TYPE_MAT2:
            {
                return TYPE_FLOAT_MAT2;
            }
            case ShaderDesc::SHADER_TYPE_MAT3:
            {
                return TYPE_FLOAT_MAT3;
            }
            case ShaderDesc::SHADER_TYPE_MAT4:
            {
                return TYPE_FLOAT_MAT4;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER:
            {
                return TYPE_SAMPLER;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:
            {
                return TYPE_SAMPLER_CUBE;
            }
            case ShaderDesc::SHADER_TYPE_TEXTURE_CUBE:
            {
                return TYPE_TEXTURE_CUBE;
            }
            // 2D
            case ShaderDesc::SHADER_TYPE_SAMPLER2D:
            {
                return TYPE_SAMPLER_2D;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY:
            {
                return TYPE_SAMPLER_2D_ARRAY;
            }
            case ShaderDesc::SHADER_TYPE_IMAGE2D:
            {
                return TYPE_IMAGE_2D;
            }
            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:
            {
                return TYPE_TEXTURE_2D;
            }
            case ShaderDesc::SHADER_TYPE_TEXTURE2D:
            {
                return TYPE_TEXTURE_2D;
            }
            case ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY:
            {
                return TYPE_TEXTURE_2D_ARRAY;
            }
            // 3D
            case ShaderDesc::SHADER_TYPE_SAMPLER3D:
            {
                return TYPE_SAMPLER_3D;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER3D_ARRAY:
            {
                return TYPE_SAMPLER_3D_ARRAY;
            }
            case ShaderDesc::SHADER_TYPE_IMAGE3D:
            {
                return TYPE_IMAGE_3D;
            }
            case ShaderDesc::SHADER_TYPE_TEXTURE3D:
            {
                return TYPE_TEXTURE_3D;
            }
            case ShaderDesc::SHADER_TYPE_TEXTURE3D_ARRAY:
            {
                return TYPE_TEXTURE_3D_ARRAY;
            }
            default:
            {
                break;
            }
        }

        // Not supported
        return (Type) 0xffffffff;
    }

    ShaderDesc::ShaderDataType GraphicsTypeToShaderDataType(Type graphics_type)
    {
        switch (graphics_type)
        {
            case TYPE_INT:
            {
                return ShaderDesc::SHADER_TYPE_INT;
            }
            case TYPE_UNSIGNED_INT:
            {
                return ShaderDesc::SHADER_TYPE_UINT;
            }
            case TYPE_FLOAT:
            {
                return ShaderDesc::SHADER_TYPE_FLOAT;
            }
            case TYPE_FLOAT_VEC2:
            {
                return ShaderDesc::SHADER_TYPE_VEC2;
            }
            case TYPE_FLOAT_VEC3:
            {
                return ShaderDesc::SHADER_TYPE_VEC3;
            }
            case TYPE_FLOAT_VEC4:
            {
                return ShaderDesc::SHADER_TYPE_VEC4;
            }
            case TYPE_FLOAT_MAT2:
            {
                return ShaderDesc::SHADER_TYPE_MAT2;
            }
            case TYPE_FLOAT_MAT3:
            {
                return ShaderDesc::SHADER_TYPE_MAT3;
            }
            case TYPE_FLOAT_MAT4:
            {
                return ShaderDesc::SHADER_TYPE_MAT4;
            }
            case TYPE_SAMPLER:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER;
            }
            case TYPE_SAMPLER_CUBE:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER_CUBE;
            }
            case TYPE_TEXTURE_CUBE:
            {
                return ShaderDesc::SHADER_TYPE_TEXTURE_CUBE;
            }
            // 2D
            case TYPE_SAMPLER_2D:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER2D;
            }
            case TYPE_SAMPLER_2D_ARRAY:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY;
            }
            case TYPE_IMAGE_2D:
            {
                return ShaderDesc::SHADER_TYPE_IMAGE2D;
            }
            case TYPE_TEXTURE_2D:
            {
                return ShaderDesc::SHADER_TYPE_TEXTURE2D;
            }
            case TYPE_TEXTURE_2D_ARRAY:
            {
                return ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY;
            }
            // 3D
            case TYPE_SAMPLER_3D:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER3D;
            }
            case TYPE_SAMPLER_3D_ARRAY:
            {
                return ShaderDesc::SHADER_TYPE_SAMPLER3D_ARRAY;
            }
            case TYPE_IMAGE_3D:
            {
                return ShaderDesc::SHADER_TYPE_IMAGE3D;
            }
            case TYPE_TEXTURE_3D:
            {
                return ShaderDesc::SHADER_TYPE_TEXTURE3D;
            }
            case TYPE_TEXTURE_3D_ARRAY:
            {
                return ShaderDesc::SHADER_TYPE_TEXTURE3D_ARRAY;
            }
            default:
            {
                break;
            }
        }

        // Not supported
        return (ShaderDesc::ShaderDataType) 0xffffffff;
    }

    HVertexStreamDeclaration NewVertexStreamDeclaration(HContext context)
    {
        VertexStreamDeclaration* sd = new VertexStreamDeclaration();
        memset(sd, 0, sizeof(*sd));

        sd->m_Streams.SetCapacity(8);
        return sd;
    }

    HVertexStreamDeclaration NewVertexStreamDeclaration(HContext context, VertexStepFunction step_function)
    {
        VertexStreamDeclaration* sd = NewVertexStreamDeclaration(context);
        sd->m_StepFunction = step_function;
        return sd;
    }

    void AddVertexStream(HVertexStreamDeclaration stream_declaration, const char* name, uint32_t size, Type type, bool normalize)
    {
        AddVertexStream(stream_declaration, dmHashString64(name), size, type, normalize);
    }

    void AddVertexStream(HVertexStreamDeclaration stream_declaration, dmhash_t name_hash, uint32_t size, Type type, bool normalize)
    {
        if (stream_declaration->m_Streams.Full())
        {
            stream_declaration->m_Streams.OffsetCapacity(8);
        }

        VertexStream stream;
        stream.m_NameHash  = name_hash;
        stream.m_Size      = size;
        stream.m_Type      = type;
        stream.m_Normalize = normalize;
        stream.m_Stream    = stream_declaration->m_Streams.Size();

        stream_declaration->m_Streams.Push(stream);
    }

    void DeleteVertexStreamDeclaration(HVertexStreamDeclaration stream_declaration)
    {
        delete stream_declaration;
    }

    void DeleteVertexDeclaration(HVertexDeclaration vertex_declaration)
    {
        // Free dynamically allocated stream storage if present
        if (vertex_declaration && vertex_declaration->m_Streams)
        {
            delete [] vertex_declaration->m_Streams;
            vertex_declaration->m_Streams = 0;
            vertex_declaration->m_StreamCount = 0;
        }

        delete vertex_declaration;
    }

    void HashVertexDeclaration(HashState32* state, HVertexDeclaration vertex_declaration)
    {
        DM_STATIC_ASSERT(sizeof(VertexDeclaration::Stream) == sizeof(dmhash_t) + sizeof(Type) + 4 * sizeof(uint16_t) + sizeof(bool) + 3 * sizeof(uint8_t), Vertex_declaration_stream_has_padding);
        dmHashUpdateBuffer32(state, vertex_declaration->m_Streams, sizeof(VertexDeclaration::Stream) * vertex_declaration->m_StreamCount);
    }

    // Vulkan, Metal and WebGPU include buffer stride in the render pipeline.
    void HashVertexDeclarationWithStride(HashState64* state, const VertexDeclaration* declaration)
    {
        dmHashUpdateBuffer64(state, &declaration->m_PipelineHash, sizeof(declaration->m_PipelineHash));
        dmHashUpdateBuffer64(state, &declaration->m_Stride, sizeof(declaration->m_Stride));
    }

    void ResolveVertexDeclaration(const VertexDeclaration* declaration, const dmArray<ShaderResourceBinding>& inputs,
                                  dmArray<VertexDeclaration::Stream>& streams, VertexDeclaration* resolved)
    {
        if (streams.Capacity() < declaration->m_StreamCount)
        {
            DM_MEMORY_SCOPE("Graphics/VertexStreams");
            streams.SetCapacity(declaration->m_StreamCount);
        }

        streams.SetSize(0);

        HashState64 state;
        dmHashInit64(&state, false);
        dmHashUpdateBuffer64(&state, &declaration->m_StepFunction, sizeof(declaration->m_StepFunction));
        for (uint32_t i = 0; i < declaration->m_StreamCount; ++i)
        {
            const VertexDeclaration::Stream& source = declaration->m_Streams[i];
            for (uint32_t j = 0; j < inputs.Size(); ++j)
            {
                const ShaderResourceBinding& input = inputs[j];
                if ((input.m_StageFlags & SHADER_STAGE_FLAG_VERTEX) && input.m_NameHash == source.m_NameHash)
                {
                    VertexDeclaration::Stream stream = source;
                    stream.m_Location = input.m_Binding;
                    streams.Push(stream);

                    const uint32_t layout[] = { input.m_Binding, source.m_Offset, source.m_Size, (uint32_t) source.m_Type, source.m_Normalize };
                    dmHashUpdateBuffer64(&state, layout, sizeof(layout));
                    break;
                }
            }
        }

        *resolved = {};
        resolved->m_Streams      = streams.Begin();
        resolved->m_StreamCount  = streams.Size();
        resolved->m_Stride       = declaration->m_Stride;
        resolved->m_StepFunction = declaration->m_StepFunction;
        resolved->m_PipelineHash = dmHashFinal64(&state);
    }

    bool SetStreamOffset(HVertexDeclaration vertex_declaration, uint32_t stream_index, uint16_t offset)
    {
        if (stream_index >= vertex_declaration->m_StreamCount)
        {
            return false;
        }

        vertex_declaration->m_Streams[stream_index].m_Offset = offset;
        return true;
    }

    uint32_t GetVertexStreamOffset(HVertexDeclaration vertex_declaration, dmhash_t name_hash)
    {
        VertexDeclaration::Stream* streams = vertex_declaration->m_Streams;
        for (int i = 0; i < vertex_declaration->m_StreamCount; ++i)
        {
            if (streams[i].m_NameHash == name_hash)
            {
                return streams[i].m_Offset;
            }
        }

        return dmGraphics::INVALID_STREAM_OFFSET;
    }

    uint32_t GetVertexDeclarationStride(HVertexDeclaration vertex_declaration)
    {
        return vertex_declaration ? vertex_declaration->m_Stride : 0;
    }

    uint32_t GetVertexDeclarationStreamCount(HVertexDeclaration vertex_declaration)
    {
        return vertex_declaration ? vertex_declaration->m_StreamCount : 0;
    }

    #define DM_TEXTURE_FORMAT_TO_STR_CASE(x) case TEXTURE_FORMAT_##x: return #x;
    const char* TextureFormatToString(TextureFormat format)
    {
        switch (format)
        {
        DM_TEXTURE_FORMAT_TO_STR_CASE(LUMINANCE);
        DM_TEXTURE_FORMAT_TO_STR_CASE(LUMINANCE_ALPHA);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB_16BPP);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_16BPP);
        DM_TEXTURE_FORMAT_TO_STR_CASE(DEPTH);
        DM_TEXTURE_FORMAT_TO_STR_CASE(STENCIL);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB_PVRTC_2BPPV1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB_PVRTC_4BPPV1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_PVRTC_2BPPV1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_PVRTC_4BPPV1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB_ETC1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_ETC2);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_ASTC_4X4);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB_BC1);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_BC3);
        DM_TEXTURE_FORMAT_TO_STR_CASE(R_BC4);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RG_BC5);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA_BC7);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB16F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGB32F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA16F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RGBA32F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(R16F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RG16F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(R32F);
        DM_TEXTURE_FORMAT_TO_STR_CASE(RG32F);
            default:
            {
                break;
            }
        }

        return "UNKNOWN_FORMAT";
    }

    #undef DM_TEXTURE_FORMAT_TO_STR_CASE

    bool IsTextureFormatASTC(TextureFormat format)
    {
        return format == TEXTURE_FORMAT_RGBA_ASTC_4X4 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_5X4 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_5X5 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_6X5 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_6X6 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_8X5 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_8X6 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_8X8 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_10X5 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_10X6 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_10X8 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_10X10 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_12X10 ||
               format == TEXTURE_FORMAT_RGBA_ASTC_12X12;
    }

    bool IsTextureFormatBC(TextureFormat format)
    {
        // The S3TC/RGTC/BPTC ("BC") compressed families. WebGL2 forbids these on
        // TEXTURE_2D_ARRAY / TEXTURE_3D targets while allowing them on TEXTURE_2D.
        return format == TEXTURE_FORMAT_RGB_BC1  ||
               format == TEXTURE_FORMAT_RGBA_BC3 ||
               format == TEXTURE_FORMAT_R_BC4    ||
               format == TEXTURE_FORMAT_RG_BC5   ||
               format == TEXTURE_FORMAT_RGBA_BC7;
    }

    bool IsTextureFormatSupportedForType(HContext context, TextureType type, TextureFormat format)
    {
        // Some compressed families can't be uploaded to array/3D targets on all backends (notably
        // BC and ASTC on WebGL2), even though they work fine as plain 2D textures. Each is gated
        // behind a context feature the backend only sets where array/3D uploads actually work.
        if (type == TEXTURE_TYPE_2D_ARRAY || type == TEXTURE_TYPE_3D)
        {
            if (IsTextureFormatASTC(format) && !IsContextFeatureSupported(context, CONTEXT_FEATURE_ASTC_ARRAY_TEXTURES))
            {
                return false;
            }

            if (IsTextureFormatBC(format) && !IsContextFeatureSupported(context, CONTEXT_FEATURE_BC_ARRAY_TEXTURES))
            {
                return false;
            }
        }

        return IsTextureFormatSupported(context, format);
    }

    // For estimating resource size
    uint32_t GetTextureFormatBitsPerPixel(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_LUMINANCE:
            {
                return 8;
            }
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            {
                return 16;
            }
            case TEXTURE_FORMAT_RGB:
            {
                return 24;
            }
            case TEXTURE_FORMAT_RGBA:
            {
                return 32;
            }
            case TEXTURE_FORMAT_RGB_16BPP:
            {
                return 16;
            }
            case TEXTURE_FORMAT_RGBA_16BPP:
            {
                return 16;
            }
            case TEXTURE_FORMAT_DEPTH:
            {
                return 24;
            }
            case TEXTURE_FORMAT_STENCIL:
            {
                return 8;
            }
            case TEXTURE_FORMAT_RGB16F:
            {
                return 48;
            }
            case TEXTURE_FORMAT_RGB32F:
            {
                return 96;
            }
            case TEXTURE_FORMAT_RGBA16F:
            {
                return 64;
            }
            case TEXTURE_FORMAT_RGBA32F:
            {
                return 128;
            }
            case TEXTURE_FORMAT_R16F:
            {
                return 16;
            }
            case TEXTURE_FORMAT_RG16F:
            {
                return 32;
            }
            case TEXTURE_FORMAT_R32F:
            {
                return 32;
            }
            case TEXTURE_FORMAT_RG32F:
            {
                return 64;
            }
            case TEXTURE_FORMAT_RGBA32UI:
            {
                return 128;
            }
            case TEXTURE_FORMAT_BGRA8U:
            {
                return 32;
            }
            case TEXTURE_FORMAT_R32UI:
            {
                return 32;
            }
            default:
            {
                break;
            }
        }

        // Compressed formats have no meaningful bits-per-pixel, use GetTextureFormatDataSize()
        if (IsTextureFormatCompressed(format))
        {
            assert(false && "GetTextureFormatBitsPerPixel called with a compressed format");
            return 0;
        }

        assert(false && "Unknown texture format");
        return TEXTURE_FORMAT_COUNT;
    }

    uint32_t GetGraphicsTypeDataSize(Type type)
    {
        if (type == TYPE_BYTE || type == TYPE_UNSIGNED_BYTE)
        {
            return 1;
        }
        else if (type == TYPE_SHORT || type == TYPE_UNSIGNED_SHORT)
        {
            return 2;
        }
        else if (type == TYPE_INT || type == TYPE_UNSIGNED_INT || type == TYPE_FLOAT)
        {
            return 4;
        }
        else if (type == TYPE_FLOAT_VEC4)
        {
            return 16;
        }
        else if (type == TYPE_FLOAT_MAT4)
        {
            return 64;
        }

        assert(0 && "Unsupported data type");
        return 0;
    }

    bool GetTextureFormatCompressedBlockSize(TextureFormat format, TextureFormatCompressedBlockSize* out)
    {
        assert(format <= TEXTURE_FORMAT_COUNT);
        assert(out);

        switch (format)
        {
            case TEXTURE_FORMAT_RGB_ETC1:
            {
                *out = { 4, 4,  8 };
                return true;
            }
            case TEXTURE_FORMAT_R_ETC2:
            {
                *out = { 4, 4,  8 };
                return true;
            }
            case TEXTURE_FORMAT_RG_ETC2:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ETC2:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGB_BC1:
            {
                *out = { 4, 4,  8 };
                return true;
            }
            case TEXTURE_FORMAT_R_BC4:
            {
                *out = { 4, 4,  8 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_BC3:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RG_BC5:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_BC7:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:
            {
                *out = { 4, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:
            {
                *out = { 5, 4, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:
            {
                *out = { 5, 5, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            {
                *out = { 6, 5, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:
            {
                *out = { 6, 6, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            {
                *out = { 8, 5, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            {
                *out = { 8, 6, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:
            {
                *out = { 8, 8, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:
            {
                *out = { 10,  5, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:
            {
                *out = { 10,  6, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:
            {
                *out = { 10,  8, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:
            {
                *out = { 10, 10, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:
            {
                *out = { 12, 10, 16 };
                return true;
            }
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:
            {
                *out = { 12, 12, 16 };
                return true;
            }
            default:
            {
                *out = { 0, 0,  0 };
                return false;
            }
        }
    }

    // Use the physical format and dimensions selected by the backend. Each
    // mip has complete compression blocks. Only 3D depth shrinks with the mip.
    uint64_t EstimateTextureStorageSize(TextureFormat format, uint32_t width, uint32_t height, uint32_t depth, uint32_t layers, uint32_t mips, uint32_t samples)
    {
        TextureFormatCompressedBlockSize block;
        if (!GetTextureFormatCompressedBlockSize(format, &block))
        {
            block.m_Width = block.m_Height = 1;
            block.m_ByteSize = GetTextureFormatBitsPerPixel(format) / 8;
        }

        uint64_t bytes = 0;
        for (uint32_t i = 0; i < mips; ++i)
        {
            uint64_t columns = (width + block.m_Width - 1) / block.m_Width;
            uint64_t rows = (height + block.m_Height - 1) / block.m_Height;
            bytes += columns * rows * block.m_ByteSize * depth;
            width = dmMath::Max(1u, width >> 1);
            height = dmMath::Max(1u, height >> 1);
            depth = dmMath::Max(1u, depth >> 1);
        }

        return bytes * layers * samples;
    }

    uint32_t GetTextureFormatDataSize(TextureFormat format, uint32_t width, uint32_t height)
    {
        // Partial blocks are padded to a full block
        TextureFormatCompressedBlockSize block_size;
        if (GetTextureFormatCompressedBlockSize(format, &block_size))
        {
            uint32_t block_columns = (width  + block_size.m_Width  - 1) / block_size.m_Width;
            uint32_t block_rows    = (height + block_size.m_Height - 1) / block_size.m_Height;
            return block_columns * block_rows * block_size.m_ByteSize;
        }

        // PVRTC rounds dimensions up to a multiple of 4 and clamps to a hardware minimum. The 4bpp
        // formulas match the transcoder (cTFPVRTC1_4_* in graphics_transcoder_basisu.cpp); the 2bpp
        // ones have no producer today and follow the IMG_texture_compression_pvrtc spec.
        switch (format)
        {
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            {
                uint32_t w = (width  + 3) & ~3u;
                uint32_t h = (height + 3) & ~3u;
                return (dmMath::Max((uint32_t) 8, w) * dmMath::Max((uint32_t) 8, h) * 4 + 7) / 8;
            }
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            {
                uint32_t w = (width  + 3) & ~3u;
                uint32_t h = (height + 3) & ~3u;
                return (dmMath::Max((uint32_t) 16, w) * dmMath::Max((uint32_t) 8, h) * 2 + 7) / 8;
            }
            default:
            {
                break;
            }
        }

        // 64 bit accumulate, 8192x8192 at 128 bpp already overflows a uint32 count of bits
        return (uint32_t) (((uint64_t) width * height * GetTextureFormatBitsPerPixel(format)) / 8);
    }

    Type GetGraphicsTypeFromShaderDataType(ShaderDesc::ShaderDataType shader_type)
    {
        switch (shader_type)
        {
            case ShaderDesc::SHADER_TYPE_INT:
            {
                return TYPE_INT;
            }
            case ShaderDesc::SHADER_TYPE_UINT:
            {
                return TYPE_UNSIGNED_INT;
            }
            case ShaderDesc::SHADER_TYPE_FLOAT:
            {
                return TYPE_FLOAT;
            }
            case ShaderDesc::SHADER_TYPE_VEC2:
            {
                return TYPE_FLOAT_VEC2;
            }
            case ShaderDesc::SHADER_TYPE_VEC3:
            {
                return TYPE_FLOAT_VEC3;
            }
            case ShaderDesc::SHADER_TYPE_VEC4:
            {
                return TYPE_FLOAT_VEC4;
            }
            case ShaderDesc::SHADER_TYPE_MAT2:
            {
                return TYPE_FLOAT_MAT2;
            }
            case ShaderDesc::SHADER_TYPE_MAT3:
            {
                return TYPE_FLOAT_MAT3;
            }
            case ShaderDesc::SHADER_TYPE_MAT4:
            {
                return TYPE_FLOAT_MAT4;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER2D:
            {
                return TYPE_SAMPLER_2D;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:
            {
                return TYPE_SAMPLER_CUBE;
            }
            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY:
            {
                return TYPE_SAMPLER_2D_ARRAY;
            }
            default:
            {
                break;
            }
        }

        // Not supported
        return (Type) 0xffffffff;
    }

    bool IsTextureFormatCompressed(dmGraphics::TextureFormat format)
    {
        switch (format)
        {
            case dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGB_ETC1:
            case dmGraphics::TEXTURE_FORMAT_R_ETC2:
            case dmGraphics::TEXTURE_FORMAT_RG_ETC2:
            case dmGraphics::TEXTURE_FORMAT_RGBA_ETC2:
            case dmGraphics::TEXTURE_FORMAT_RGB_BC1:
            case dmGraphics::TEXTURE_FORMAT_RGBA_BC3:
            case dmGraphics::TEXTURE_FORMAT_R_BC4:
            case dmGraphics::TEXTURE_FORMAT_RG_BC5:
            case dmGraphics::TEXTURE_FORMAT_RGBA_BC7:
            {
                return true;
            }
            default:
            {
                // Lastly check if it's one of the ASTC formats
                return IsTextureFormatASTC(format);
            }
        }
    }

    static bool IsFormatRGBA(dmGraphics::TextureFormat format)
    {
        switch (format)
        {
            case dmGraphics::TEXTURE_FORMAT_RGBA:
            case dmGraphics::TEXTURE_FORMAT_RGBA32UI:
            case dmGraphics::TEXTURE_FORMAT_RGBA_BC7:
            case dmGraphics::TEXTURE_FORMAT_RGBA_BC3:
            case dmGraphics::TEXTURE_FORMAT_RGBA_ETC2:
            case dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGBA_16BPP:
            {
                return true;
            }
            default:
            {
                // Lastly check if it's one of the ASTC formats
                return IsTextureFormatASTC(format);
            }
        }
    }

    static bool IsFormatRGB(dmGraphics::TextureFormat format)
    {
        switch (format)
        {
            case dmGraphics::TEXTURE_FORMAT_RGB:
            case dmGraphics::TEXTURE_FORMAT_RGB_BC1:
            case dmGraphics::TEXTURE_FORMAT_RGB_ETC1:
            case dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case dmGraphics::TEXTURE_FORMAT_RGB_16BPP:
            {
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    static bool IsFormatRG(dmGraphics::TextureFormat format)
    {
        switch (format)
        {
            case dmGraphics::TEXTURE_FORMAT_LUMINANCE_ALPHA:
            case dmGraphics::TEXTURE_FORMAT_RG_BC5:
            {
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    static bool IsFormatR(dmGraphics::TextureFormat format)
    {
        switch (format)
        {
            case dmGraphics::TEXTURE_FORMAT_LUMINANCE:
            case dmGraphics::TEXTURE_FORMAT_R_BC4:
            {
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    uint16_t GetMipmapSize(uint16_t size_0, uint8_t mipmap)
    {
        for (uint32_t i = 0; i < mipmap; ++i)
        {
            size_0 /= 2;
        }

        return size_0;
    }

    uint8_t GetMipmapCount(uint16_t size)
    {
        return (uint8_t) floor(log2f(size)) + 1;
    }

    PipelineState GetDefaultPipelineState()
    {
        PipelineState ps;
        ps.m_WriteColorMask           = DM_GRAPHICS_STATE_WRITE_R | DM_GRAPHICS_STATE_WRITE_G | DM_GRAPHICS_STATE_WRITE_B | DM_GRAPHICS_STATE_WRITE_A;
        ps.m_WriteDepth               = 1;
        ps.m_PrimtiveType             = PRIMITIVE_TRIANGLES;
        ps.m_DepthTestEnabled         = 0;
        ps.m_DepthTestFunc            = COMPARE_FUNC_LESS;
        ps.m_BlendEnabled             = 0;
        ps.m_BlendSrcFactor           = BLEND_FACTOR_ZERO;
        ps.m_BlendDstFactor           = BLEND_FACTOR_ZERO;
        ps.m_BlendSrcFactorAlpha      = BLEND_FACTOR_ZERO;
        ps.m_BlendDstFactorAlpha      = BLEND_FACTOR_ZERO;
        ps.m_BlendEquationColor       = BLEND_EQUATION_ADD;
        ps.m_BlendEquationAlpha       = BLEND_EQUATION_ADD;
        ps.m_StencilEnabled           = 0;
        ps.m_ScissorTestEnabled       = 0;
        ps.m_StencilFrontOpFail       = STENCIL_OP_KEEP;
        ps.m_StencilFrontOpDepthFail  = STENCIL_OP_KEEP;
        ps.m_StencilFrontOpPass       = STENCIL_OP_KEEP;
        ps.m_StencilFrontTestFunc     = COMPARE_FUNC_ALWAYS;
        ps.m_StencilBackOpFail        = STENCIL_OP_KEEP;
        ps.m_StencilBackOpDepthFail   = STENCIL_OP_KEEP;
        ps.m_StencilBackOpPass        = STENCIL_OP_KEEP;
        ps.m_StencilBackTestFunc      = COMPARE_FUNC_ALWAYS;
        ps.m_StencilWriteMask         = 0xff;
        ps.m_StencilCompareMask       = 0xff;
        ps.m_StencilReference         = 0x0;
        ps.m_CullFaceEnabled          = 0;
        ps.m_CullFaceType             = FACE_TYPE_BACK;
        ps.m_FaceWinding              = FACE_WINDING_CCW;
        ps.m_PolygonOffsetFillEnabled = 0;
        return ps;
    }

    // The goal is to find a supported compression format, since they're smaller than the uncompressed ones
    // The user can also choose RGB(a) 16BPP as the fallback if they wish to have smaller size than full RGB(a)
    dmGraphics::TextureFormat GetSupportedCompressionFormatForType(dmGraphics::HContext context, dmGraphics::TextureFormat format, uint32_t width, uint32_t height, TextureType type)
    {
        #define TEST_AND_RETURN(_TYPEN_ENUM) if (dmGraphics::IsTextureFormatSupported(context, (_TYPEN_ENUM))) return (_TYPEN_ENUM);
        #define TEST_AND_RETURN_FOR_TYPE(_TYPEN_ENUM) if (dmGraphics::IsTextureFormatSupportedForType(context, type, (_TYPEN_ENUM))) return (_TYPEN_ENUM);

        if (IsFormatRGBA(format))
        {
            TEST_AND_RETURN_FOR_TYPE(dmGraphics::TEXTURE_FORMAT_RGBA_BC7);
            TEST_AND_RETURN_FOR_TYPE(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_4X4);
            TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_RGBA_ETC2);
            if (width == height)
            {
                TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1);
            }

            TEST_AND_RETURN(format);
            return dmGraphics::TEXTURE_FORMAT_RGBA;
        }

        if (IsFormatRGB(format))
        {
            TEST_AND_RETURN_FOR_TYPE(dmGraphics::TEXTURE_FORMAT_RGB_BC1);
            TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_RGB_ETC1);
            if (width == height)
            {
                TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_4BPPV1);
            }

            TEST_AND_RETURN(format);
            return dmGraphics::TEXTURE_FORMAT_RGB;
        }

        if (IsFormatRG(format))
        {
            TEST_AND_RETURN_FOR_TYPE(dmGraphics::TEXTURE_FORMAT_RG_BC5);
            TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_RG_ETC2);
            TEST_AND_RETURN(format);
            return dmGraphics::TEXTURE_FORMAT_LUMINANCE_ALPHA;
        }

        if (IsFormatR(format))
        {
            TEST_AND_RETURN_FOR_TYPE(dmGraphics::TEXTURE_FORMAT_R_BC4);
            TEST_AND_RETURN(dmGraphics::TEXTURE_FORMAT_R_ETC2);
            TEST_AND_RETURN(format);
            return dmGraphics::TEXTURE_FORMAT_LUMINANCE;
        }

        #undef TEST_AND_RETURN
        #undef TEST_AND_RETURN_FOR_TYPE
        return format;
    }

    dmGraphics::TextureFormat GetSupportedCompressionFormat(dmGraphics::HContext context, dmGraphics::TextureFormat format, uint32_t width, uint32_t height)
    {
        return GetSupportedCompressionFormatForType(context, format, width, height, TEXTURE_TYPE_2D);
    }

    bool GetAstcTextureFormat(const void* mem, uint32_t memsize, dmGraphics::TextureFormat* out)
    {
        uint32_t width, height, depth;
        if (!dmImage::GetAstcBlockSize(mem, memsize, &width, &height, &depth))
        {
            return false;
        }

#define CASE_ASTC(_WIDTH, _HEIGHT) if (width == (_WIDTH) && height == (_HEIGHT)) { *out = dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_ ## _WIDTH ## X ## _HEIGHT ; return true; }

        CASE_ASTC(4, 4);
        CASE_ASTC(5, 4);
        CASE_ASTC(5, 5);
        CASE_ASTC(6, 5);
        CASE_ASTC(6, 6);
        CASE_ASTC(8, 5);
        CASE_ASTC(8, 6);
        CASE_ASTC(8, 8);
        CASE_ASTC(10, 5);
        CASE_ASTC(10, 6);
        CASE_ASTC(10, 8);
        CASE_ASTC(10, 10);
        CASE_ASTC(12, 10);
        CASE_ASTC(12, 12);

#undef CASE_ASTC

        dmLogError("Astc block size currently unsupported: %u x %u", width, height);
        return false;
    }

    void SetPipelineStateValue(dmGraphics::PipelineState& pipeline_state, State state, uint8_t value)
    {
        switch (state)
        {
            case STATE_DEPTH_TEST:
            {
                pipeline_state.m_DepthTestEnabled = value;
                break;
            }
            case STATE_SCISSOR_TEST:
            {
                pipeline_state.m_ScissorTestEnabled = value;
                break;
            }
            case STATE_STENCIL_TEST:
            {
                pipeline_state.m_StencilEnabled = value;
                break;
            }
            case STATE_BLEND:
            {
                pipeline_state.m_BlendEnabled = value;
                break;
            }
            case STATE_CULL_FACE:
            {
                pipeline_state.m_CullFaceEnabled = value;
                break;
            }
            case STATE_POLYGON_OFFSET_FILL:
            {
                pipeline_state.m_PolygonOffsetFillEnabled = value;
                break;
            }
            default:
            {
                assert(0 && "EnableState: State not supported");
                break;
            }
        }
    }

    void RepackRGBToRGBA(uint32_t num_pixels, uint8_t* rgb, uint8_t* rgba)
    {
        for (uint32_t px = 0; px < num_pixels; px++)
        {
            rgba[0] = rgb[0];
            rgba[1] = rgb[1];
            rgba[2] = rgb[2];
            rgba[3] = 255;
            rgba += 4;
            rgb += 3;
        }
    }

    uint32_t GetClosestSupportedSampleCount(uint32_t requested_sample_count, uint32_t supported_sample_counts)
    {
        requested_sample_count = GetDefaultSampleCount(requested_sample_count);
        supported_sample_counts |= 1;

        uint32_t closest_sample_count = 1;
        for (uint32_t sample_count = 1; sample_count != 0 && sample_count <= requested_sample_count; sample_count <<= 1)
        {
            if (supported_sample_counts & sample_count)
            {
                closest_sample_count = sample_count;
            }
        }

        return closest_sample_count;
    }

    uint32_t ConformRenderTargetSampleCount(uint32_t requested_sample_count, uint32_t supported_sample_counts, const char* adapter_name)
    {
        uint32_t requested = GetDefaultSampleCount(requested_sample_count);
        uint32_t conformed = GetClosestSupportedSampleCount(requested, supported_sample_counts);
        if (requested != conformed)
        {
            dmLogWarning("%s render target requested sample_count %u, using supported sample_count %u.", adapter_name, requested, conformed);
        }

        return conformed;
    }

    static void PutShaderResourceBindings(const ShaderDesc::ResourceBinding* bindings, uint32_t bindings_count, dmArray<ShaderResourceBinding>& bindings_out, ShaderResourceBindingFamily family)
    {
        bindings_out.SetCapacity(bindings_count);
        bindings_out.SetSize(bindings_count);
        if (bindings_count)
        {
            memset(bindings_out.Begin(), 0, sizeof(ShaderResourceBinding) * bindings_count);
        }

        for (int i = 0; i < bindings_count; ++i)
        {
            ShaderResourceBinding& res = bindings_out[i];
            res.m_Name                 = strdup(bindings[i].m_Name);
            res.m_NameHash             = bindings[i].m_NameHash;
            res.m_Binding              = bindings[i].m_Binding;
            res.m_Set                  = bindings[i].m_Set;
            res.m_ElementCount         = (uint16_t) dmMath::Max(bindings[i].m_ElementCount, (uint32_t) 1);
            res.m_Type.m_UseTypeIndex  = bindings[i].m_Type.m_UseTypeIndex;
            res.m_BindingFamily        = family;
            res.m_StageFlags           = bindings[i].m_StageFlags;
            res.m_AccessFlags          = (uint8_t) bindings[i].m_ResourceAccessFlags;

            if (bindings[i].m_InstanceName)
            {
                res.m_InstanceName     = strdup(bindings[i].m_InstanceName);
                res.m_InstanceNameHash = bindings[i].m_InstanceNameHash;
            }

            if (res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
            {
                res.m_BindingInfo.m_SamplerTextureIndex = bindings[i].m_Bindinginfo.m_SamplerTextureIndex;
            }
            else
            {
                res.m_BindingInfo.m_BlockSize = bindings[i].m_Bindinginfo.m_BlockSize;
            }

            if (res.m_Type.m_UseTypeIndex)
            {
                res.m_Type.m_TypeIndex = bindings[i].m_Type.m_Type.m_TypeIndex;
            }
            else
            {
                res.m_Type.m_ShaderType = bindings[i].m_Type.m_Type.m_ShaderType;
            }
        }
    }

    void CreateShaderMeta(ShaderDesc::ShaderReflection* ddf, Program* program)
    {
        ShaderMeta* meta = &program->m_ShaderMeta;
        PutShaderResourceBindings(ddf->m_UniformBuffers.m_Data, ddf->m_UniformBuffers.m_Count, meta->m_UniformBuffers, BINDING_FAMILY_UNIFORM_BUFFER);
        PutShaderResourceBindings(ddf->m_StorageBuffers.m_Data, ddf->m_StorageBuffers.m_Count, meta->m_StorageBuffers, BINDING_FAMILY_STORAGE_BUFFER);
        PutShaderResourceBindings(ddf->m_Textures.m_Data, ddf->m_Textures.m_Count, meta->m_Textures, BINDING_FAMILY_TEXTURE);
        PutShaderResourceBindings(ddf->m_Inputs.m_Data, ddf->m_Inputs.m_Count, meta->m_Inputs, BINDING_FAMILY_GENERIC);

        // Cache this once to avoid scanning the reflected storage buffers for every draw or dispatch.
        program->m_WritesStorageBuffers = 0;
        for (uint32_t i = 0; i < meta->m_StorageBuffers.Size(); ++i)
        {
            const uint8_t access_flags = meta->m_StorageBuffers[i].m_AccessFlags;
            if (access_flags == SHADER_RESOURCE_ACCESS_NONE || (access_flags & SHADER_RESOURCE_ACCESS_WRITE) != 0)
            {
                program->m_WritesStorageBuffers = 1;
                break;
            }
        }

        meta->m_TypeInfos.SetCapacity(ddf->m_Types.m_Count);
        meta->m_TypeInfos.SetSize(ddf->m_Types.m_Count);

        if (ddf->m_Types.m_Count)
        {
            memset(meta->m_TypeInfos.Begin(), 0, ddf->m_Types.m_Count * sizeof(meta->m_TypeInfos[0]));
        }

        for (int i = 0; i < ddf->m_Types.m_Count; ++i)
        {
            ShaderResourceTypeInfo& info = meta->m_TypeInfos[i];
            info.m_Name     = strdup(ddf->m_Types[i].m_Name);
            info.m_NameHash = ddf->m_Types[i].m_NameHash;
            info.m_MemberCount = ddf->m_Types[i].m_Members.m_Count;
            info.m_Members = new ShaderResourceMember[info.m_MemberCount];

            for (int j = 0; j < ddf->m_Types[i].m_Members.m_Count; ++j)
            {
                ShaderResourceMember& member = info.m_Members[j];
                member.m_Name                = strdup(ddf->m_Types[i].m_Members[j].m_Name);
                member.m_NameHash            = ddf->m_Types[i].m_Members[j].m_NameHash;
                member.m_ElementCount        = ddf->m_Types[i].m_Members[j].m_ElementCount;
                member.m_Offset              = ddf->m_Types[i].m_Members[j].m_Offset;
                member.m_Type.m_UseTypeIndex = ddf->m_Types[i].m_Members[j].m_Type.m_UseTypeIndex;

                if (member.m_Type.m_UseTypeIndex)
                {
                    member.m_Type.m_TypeIndex = ddf->m_Types[i].m_Members[j].m_Type.m_Type.m_TypeIndex;
                }
                else
                {
                    member.m_Type.m_ShaderType = ddf->m_Types[i].m_Members[j].m_Type.m_Type.m_ShaderType;
                }
            }
        }
    }

    static void FreeShaderResourceBindings(dmArray<ShaderResourceBinding>& bindings)
    {
        for (int i = 0; i < bindings.Size(); ++i)
        {
            free(bindings[i].m_Name);
            if (bindings[i].m_InstanceName)
            {
                free(bindings[i].m_InstanceName);
            }
        }

        bindings.SetSize(0);
        bindings.SetCapacity(0);
    }

    void DestroyShaderMeta(ShaderMeta& meta)
    {
        FreeShaderResourceBindings(meta.m_UniformBuffers);
        FreeShaderResourceBindings(meta.m_StorageBuffers);
        FreeShaderResourceBindings(meta.m_Textures);
        FreeShaderResourceBindings(meta.m_Inputs);

        for (int i = 0; i < meta.m_TypeInfos.Size(); ++i)
        {
            free(meta.m_TypeInfos[i].m_Name);
            for (int j = 0; j < meta.m_TypeInfos[i].m_MemberCount; ++j)
            {
                free((char*) meta.m_TypeInfos[i].m_Members[j].m_Name);
            }

            delete[] meta.m_TypeInfos[i].m_Members;
        }

        meta.m_TypeInfos.SetSize(0);
        meta.m_TypeInfos.SetCapacity(0);
    }

    uint32_t CountShaderResourceLeafMembers(const dmArray<ShaderResourceTypeInfo>& type_infos, ShaderResourceType type, uint32_t count)
    {
        if (!type.m_UseTypeIndex)
        {
            return 1;
        }

        const ShaderResourceTypeInfo& type_info = type_infos[type.m_TypeIndex];
        for (int i = 0; i < type_info.m_MemberCount; ++i)
        {
            const ShaderResourceMember& member = type_info.m_Members[i];
            count += CountShaderResourceLeafMembers(type_infos, member.m_Type, count);
        }

        return count;
    }

    static void CreateUniformLeafMembersCallback(const CreateUniformLeafMembersCallbackParams& params, void* user_data)
    {
        dmArray<Uniform>* uniforms = (dmArray<Uniform>*) user_data;

        Uniform uniform = {};

        if (params.m_Member)
        {
            uint64_t buffer_offset = params.m_Member->m_Offset + params.m_BaseOffset;
            uniform.m_Name         = strdup(params.m_CanonicalName);
            uniform.m_NameHash     = dmHashString64(params.m_CanonicalName);
            uniform.m_Type         = ShaderDataTypeToGraphicsType(params.m_Member->m_Type.m_ShaderType);
            uniform.m_Count        = dmMath::Max((uint32_t) 1, params.m_Member->m_ElementCount);
            uniform.m_Location     = params.m_Resource->m_Res->m_Set | params.m_Resource->m_Res->m_Binding << 16 | buffer_offset << 32;
        }
        else
        {
            uniform.m_Name     = strdup(params.m_Resource->m_Res->m_Name);
            uniform.m_NameHash = dmHashString64(params.m_Resource->m_Res->m_Name);
            uniform.m_Type     = ShaderDataTypeToGraphicsType(params.m_Resource->m_Res->m_Type.m_ShaderType);
            uniform.m_Count    = 1;
            uniform.m_Location = params.m_Resource->m_Res->m_Set | params.m_Resource->m_Res->m_Binding << 16;
        }

        uniforms->Push(uniform);
    }

    // This function will be called recursively to visit all the nested types of a uniform buffer,
    // so that we can create leaf uniforms for all leaf data members.
    static void VisitUniformLeafNodes(
        IterateUniformsCallback                 callback,
        void*                                   user_data,
        const ProgramResourceBinding*           resource,
        const dmArray<ShaderResourceTypeInfo>&  type_infos,
        ShaderResourceType                      type,
        char*                                   namespace_name,
        char*                                   instance_name,
        dmArray<char>*                          canonical_name_buffer,
        uint32_t                                canonical_name_buffer_offset,
        bool                                    expand_struct_arrays,
        uint32_t                                base_offset = 0)
    {
        const ShaderResourceTypeInfo& type_info = type_infos[type.m_TypeIndex];

        for (int i = 0; i < type_info.m_MemberCount; ++i)
        {
            const ShaderResourceMember& member = type_info.m_Members[i];

            uint32_t name_length    = strlen(member.m_Name);
            uint32_t bytes_to_write = name_length + 1; // +1 for null-terminator
            bool add_prefixed_dot   = canonical_name_buffer_offset > 0;

            if (add_prefixed_dot)
            {
                bytes_to_write++; // 1 for the prefix '.'
            }

            if (canonical_name_buffer->Capacity() <= canonical_name_buffer_offset + bytes_to_write)
            {
                canonical_name_buffer->OffsetCapacity(bytes_to_write);
                canonical_name_buffer->SetSize(canonical_name_buffer->Capacity());
            }

            char* name_write_start = canonical_name_buffer->Begin() + canonical_name_buffer_offset;

            if (add_prefixed_dot)
            {
                name_write_start[0] = '.';
                name_write_start++;
            }

            memcpy(name_write_start, member.m_Name, name_length);
            name_write_start[name_length] = 0;

            if (member.m_Type.m_UseTypeIndex)
            {
                uint32_t sub_name_offset = canonical_name_buffer_offset + name_length + (int) add_prefixed_dot;
                // OpenGL reports the members of each element of an array of structs as uniforms of their own
                uint32_t element_count = expand_struct_arrays ? dmMath::Max((uint32_t) 1, member.m_ElementCount) : 1;
                for (uint32_t e = 0; e < element_count; ++e)
                {
                    VisitUniformLeafNodes(callback, user_data, resource, type_infos, member.m_Type, namespace_name, instance_name, canonical_name_buffer, sub_name_offset, expand_struct_arrays, member.m_Offset + base_offset);
                }
            }
            else
            {
                CreateUniformLeafMembersCallbackParams params = {};
                params.m_CanonicalName = canonical_name_buffer->Begin();
                params.m_Namespace     = namespace_name;
                params.m_InstanceName  = instance_name;
                params.m_Member        = &member;
                params.m_BaseOffset    = base_offset;
                params.m_Resource      = resource;
                callback(params, user_data);
            }
        }
    }

    void IterateUniforms(Program* program, bool prepend_instance_name, IterateUniformsCallback callback, void* user_data)
    {
        IterateUniforms(program, prepend_instance_name, false, callback, user_data);
    }

    void IterateUniforms(Program* program, bool prepend_instance_name, bool expand_struct_arrays, IterateUniformsCallback callback, void* user_data)
    {
        ProgramResourceBindingIterator it(program);

        dmArray<char> canonical_name_buffer;

        const ProgramResourceBinding* next;
        while ((next = it.Next()))
        {
            if (next->m_Res->m_BindingFamily == BINDING_FAMILY_TEXTURE)
            {
                CreateUniformLeafMembersCallbackParams params = {};
                params.m_CanonicalName = next->m_Res->m_Name;
                params.m_Resource      = next;

                callback(params, user_data);
            }
            else if (next->m_Res->m_BindingFamily == BINDING_FAMILY_UNIFORM_BUFFER)
            {
                uint32_t canonical_name_buffer_offset = 0;

                if (prepend_instance_name && next->m_Res->m_InstanceName && next->m_Res->m_InstanceName[0] != 0)
                {
                    canonical_name_buffer_offset = strlen(next->m_Res->m_InstanceName);

                    if (canonical_name_buffer.Empty())
                    {
                        canonical_name_buffer.OffsetCapacity(dmMath::Max((uint32_t) 128, canonical_name_buffer_offset));
                        canonical_name_buffer.SetSize(canonical_name_buffer.Capacity());
                    }

                    memcpy(canonical_name_buffer.Begin(), next->m_Res->m_InstanceName, canonical_name_buffer_offset);
                }
                else
                {
                    if (canonical_name_buffer.Empty())
                    {
                        canonical_name_buffer.OffsetCapacity(128);
                        canonical_name_buffer.SetSize(canonical_name_buffer.Capacity());
                    }
                }

                const dmArray<ShaderResourceTypeInfo>& type_infos = *next->m_TypeInfos;
                VisitUniformLeafNodes(callback, user_data, next, type_infos, next->m_Res->m_Type, next->m_Res->m_Name, next->m_Res->m_InstanceName, &canonical_name_buffer, canonical_name_buffer_offset, expand_struct_arrays);
            }
        }
    }

    void IterateProgramResourceBindings(HProgram prog, ShaderResourceBindingFamily family, IterateProgramResourceBindingsCallback callback, void* user_data)
    {
        Program* program = (Program*) prog;
        ProgramResourceBindingIterator it(program);

        const ProgramResourceBinding* binding;
        while ((binding = it.Next()))
        {
            if (!binding->m_Res || binding->m_Res->m_BindingFamily != family)
            {
                continue;
            }

            const dmArray<ShaderResourceTypeInfo>& type_infos = *binding->m_TypeInfos;
            uint32_t root_type_index = binding->m_Res->m_Type.m_TypeIndex;
            if (root_type_index >= (uint32_t) type_infos.Size())
            {
                continue;
            }

            UniformBufferLayout* layout = (UniformBufferLayout*) binding->m_BindingUserData;
            callback(binding->m_Res->m_Set, binding->m_Res->m_Binding, type_infos.Begin(), type_infos.Size(), root_type_index, layout, user_data);
        }
    }

    bool GetUniformBufferBinding(HProgram prog, dmhash_t name_hash, UniformBufferBindingInfo* out)
    {
        ProgramResourceBindingIterator it((Program*) prog);
        const ProgramResourceBinding* binding;
        while ((binding = it.Next()))
        {
            const ShaderResourceBinding* resource = binding->m_Res;
            if (resource->m_BindingFamily != BINDING_FAMILY_UNIFORM_BUFFER || resource->m_NameHash != name_hash)
            {
                continue;
            }

            out->m_Name          = resource->m_Name;
            out->m_InstanceName  = resource->m_InstanceName;
            out->m_NameHash      = resource->m_NameHash;
            out->m_Types         = binding->m_TypeInfos->Begin();
            out->m_NumTypes      = binding->m_TypeInfos->Size();
            out->m_RootTypeIndex = resource->m_Type.m_TypeIndex;
            out->m_Size          = resource->m_BindingInfo.m_BlockSize;
            out->m_Layout        = *(const UniformBufferLayout*) binding->m_BindingUserData;
            out->m_Set           = resource->m_Set;
            out->m_Binding       = resource->m_Binding;
            return true;
        }
        return false;
    }

    void SetContextLost(HContext context, bool lost)
    {
        ((GraphicsContext*) context)->m_ContextLost = lost;
    }

    bool IsContextLost(HContext context)
    {
        return ((GraphicsContext*) context)->m_ContextLost;
    }

    uint64_t GetProgramVersion(HProgram program)
    {
        return ((Program*) program)->m_Version;
    }

    static uint32_t CountUniformLeafMembers(const dmArray<ShaderResourceTypeInfo>& type_infos, ShaderResourceType type, bool expand_struct_arrays)
    {
        if (!type.m_UseTypeIndex)
        {
            return 1;
        }

        uint32_t count = 0;
        const ShaderResourceTypeInfo& type_info = type_infos[type.m_TypeIndex];
        for (int i = 0; i < type_info.m_MemberCount; ++i)
        {
            const ShaderResourceMember& member = type_info.m_Members[i];
            uint32_t element_count = expand_struct_arrays && member.m_Type.m_UseTypeIndex ? dmMath::Max((uint32_t) 1, member.m_ElementCount) : 1;
            count += element_count * CountUniformLeafMembers(type_infos, member.m_Type, expand_struct_arrays);
        }
        return count;
    }

    void BuildUniforms(Program* program, bool prepend_instance_name, bool expand_struct_arrays)
    {
        uint32_t uniform_count = 0;

        ProgramResourceBindingIterator it(program);

        // Uniform buffers can use nested structs, so we need to count all leaf nodes in all uniforms.
        // This is used to pre-allocate the uniform array with entries for each leaf uniforms.
        const ProgramResourceBinding* next;
        while ((next = it.Next()))
        {
            if (next->m_Res->m_BindingFamily == BINDING_FAMILY_STORAGE_BUFFER)
            {
                continue;
            }

            const dmArray<ShaderResourceTypeInfo>& type_infos = *next->m_TypeInfos;
            uniform_count += CountUniformLeafMembers(type_infos, next->m_Res->m_Type, expand_struct_arrays);
        }

        program->m_Uniforms.SetCapacity(uniform_count);

        IterateUniforms(program, prepend_instance_name, expand_struct_arrays, CreateUniformLeafMembersCallback, &program->m_Uniforms);
    }

    void DestroyProgram(Program* program)
    {
        for (int i = 0; i < program->m_Uniforms.Size(); ++i)
        {
            if (program->m_Uniforms[i].m_Name)
            {
                free(program->m_Uniforms[i].m_Name);
            }
        }

        program->m_Uniforms.SetCapacity(0);
        program->m_Uniforms.SetSize(0);
        program->m_UniformBufferLayouts.SetCapacity(0);
        program->m_UniformBufferLayouts.SetSize(0);
        memset(program->m_ResourceBindings, 0, sizeof(program->m_ResourceBindings));
        program->m_MaxSet     = 0;
        program->m_MaxBinding = 0;

        DestroyShaderMeta(program->m_ShaderMeta);
    }

    UniformBufferLayout* AddUniformBufferLayout(Program* program, const ShaderResourceBinding* res, const ShaderResourceTypeInfo* type_infos, uint32_t num_type_infos)
    {
        // Create a uniform buffer layout that can be used to check uniform buffer compatability
        UniformBufferLayout ubo_layout = GetUniformBufferLayout(res->m_Type.m_TypeIndex, type_infos, num_type_infos);

        uint32_t layout_offset = program->m_UniformBufferLayouts.Size();
        program->m_UniformBufferLayouts.Push(ubo_layout);

        return program->m_UniformBufferLayouts.Begin() + layout_offset;
    }

    void FillProgramResourceBindings(
        Program*                         program,
        dmArray<ShaderResourceBinding>&  resources,
        dmArray<ShaderResourceTypeInfo>& stage_type_infos,
        ResourceBindingDesc              bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT],
        uint32_t                         ubo_alignment,
        uint32_t                         ssbo_alignment,
        ProgramResourceBindingsInfo&     info)
    {
        for (int i = 0; i < resources.Size(); ++i)
        {
            ShaderResourceBinding& res   = resources[i];
            ResourceBindingDesc& binding = bindings[res.m_Set][res.m_Binding];
            ProgramResourceBinding& program_resource_binding = program->m_ResourceBindings[res.m_Set][res.m_Binding];

            if (!binding.m_Taken)
            {
                binding.m_Binding = res.m_Binding;
                binding.m_Taken   = 1;

                program_resource_binding.m_Res         = &res;
                program_resource_binding.m_TypeInfos   = &stage_type_infos;
                program_resource_binding.m_StageFlags |= res.m_StageFlags;

                switch (res.m_BindingFamily)
                {
                    case BINDING_FAMILY_TEXTURE:
                    {
                        program_resource_binding.m_TextureUnit = info.m_TextureCount;
                        info.m_TextureCount++;
                        break;
                    }
                    case BINDING_FAMILY_STORAGE_BUFFER:
                    {
                        program_resource_binding.m_StorageBufferUnit = info.m_StorageBufferCount;
                        info.m_StorageBufferCount++;

                    #if 0
                        dmLogInfo("SSBO: name=%s, set=%d, binding=%d, ssbo-unit=%d", res.m_Name, res.m_Set, res.m_Binding, program_resource_binding.m_StorageBufferUnit);
                    #endif

                        break;
                    }
                    case BINDING_FAMILY_UNIFORM_BUFFER:
                    {
                        assert(res.m_Type.m_UseTypeIndex);
                        program_resource_binding.m_UniformBufferOffset = info.m_UniformDataSize;
                        program_resource_binding.m_BindingUserData     = AddUniformBufferLayout(program, &res, stage_type_infos.Begin(), stage_type_infos.Size());

                        info.m_UniformBufferCount++;
                        info.m_UniformDataSize        += res.m_BindingInfo.m_BlockSize;
                        info.m_UniformDataSizeAligned += DM_ALIGN(res.m_BindingInfo.m_BlockSize, ubo_alignment);
                        break;
                    }
                    case BINDING_FAMILY_GENERIC:
                    default:
                    {
                        break;
                    }
                }

                info.m_MaxSet     = dmMath::Max(info.m_MaxSet, (uint32_t) (res.m_Set + 1));
                info.m_MaxBinding = dmMath::Max(info.m_MaxBinding, (uint32_t) (res.m_Binding + 1));

            #if 0
                dmLogInfo("    name=%s, set=%d, binding=%d, data_offset=%d, texture_unit=%d", res.m_Name, res.m_Set, res.m_Binding, program_resource_binding.m_UniformBufferOffset, program_resource_binding.m_TextureUnit);
            #endif
            }
        }
    }

    void FillProgramResourceBindings(
        Program*                     program,
        ResourceBindingDesc          bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT],
        uint32_t                     ubo_alignment,
        uint32_t                     ssbo_alignment,
        ProgramResourceBindingsInfo& info)
    {
        if (program)
        {
            program->m_UniformBufferLayouts.SetCapacity(program->m_ShaderMeta.m_UniformBuffers.Capacity());

            FillProgramResourceBindings(program, program->m_ShaderMeta.m_UniformBuffers, program->m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);
            FillProgramResourceBindings(program, program->m_ShaderMeta.m_StorageBuffers, program->m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);
            FillProgramResourceBindings(program, program->m_ShaderMeta.m_Textures, program->m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);
        }
    }

    static uint32_t GetStd140BaseAlignment(dmGraphics::ShaderDesc::ShaderDataType type)
    {
        switch (type)
        {
            case ShaderDesc::SHADER_TYPE_FLOAT:
            case ShaderDesc::SHADER_TYPE_INT:
            case ShaderDesc::SHADER_TYPE_UINT:
            {
                return 4;
            }
            case ShaderDesc::SHADER_TYPE_VEC2:
            {
                return 8;
            }
            case ShaderDesc::SHADER_TYPE_VEC3:
            case ShaderDesc::SHADER_TYPE_VEC4:
            {
                return 16;
            }
            case ShaderDesc::SHADER_TYPE_MAT2:
            case ShaderDesc::SHADER_TYPE_MAT3:
            case ShaderDesc::SHADER_TYPE_MAT4:
            {
                return 16;
            }
            default:
            {
                return 16; // conservative default for structs
            }
        }
    }

    static uint32_t CalculateStd140MemberSize(const ShaderResourceTypeInfo* type_infos, const ShaderResourceMember& member, bool update_offsets)
    {
        uint32_t element_size = 0;

        if (member.m_Type.m_UseTypeIndex)
        {
            // Nested struct
            uint32_t struct_size = CalculateStd140StructSize(type_infos, member.m_Type.m_TypeIndex, update_offsets);

            // Structs are always rounded up to 16 in std140
            element_size = DM_ALIGN(struct_size, 16);
        }
        else
        {
            element_size = GetShaderTypeSize(member.m_Type.m_ShaderType);
        }

        // Arrays: stride rounded up to 16
        if (member.m_ElementCount > 1)
        {
            uint32_t stride = DM_ALIGN(element_size, 16);
            return stride * member.m_ElementCount;
        }

        return element_size;
    }

    static uint32_t CalculateStd140StructSize(const ShaderResourceTypeInfo* type_infos, uint32_t type_index, bool update_offsets)
    {
        const ShaderResourceTypeInfo& type_info = type_infos[type_index];

        const uint32_t STRUCT_ALIGNMENT = 16;
        uint32_t offset        = 0;
        uint32_t max_alignment = STRUCT_ALIGNMENT;

        for (uint32_t i = 0; i < type_info.m_MemberCount; ++i)
        {
            ShaderResourceMember& member = type_info.m_Members[i];

            uint32_t alignment = STRUCT_ALIGNMENT;

            if (!member.m_Type.m_UseTypeIndex)
            {
                alignment = GetStd140BaseAlignment(member.m_Type.m_ShaderType);
            }

            offset = DM_ALIGN(offset, alignment);

            if (update_offsets)
            {
                member.m_Offset = offset;
            }

            offset += CalculateStd140MemberSize(type_infos, member, update_offsets);

            max_alignment = dmMath::Max(max_alignment, alignment);
        }

        return DM_ALIGN(offset, max_alignment);
    }

    uint32_t GetUniformBufferTypeSize(uint32_t root_type_index, const ShaderResourceTypeInfo* type_infos, uint32_t num_type_infos)
    {
        assert(root_type_index < num_type_infos);
        uint32_t size = CalculateStd140StructSize(type_infos, root_type_index, false);

        // UBO size must always be aligned to 16 bytes
        return DM_ALIGN(size, 16);
    }

    static void HashTypeRecursive(uint32_t type_index, const ShaderResourceTypeInfo* types, uint32_t num_types, HashState32* hash_state, bool* visited)
    {
        assert(type_index < num_types);

        if (visited[type_index])
        {
            return;
        }

        visited[type_index] = true;

        const ShaderResourceTypeInfo& type = types[type_index];

        for (uint32_t j = 0; j < type.m_MemberCount; ++j)
        {
            const auto& member = type.m_Members[j];

            // Hash member layout
            dmHashUpdateBuffer32(hash_state, &member.m_Offset,       sizeof(member.m_Offset));
            dmHashUpdateBuffer32(hash_state, &member.m_ElementCount, sizeof(member.m_ElementCount));

            uint8_t use_type_index = member.m_Type.m_UseTypeIndex ? 1 : 0;
            dmHashUpdateBuffer32(hash_state, &use_type_index, sizeof(use_type_index));

            if (use_type_index)
            {
                uint32_t child_type = member.m_Type.m_TypeIndex;
                // Hash the type's name so the layout hash is independent of type array order
                // (shader reflection may order types differently than manually built layouts).
                dmhash_t child_name_hash = types[child_type].m_NameHash;
                dmHashUpdateBuffer32(hash_state, &child_name_hash, sizeof(child_name_hash));

                // Recurse into referenced type
                HashTypeRecursive(child_type, types, num_types, hash_state, visited);
            }
            else
            {
                ShaderDesc::ShaderDataType shader_type = member.m_Type.m_ShaderType;
                dmHashUpdateBuffer32(hash_state, &shader_type, sizeof(shader_type));
            }
        }
    }

    void UpdateShaderTypesOffsets(ShaderResourceTypeInfo* type_infos, uint32_t num_type_infos)
    {
        CalculateStd140StructSize(type_infos, 0, true);
    }

    void InitializeSetTextureAsyncState(SetTextureAsyncState& state)
    {
        state.m_Mutex = dmMutex::New();
    }

    void ResetSetTextureAsyncState(SetTextureAsyncState& state)
    {
        if (state.m_Mutex)
        {
            dmMutex::Delete(state.m_Mutex);
        }
    }

    uint16_t PushSetTextureAsyncState(SetTextureAsyncState& state, HTexture texture, TextureParams params, SetTextureAsyncCallback callback, void* user_data)
    {
        DM_MUTEX_SCOPED_LOCK(state.m_Mutex);
        if (state.m_Indices.Remaining() == 0)
        {
            state.m_Indices.SetCapacity(state.m_Indices.Capacity() + 64);
            state.m_Params.SetCapacity(state.m_Indices.Capacity());
            state.m_Params.SetSize(state.m_Params.Capacity());
        }

        uint16_t param_array_index = state.m_Indices.Pop();
        SetTextureAsyncParams& ap  = state.m_Params[param_array_index];
        ap.m_Texture               = texture;
        ap.m_Params                = params;
        ap.m_Callback              = callback;
        ap.m_UserData              = user_data;
        return param_array_index;
    }

    void PushSetTextureAsyncDeleteTexture(SetTextureAsyncState& state, HTexture texture)
    {
        DM_MUTEX_SCOPED_LOCK(state.m_Mutex);
        if (state.m_PostDeleteTextures.Full())
        {
            state.m_PostDeleteTextures.OffsetCapacity(64);
        }

        state.m_PostDeleteTextures.Push(texture);
    }

    SetTextureAsyncParams GetSetTextureAsyncParams(SetTextureAsyncState& state, uint16_t index)
    {
        DM_MUTEX_SCOPED_LOCK(state.m_Mutex);
        return state.m_Params[index];
    }

    void ReturnSetTextureAsyncIndex(SetTextureAsyncState& state, uint16_t index)
    {
        DM_MUTEX_SCOPED_LOCK(state.m_Mutex);
        state.m_Indices.Push(index);
    }

    void DeleteContext(HContext context)
    {
        g_functions.m_DeleteContext(context);
    }

    static Result TryInstallGraphicsAdapter(GraphicsAdapter* adapter)
    {
        if (g_adapter == adapter)
        {
            return RESULT_OK;
        }

        if (!adapter->m_IsSupportedCb())
        {
            return RESULT_ADAPTER_UNSUPPORTED;
        }

        // Replacing the function table requires the previous context to be deleted.
        assert(!g_adapter || !g_adapter->m_GetContextCb());
        if (g_adapter)
        {
            Finalize();
        }

        g_functions = adapter->m_RegisterCb();
        g_adapter = adapter;
        dmLogInfo("Installed graphics device '%s'", GetAdapterFamilyLiteral(g_adapter->m_Family));
        return RESULT_OK;
    }

    static Result InstallAdapterInternal(AdapterFamily family, bool use_explicit_family)
    {
        Result result = RESULT_ADAPTER_UNAVAILABLE;
        for (GraphicsAdapter* adapter = g_adapter_list; adapter; adapter = adapter->m_Next)
        {
            if (use_explicit_family && adapter->m_Family != family)
            {
                continue;
            }

            result = TryInstallGraphicsAdapter(adapter);
            if (use_explicit_family || result == RESULT_OK)
            {
                return result;
            }
        }

        return result;
    }

    Result InstallAdapter(AdapterFamily family)
    {
        return InstallAdapterInternal(family, true);
    }

    Result InstallAdapter()
    {
        return InstallAdapterInternal(ADAPTER_FAMILY_NONE, false);
    }

    AdapterFamily GetAdapterFamily(HGraphicsAdapter adapter)
    {
        if (!adapter)
        {
            return ADAPTER_FAMILY_NONE;
        }

        return adapter->m_Family;
    }

    AdapterFamily GetInstalledAdapterFamily()
    {
        return GetAdapterFamily(g_adapter);
    }

    uint32_t GetRegisteredAdaptersCount()
    {
        uint32_t adapter_count = 0;
        GraphicsAdapter* next = g_adapter_list;
        while (next)
        {
            adapter_count++;
            next = next->m_Next;
        }

        return adapter_count;
    }

    const HGraphicsAdapter GetRegisteredAdapter(uint32_t index)
    {
        uint32_t adapter_count = 0;
        GraphicsAdapter* next = g_adapter_list;
        while (next)
        {
            if (adapter_count == index)
            {
                return next;
            }

            adapter_count++;
            next = next->m_Next;
        }

        return 0;
    }

    void Finalize()
    {
        if (g_functions.m_Finalize)
        {
            g_functions.m_Finalize();
        }

        g_adapter = 0;
        memset(&g_functions, 0, sizeof(g_functions));
    }

    ///////////////////////////////////////////////////
    ////// PLATFORM / WINDOWS SPECIFIC FUNCTIONS //////

    HWindow GetWindow(HContext context)
    {
        return g_functions.m_GetWindow(context);
    }

    uint32_t GetWindowRefreshRate(HContext context)
    {
        return dmPlatform::GetWindowStateParam(g_functions.m_GetWindow(context), WINDOW_STATE_REFRESH_RATE);
    }

    uint32_t GetWindowStateParam(HContext context, WindowState state)
    {
        return dmPlatform::GetWindowStateParam(g_functions.m_GetWindow(context), state);
    }

    uint32_t GetWindowWidth(HContext context)
    {
        return dmPlatform::GetWindowWidth(g_functions.m_GetWindow(context));
    }

    uint32_t GetWindowHeight(HContext context)
    {
        return dmPlatform::GetWindowHeight(g_functions.m_GetWindow(context));
    }

    float GetDisplayScaleFactor(HContext context)
    {
        return dmPlatform::GetDisplayScaleFactor(g_functions.m_GetWindow(context));
    }

    void IconifyWindow(HContext context)
    {
        dmPlatform::IconifyWindow(g_functions.m_GetWindow(context));
    }

    void SetSwapInterval(HContext context, uint32_t swap_interval)
    {
        dmPlatform::SetSwapInterval(g_functions.m_GetWindow(context), swap_interval);
        if (g_functions.m_SetSwapInterval)
        {
            g_functions.m_SetSwapInterval(context, swap_interval);
        }
    }

    ///////////////////////////////////////////////////
    //////// BASE ADAPTER SPECIFIC FUNCTIONS //////////
    uint32_t GetUniformCount(HProgram prog)
    {
        Program* p = (Program*) prog;
        return p->m_Uniforms.Size();
    }

    void GetUniform(HProgram prog, uint32_t index, Uniform* uniform_desc)
    {
        Program* p = (Program*) prog;
        *uniform_desc = p->m_Uniforms[index];
    }

    // This function expects that the offsets are already calculated! I.e, if the types are created manually
    // you can use the UpdateShaderTypesOffsets function (graphics_private.h) first.
    UniformBufferLayout GetUniformBufferLayout(uint32_t root_type_index, const ShaderResourceTypeInfo* types, uint32_t num_types)
    {
        HashState32 hash_state;
        dmHashInit32(&hash_state, false);
        assert(root_type_index < num_types);

        bool* visited = (bool*)dmAlloca(sizeof(bool) * num_types);
        memset(visited, 0, sizeof(bool) * num_types);

        HashTypeRecursive(root_type_index, types, num_types, &hash_state, visited);

        return dmHashFinal32(&hash_state);
    }

    bool IsUniformBufferLayoutCompatible(UniformBufferLayout bound_layout, uint32_t bound_size, UniformBufferLayout program_layout, uint32_t program_size)
    {
        return bound_layout == program_layout && bound_size >= program_size;
    }

    void GetGraphicsContextLimits(HContext context, GraphicsContextLimits& limits)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        limits = gc->m_Limits;
    }

    void GetAdapterVersion(HContext context, uint16_t& major, uint16_t& minor)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        major = gc->m_AdapterVersionMajor;
        minor = gc->m_AdapterVersionMinor;
    }

    HTexture GetRenderTargetAttachment(HContext context, HRenderTarget render_target, RenderTargetAttachment attachment)
    {
        return GetRenderTargetTexture(context, render_target, GetAttachmentBufferType(attachment));
    }

    static HTexture GetColorTexture(const RenderTarget* rt, BufferType attachment)
    {
        if (!(rt->m_BufferTypes & attachment))
        {
            return 0;
        }
        const uint32_t slot = GetBufferTypeIndex(attachment);
        return rt->m_TextureColorResolve[slot] ? rt->m_TextureColorResolve[slot] : rt->m_TextureColor[slot];
    }

    Result GetRenderTargetTexture(HContext context, HRenderTarget render_target, BufferType attachment, HTexture* texture_out, CubeMapFace* face_out)
    {
        if (!context || !texture_out || !IsColorBufferType(attachment))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_AssetHandleContainerMutex);
        if (render_target == DM_RENDER_TARGET_CURRENTLY_BOUND)
        {
            render_target = context->m_BoundRenderTarget;
        }

        HTexture texture = DM_TEXTURE_BACKBUFFER;
        CubeMapFace face = CUBEMAP_FACE_POSITIVE_X;
        if (render_target == DM_RENDER_TARGET_BACKBUFFER)
        {
            if (attachment != BUFFER_TYPE_COLOR0_BIT)
            {
                return RESULT_INVALID_ARGUMENT;
            }
        }
        else
        {
            if (render_target > MAX_ASSET_HANDLE_VALUE || GetAssetType(render_target) != ASSET_TYPE_RENDER_TARGET)
            {
                return RESULT_INVALID_ARGUMENT;
            }

            const RenderTarget* rt = GetAssetFromContainer<RenderTarget>(context->m_AssetHandleContainer, render_target);
            if (!rt || !(rt->m_BufferTypes & attachment))
            {
                return RESULT_INVALID_ARGUMENT;
            }

            texture = GetColorTexture(rt, attachment);
            if (!texture)
            {
                return RESULT_NOT_SUPPORTED;
            }

            face = rt->m_CubeMapFace;
        }

        *texture_out = texture;
        if (face_out)
        {
            *face_out = face;
        }

        return RESULT_OK;
    }

    HTexture GetRenderTargetTexture(HContext context, HRenderTarget render_target, BufferType buffer_type)
    {
        if (!context || render_target > MAX_ASSET_HANDLE_VALUE || GetAssetType(render_target) != ASSET_TYPE_RENDER_TARGET)
        {
            return 0;
        }
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const RenderTarget* rt = GetAssetFromContainer<RenderTarget>(gc->m_AssetHandleContainer, render_target);
        if (!rt)
        {
            return 0;
        }

        if (IsColorBufferType(buffer_type))
        {
            return GetColorTexture(rt, buffer_type);
        }
        if (buffer_type == BUFFER_TYPE_DEPTH_BIT || buffer_type == BUFFER_TYPE_STENCIL_BIT)
        {
            HTexture texture = buffer_type == BUFFER_TYPE_DEPTH_BIT ? rt->m_TextureDepth : rt->m_TextureStencil;
            if (texture)
            {
                return texture;
            }
            if (rt->m_SampleCount > 1 && rt->m_TextureDepthStencil)
            {
                // A backend may keep a multisampled attachment here solely for depth/stencil tests.
                // Expose its handle only if shaders can sample it, read it as an input attachment,
                // or access it as a storage image.
                const Texture* attachment = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, rt->m_TextureDepthStencil);
                if (!attachment || !(attachment->m_UsageHintFlags & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE)))
                {
                    return 0;
                }
            }
            return rt->m_TextureDepthStencil;
        }

        return 0;
    }

    static inline const TextureParams* GetRenderTargetTextureParams(const RenderTarget* rt, BufferType buffer_type)
    {
        if (IsColorBufferType(buffer_type))
        {
            return &rt->m_ColorTextureParams[GetBufferTypeIndex(buffer_type)];
        }
        else if (buffer_type == BUFFER_TYPE_DEPTH_BIT)
        {
            return rt->m_DepthBufferParams.m_Width || rt->m_DepthBufferParams.m_Height ? &rt->m_DepthBufferParams : &rt->m_DepthStencilTextureParams;
        }
        else if (buffer_type == BUFFER_TYPE_STENCIL_BIT)
        {
            return rt->m_StencilBufferParams.m_Width || rt->m_StencilBufferParams.m_Height ? &rt->m_StencilBufferParams : &rt->m_DepthStencilTextureParams;
        }

        return 0;
    }

    void GetRenderTargetSize(HContext context, HRenderTarget render_target, BufferType buffer_type, uint32_t& width, uint32_t& height)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const RenderTarget* rt = GetAssetFromContainer<RenderTarget>(gc->m_AssetHandleContainer, render_target);
        const TextureParams* params = rt ? GetRenderTargetTextureParams(rt, buffer_type) : 0;

        width  = params ? params->m_Width : 0;
        height = params ? params->m_Height : 0;
    }

    uint32_t GetRenderTargetSampleCount(HContext context, HRenderTarget render_target)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const RenderTarget* rt = GetAssetFromContainer<RenderTarget>(gc->m_AssetHandleContainer, render_target);
        return rt ? GetDefaultSampleCount(rt->m_SampleCount) : 0;
    }

    TextureType GetRenderTargetTextureType(HContext context, HRenderTarget render_target)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const RenderTarget* rt = GetAssetFromContainer<RenderTarget>(gc->m_AssetHandleContainer, render_target);
        return rt ? rt->m_TextureType : TEXTURE_TYPE_2D;
    }

    uint16_t GetTextureWidth(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_Width : 0;
    }

    uint16_t GetTextureHeight(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_Height : 0;
    }

    uint16_t GetTextureDepth(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_Depth : 0;
    }

    uint16_t GetOriginalTextureWidth(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_OriginalWidth : 0;
    }

    uint16_t GetOriginalTextureHeight(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_OriginalHeight : 0;
    }

    uint8_t GetTextureMipmapCount(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_MipMapCount : 0;
    }

    TextureType GetTextureType(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_Type : TEXTURE_TYPE_2D;
    }

    uint32_t GetTextureStatusFlags(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        uint32_t flags = TEXTURE_STATUS_OK;
        if (t && dmAtomicGet32(&((Texture*)t)->m_DataState))
        {
            flags |= TEXTURE_STATUS_DATA_PENDING;
        }

        return flags;
    }

    uint8_t GetNumTextureHandles(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        if (!t)
        {
            return 0;
        }

        return (uint8_t)dmMath::Min<uint32_t>(255u, (uint32_t)t->m_NumTextureIds);
    }

    uint32_t GetTextureUsageHintFlags(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*)context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? (uint32_t)t->m_UsageHintFlags : 0;
    }

    Result GetTextureInfo(HContext context, HTexture texture, TextureInfo* info_out)
    {
        if (!context || !info_out)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        if (texture == DM_TEXTURE_BACKBUFFER)
        {
            // Use the acquired image dimensions until the adapter replaces it.
            // GL reads the live framebuffer.
            uint32_t width = context->m_AcquiredBackbufferWidth;
            uint32_t height = context->m_AcquiredBackbufferHeight;
            if (!width)
            {
                width = context->m_Window ? GetWindowWidth(context) : context->m_Width;
                height = context->m_Window ? GetWindowHeight(context) : context->m_Height;
            }
            if (width > UINT16_MAX || height > UINT16_MAX)
            {
                return RESULT_NOT_SUPPORTED;
            }
            TextureInfo info = {};
            info.m_Type        = TEXTURE_TYPE_2D;
            info.m_Format      = TEXTURE_FORMAT_BGRA8U;
            info.m_Width       = (uint16_t)width;
            info.m_Height      = (uint16_t)height;
            info.m_Depth       = 1;
            info.m_MipMapCount = 1;
            info.m_PageCount   = 1;
            *info_out = info;
            return RESULT_OK;
        }

        if (texture > MAX_ASSET_HANDLE_VALUE || GetAssetType(texture) != ASSET_TYPE_TEXTURE)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(context->m_AssetHandleContainer, texture);
        if (!t)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        info_out->m_Type           = t->m_Type;
        info_out->m_Format         = t->m_Format;
        info_out->m_UsageHintFlags = t->m_UsageHintFlags;
        info_out->m_Width          = t->m_Width;
        info_out->m_Height         = t->m_Height;
        info_out->m_Depth          = t->m_Depth;
        info_out->m_PageCount      = t->m_PageCount;
        info_out->m_MipMapCount    = t->m_MipMapCount;
        return RESULT_OK;
    }

    TextureInfo GetTextureInfo(HContext context, HTexture texture)
    {
        TextureInfo info = {};
        GetTextureInfo(context, texture, &info);
        return info;
    }

    bool IsTextureUploadValid(HContext context, HTexture texture, const TextureParams& params)
    {
        if (texture == DM_TEXTURE_BACKBUFFER)
        {
            return false;
        }
        const TextureInfo info = GetTextureInfo(context, texture);
        if (info.m_Type != TEXTURE_TYPE_2D || info.m_Depth > 1 || info.m_PageCount > 1 || !info.m_Width || !info.m_Height)
        {
            return false;
        }

        if (!params.m_Width || !params.m_Height || params.m_Width > GetMaxTextureSize(context) || params.m_Height > GetMaxTextureSize(context))
        {
            return false;
        }

        // A full level-zero upload can resize the texture. Other uploads must fit
        // the current size, including after an earlier queued resize.
        if (params.m_SubUpdate || params.m_MipMap != 0)
        {
            if (params.m_MipMap >= GetMipmapCount(dmMath::Max(info.m_Width, info.m_Height)))
            {
                return false;
            }

            const uint32_t width = dmMath::Max(1u, (uint32_t)GetMipmapSize(info.m_Width, params.m_MipMap));
            const uint32_t height = dmMath::Max(1u, (uint32_t)GetMipmapSize(info.m_Height, params.m_MipMap));
            if (params.m_SubUpdate)
            {
                if (params.m_X > width || params.m_Width > width - params.m_X || params.m_Y > height || params.m_Height > height - params.m_Y)
                {
                    return false;
                }
            }
            else if (params.m_Width != width || params.m_Height != height)
            {
                return false;
            }
        }

        return g_functions.m_IsTextureUploadValid(context, texture, params);
    }

    // SDK-friendly overload that preserves the Vector4-based adapter API.
    void SetConstantM4(HContext context, const dmVMath::Matrix4* data, int count, HUniformLocation base_location)
    {
        SetConstantM4(context, reinterpret_cast<const dmVMath::Vector4*>(data), count, base_location);
    }

    ///////////////////////////////////////////////////
    ////////// ADAPTER SPECIFIC FUNCTIONS /////////////
    void CloseWindow(HContext context)
    {
        g_functions.m_CloseWindow(context);
    }

    uint32_t GetDisplayDpi(HContext context)
    {
        return g_functions.m_GetDisplayDpi(context);
    }

    uint32_t GetWidth(HContext context)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        return gc->m_Width;
    }

    uint32_t GetHeight(HContext context)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        return gc->m_Height;
    }

    void SetWindowSize(HContext context, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0)
        {
            HWindow window = g_functions.m_GetWindow(context);
            if (dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED))
            {
                dmPlatform::SetWindowSize(window, width, height);
            }

            return;
        }

        g_functions.m_SetWindowSize(context, width, height);
    }

    void ResizeWindow(HContext context, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0)
        {
            HWindow window = g_functions.m_GetWindow(context);
            if (dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED))
            {
                dmPlatform::SetWindowSize(window, width, height);
            }

            return;
        }

        g_functions.m_ResizeWindow(context, width, height);
    }

    void GetDefaultTextureFilters(HContext context, TextureFilter& out_min_filter, TextureFilter& out_mag_filter)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        out_min_filter = gc->m_DefaultTextureMinFilter;
        out_mag_filter = gc->m_DefaultTextureMagFilter;
    }

    void BeginFrame(HContext context)
    {
        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_BeginFrame(context);
    }

    void Flip(HContext context)
    {
        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_Flip(context);
        context->m_AcquiredBackbufferWidth = 0;
        context->m_AcquiredBackbufferHeight = 0;
    }

    static void WarnBackbufferDepthStencilDisabled(HContext context)
    {
        if (!context->m_DepthStencilWarningIssued)
        {
            dmLogWarning("Depth and stencil operations on the main framebuffer are ignored because 'graphics.depth_stencil_enable' is disabled.");
            context->m_DepthStencilWarningIssued = 1;
        }
    }

    static uint32_t FilterBackbufferFlags(HContext context, uint32_t flags)
    {
        const uint32_t depth_stencil = BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
        if (flags & depth_stencil)
        {
            WarnBackbufferDepthStencilDisabled(context);
            flags &= ~depth_stencil;
        }

        return flags;
    }

    void Clear(HContext context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        if (context->m_DisableDepthStencil && !context->m_BoundRenderTarget)
        {
            flags = FilterBackbufferFlags(context, flags);
            if (!flags)
            {
                return;
            }
        }

        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_Clear(context, flags, red, green, blue, alpha, depth, stencil);
    }

    HVertexBuffer NewVertexBuffer(HContext context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        return g_functions.m_NewVertexBuffer(context, size, data, buffer_usage);
    }

    void DeleteVertexBuffer(HVertexBuffer buffer)
    {
        g_functions.m_DeleteVertexBuffer(buffer);
    }

    void SetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        g_functions.m_SetVertexBufferData(buffer, size, data, buffer_usage);
    }

    void SetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (size == 0)
        {
            return;
        }

        g_functions.m_SetVertexBufferSubData(buffer, offset, size, data);
    }

    uint32_t GetVertexBufferSize(HVertexBuffer buffer)
    {
        Buffer* buffer_ptr = (Buffer*) buffer;
        return buffer_ptr ? buffer_ptr->m_Size : 0;
    }

    uint32_t GetMaxElementsVertices(HContext context)
    {
        return g_functions.m_GetMaxElementsVertices(context);
    }

    HIndexBuffer NewIndexBuffer(HContext context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        return g_functions.m_NewIndexBuffer(context, size, data, buffer_usage);
    }

    void DeleteIndexBuffer(HIndexBuffer buffer)
    {
        g_functions.m_DeleteIndexBuffer(buffer);
    }

    void SetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        g_functions.m_SetIndexBufferData(buffer, size, data, buffer_usage);
    }

    void SetIndexBufferSubData(HIndexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (size == 0)
        {
            return;
        }

        g_functions.m_SetIndexBufferSubData(buffer, offset, size, data);
    }

    uint32_t GetIndexBufferSize(HIndexBuffer buffer)
    {
        Buffer* buffer_ptr = (Buffer*) buffer;
        return buffer_ptr ? buffer_ptr->m_Size : 0;
    }

    bool IsIndexBufferFormatSupported(HContext context, IndexBufferFormat format)
    {
        return g_functions.m_IsIndexBufferFormatSupported(context, format);
    }

    uint32_t GetMaxElementsIndices(HContext context)
    {
        return g_functions.m_GetMaxElementsIndices(context);
    }

    HVertexDeclaration NewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration)
    {
        return g_functions.m_NewVertexDeclaration(context, stream_declaration);
    }

    HVertexDeclaration NewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        return NewVertexDeclaration(context, stream_declaration, stride, 0);
    }

    HVertexDeclaration NewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride, const uint32_t* stream_offsets)
    {
        HVertexDeclaration declaration = g_functions.m_NewVertexDeclarationStride(context, stream_declaration, stride);
        if (declaration && stream_offsets)
        {
            for (uint32_t i = 0; i < declaration->m_StreamCount; ++i)
            {
                declaration->m_Streams[i].m_Offset = (uint16_t) stream_offsets[i];
            }
        }
        return declaration;
    }

    void EnableVertexDeclaration(HContext context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        g_functions.m_EnableVertexDeclaration(context, vertex_declaration, binding_index, base_offset, program);
    }

    void DisableVertexDeclaration(HContext context, HVertexDeclaration vertex_declaration)
    {
        g_functions.m_DisableVertexDeclaration(context, vertex_declaration);
    }

    void EnableVertexBuffer(HContext context, HVertexBuffer vertex_buffer, uint32_t binding_index)
    {
        return g_functions.m_EnableVertexBuffer(context, vertex_buffer, binding_index);
    }

    void DisableVertexBuffer(HContext context, HVertexBuffer vertex_buffer)
    {
        g_functions.m_DisableVertexBuffer(context, vertex_buffer);
    }

    void DrawElements(HContext context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
    {
        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_DrawElements(context, prim_type, first, count, type, index_buffer, instance_count);
    }

    void Draw(HContext context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_Draw(context, prim_type, first, count, instance_count);
    }

    void DispatchCompute(HContext context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_DispatchCompute(context, group_count_x, group_count_y, group_count_z);
    }

    bool PrepareComputePipeline(HContext context, HProgram program)
    {
        // Adapters without a separate pipeline step are ready after NewProgram.
        return !g_functions.m_PrepareComputePipeline || g_functions.m_PrepareComputePipeline(context, program);
    }

    static HProgram NewProgramWithStorageBufferLimits(HContext context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        GraphicsContextLimits limits;
        GetGraphicsContextLimits(context, limits);
        const uint32_t stages[] = { SHADER_STAGE_FLAG_VERTEX, SHADER_STAGE_FLAG_FRAGMENT, SHADER_STAGE_FLAG_COMPUTE };
        const char* stage_names[] = { "vertex", "fragment", "compute" };
        for (uint32_t stage = 0; stage < DM_ARRAY_SIZE(stages); ++stage)
        {
            uint32_t count = 0;
            for (uint32_t i = 0; i < ddf->m_Reflection.m_StorageBuffers.m_Count; ++i)
            {
                if (ddf->m_Reflection.m_StorageBuffers[i].m_StageFlags & stages[stage])
                {
                    ++count;
                }
            }

            if (count > limits.m_MaxStorageBuffersPerStage)
            {
                if (error_buffer && error_buffer_size)
                {
                    dmSnPrintf(error_buffer, error_buffer_size, "%s shader requires %u storage buffers; device limit is %u.", stage_names[stage], count, limits.m_MaxStorageBuffersPerStage);
                }

                return 0;
            }
        }

        return NewProgram(context, ddf, error_buffer, error_buffer_size);
    }

    static void CreateVisibleInstanceProgram(HProgram program, ShaderDesc* ddf)
    {
        Program* base = (Program*)program;
        base->m_VisibleInstanceProgram = 0;
        // DX12 uses compute culling and ExecuteIndirect with compacted matrices.
        // Its visible-ID variant needs a separate HLSL root signature, so Bob
        // emits the companion only for MSL, SPIR-V and WGSL.
        AdapterFamily family = GetInstalledAdapterFamily();
        if (!ddf->m_VisibleInstanceProgram.m_Count ||
            (family != ADAPTER_FAMILY_METAL && family != ADAPTER_FAMILY_VULKAN && family != ADAPTER_FAMILY_WEBGPU))
        {
            return;
        }

        // The shader resource releases its ShaderDesc after loading. Keep a copy
        // of the variant until a material requests it with a matching world matrix.
        VisibleInstanceProgram* companion = new VisibleInstanceProgram;
        companion->m_Program = 0;
        companion->m_Attribute = ddf->m_VisibleInstanceAttribute;
        companion->m_ByteCount = ddf->m_VisibleInstanceProgram.m_Count;
        companion->m_Bytes = new uint8_t[companion->m_ByteCount];
        memcpy(companion->m_Bytes, ddf->m_VisibleInstanceProgram.m_Data, companion->m_ByteCount);
        base->m_VisibleInstanceProgram = companion;
    }

    static void DeleteVisibleInstanceProgram(HContext context, VisibleInstanceProgram* companion)
    {
        if (!companion)
        {
            return;
        }

        if (companion->m_Program)
        {
            DeleteProgram(context, companion->m_Program);
        }

        delete[] companion->m_Bytes;
        delete companion;
    }

    void LoadVisibleInstanceProgram(HContext context, HProgram program, dmhash_t world_attribute)
    {
        VisibleInstanceProgram* companion = ((Program*)program)->m_VisibleInstanceProgram;
        // A shared shader's matrix may have a different semantic in this material.
        if (!companion || companion->m_Attribute != world_attribute || !companion->m_Bytes)
        {
            return;
        }

        ShaderDesc* variant = 0;
        if (dmDDF::LoadMessage(companion->m_Bytes, companion->m_ByteCount, &variant) == dmDDF::RESULT_OK)
        {
            char error[512] = {};
            companion->m_Program = NewProgramWithStorageBufferLimits(context, variant, error, sizeof(error));
            if (!companion->m_Program)
            {
                dmLogWarning("Visible-instance shader unavailable; using matrix compaction: %s", error);
            }

            dmDDF::FreeMessage(variant);
        }

        // Discard the bytes even on failure so loading is attempted once per shader load.
        // A null program selects matrix compaction on subsequent draws.
        delete[] companion->m_Bytes;
        companion->m_Bytes = 0;
    }

    HProgram GetVisibleInstanceProgram(HProgram program, dmhash_t world_attribute)
    {
        VisibleInstanceProgram* companion = ((Program*)program)->m_VisibleInstanceProgram;
        return companion && companion->m_Attribute == world_attribute ? companion->m_Program : 0;
    }

    HProgram NewProgram(HContext context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        HProgram program = g_functions.m_NewProgram(context, ddf, error_buffer, error_buffer_size);
        if (program)
        {
            GraphicsContext* gc = (GraphicsContext*) context;
            ((Program*) program)->m_Version = ++gc->m_ProgramVersion;
            CreateVisibleInstanceProgram(program, ddf);
        }

        return program;
    }

    void DeleteProgram(HContext context, HProgram program)
    {
        DeleteVisibleInstanceProgram(context, ((Program*)program)->m_VisibleInstanceProgram);
        DestroyProgram((Program*)program);
        g_functions.m_DeleteProgram(context, program);
    }

    ShaderDesc::Language GetProgramLanguage(HProgram program)
    {
        return g_functions.m_GetProgramLanguage(program);
    }

    bool IsShaderLanguageSupported(HContext context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
        return g_functions.m_IsShaderLanguageSupported(context, language, shader_type);
    }

    void EnableProgram(HContext context, HProgram program)
    {
        g_functions.m_EnableProgram(context, program);
    }

    void DisableProgram(HContext context)
    {
        g_functions.m_DisableProgram(context);
    }

    bool ReloadProgram(HContext context, HProgram program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        VisibleInstanceProgram* visible_program = ((Program*)program)->m_VisibleInstanceProgram;
        bool companion_requested = visible_program && !visible_program->m_Bytes;
        dmhash_t world_attribute = visible_program ? visible_program->m_Attribute : 0;
        // DX12 constructs a replacement first, preserving the active program on a failed reload.
        if (GetInstalledAdapterFamily() != ADAPTER_FAMILY_DIRECTX)
        {
            DestroyProgram((Program*)program);
        }

        bool result = g_functions.m_ReloadProgram(context, program, ddf, error_buffer, error_buffer_size);
        GraphicsContext* gc = (GraphicsContext*) context;
        ((Program*) program)->m_Version = ++gc->m_ProgramVersion;
        if (result)
        {
            DeleteVisibleInstanceProgram(context, visible_program);
            CreateVisibleInstanceProgram(program, ddf);
            // Recreate a previously requested companion during shader reload.
            if (companion_requested)
            {
                LoadVisibleInstanceProgram(context, program, world_attribute);
            }
        }
        else
        {
            ((Program*)program)->m_VisibleInstanceProgram = visible_program;
        }

        return result;
    }

    uint32_t GetAttributeCount(HProgram prog)
    {
        return g_functions.m_GetAttributeCount(prog);
    }

    void GetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        return g_functions.m_GetAttribute(prog, index, name_hash, type, element_count, num_values, location);
    }

    void SetConstantV4(HContext context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        g_functions.m_SetConstantV4(context, data, count, base_location);
    }

    void SetConstantM4(HContext context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        g_functions.m_SetConstantM4(context, data, count, base_location);
    }

    void SetSampler(HContext context, HUniformLocation location, int32_t unit)
    {
        g_functions.m_SetSampler(context, location, unit);
    }

    HUniformLocation FindUniformLocation(HProgram program, dmhash_t name_hash)
    {
        uint32_t uniform_count = GetUniformCount(program);
        for (uint32_t i = 0; i < uniform_count; ++i)
        {
            Uniform uniform;
            GetUniform(program, i, &uniform);
            if (uniform.m_NameHash == name_hash)
            {
                return uniform.m_Location;
            }
        }

        return INVALID_UNIFORM_LOCATION;
    }

    HUniformLocation FindUniformLocation(HProgram program, const char* name)
    {
        dmhash_t name_hash = dmHashString64(name);
        return FindUniformLocation(program, name_hash);
    }

    void SetViewport(HContext context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        g_functions.m_SetViewport(context, x, y, width, height);
    }

    void EnableState(HContext context, State state)
    {
        if (context->m_DisableDepthStencil && !context->m_BoundRenderTarget && (state == STATE_DEPTH_TEST || state == STATE_STENCIL_TEST))
        {
            WarnBackbufferDepthStencilDisabled(context);
        }

        g_functions.m_EnableState(context, state);
    }

    void DisableState(HContext context, State state)
    {
        g_functions.m_DisableState(context, state);
    }

    void SetBlendFunc(HContext context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        g_functions.m_SetBlendFunc(context, source_factor, destinaton_factor);
    }

    void SetBlendFuncSeparate(HContext context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        g_functions.m_SetBlendFuncSeparate(context, src_factor_color, dst_factor_color, src_factor_alpha, dst_factor_alpha);
    }

    void SetBlendEquationSeparate(HContext context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        g_functions.m_SetBlendEquationSeparate(context, equation_color, equation_alpha);
    }

    void SetColorMask(HContext context, bool red, bool green, bool blue, bool alpha)
    {
        g_functions.m_SetColorMask(context, red, green, blue, alpha);
    }

    void SetDepthMask(HContext context, bool enable_mask)
    {
        g_functions.m_SetDepthMask(context, enable_mask);
    }

    void SetDepthFunc(HContext context, CompareFunc func)
    {
        g_functions.m_SetDepthFunc(context, func);
    }

    void SetScissor(HContext context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        g_functions.m_SetScissor(context, x, y, width, height);
    }

    void SetStencilMask(HContext context, uint32_t mask)
    {
        g_functions.m_SetStencilMask(context, mask);
    }

    void SetStencilFunc(HContext context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        g_functions.m_SetStencilFunc(context, func, ref, mask);
    }

    void SetStencilFuncSeparate(HContext context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        g_functions.m_SetStencilFuncSeparate(context, face_type, func, ref, mask);
    }

    void SetStencilOp(HContext context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        g_functions.m_SetStencilOp(context, sfail, dpfail, dppass);
    }

    void SetStencilOpSeparate(HContext context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        g_functions.m_SetStencilOpSeparate(context, face_type, sfail, dpfail, dppass);
    }

    void SetCullFace(HContext context, FaceType face_type)
    {
        g_functions.m_SetCullFace(context, face_type);
    }

    void SetFaceWinding(HContext context, FaceWinding face_winding)
    {
        g_functions.m_SetFaceWinding(context, face_winding);
    }

    void SetPolygonOffset(HContext context, float factor, float units)
    {
        g_functions.m_SetPolygonOffset(context, factor, units);
    }

    HRenderTarget NewRenderTarget(HContext context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        RenderTargetCreationParams normalized_params;
        if (!PrepareRenderTargetParams(buffer_type_flags, params, normalized_params))
        {
            return 0;
        }

        HRenderTarget handle = g_functions.m_NewRenderTarget(context, buffer_type_flags, normalized_params);
        if (handle)
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_AssetHandleContainerMutex);
            RenderTarget* rt = GetAssetFromContainer<RenderTarget>(context->m_AssetHandleContainer, handle);
            rt->m_BufferTypes = buffer_type_flags;
            if (context->m_RenderTargets.Full())
            {
                context->m_RenderTargets.OffsetCapacity(8);
            }
            context->m_RenderTargets.Push(handle);
        }
        return handle;
    }

    void DeleteRenderTarget(HContext context, HRenderTarget render_target)
    {
        GraphicsContext* graphics_context = (GraphicsContext*) context;
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(graphics_context->m_AssetHandleContainerMutex);
            dmArray<HRenderTarget>& render_targets = graphics_context->m_RenderTargets;
            for (uint32_t i = 0; i < render_targets.Size(); ++i)
            {
                if (render_targets[i] == render_target)
                {
                    render_targets.EraseSwap(i);
                    break;
                }
            }
        }
        g_functions.m_DeleteRenderTarget(context, render_target);
        if (context->m_BoundRenderTarget == render_target)
        {
            context->m_BoundRenderTarget = DM_RENDER_TARGET_BACKBUFFER;
        }
    }

    void SetRenderTarget(HContext context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        if (params.m_CubeMapFace < CUBEMAP_FACE_POSITIVE_X || params.m_CubeMapFace >= CUBEMAP_FACE_COUNT)
        {
            dmLogError("Invalid cubemap render-target face: %d.", params.m_CubeMapFace);
            return;
        }

        if (params.m_CubeMapFace != CUBEMAP_FACE_POSITIVE_X &&
            (!render_target || GetRenderTargetTextureType(context, render_target) != TEXTURE_TYPE_CUBE_MAP))
        {
            dmLogError("A cubemap face can only be selected on a cubemap render target.");
            return;
        }

        RenderTargetBindingParams binding = params;
        if (context->m_DisableDepthStencil && !render_target)
        {
            binding.m_TransientBufferTypes = FilterBackbufferFlags(context, binding.m_TransientBufferTypes);
        }

        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_SetRenderTarget(context, render_target, binding);
    }

    void SetRenderTargetSize(HContext context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        if (GetRenderTargetTextureType(context, render_target) == TEXTURE_TYPE_CUBE_MAP && width != height)
        {
            dmLogError("Cubemap render target dimensions must be square.");
            return;
        }

        g_functions.m_SetRenderTargetSize(context, render_target, width, height);
    }

    bool IsTextureFormatSupported(HContext context, TextureFormat format)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        uint32_t format_index = (uint32_t) format;
        return format_index < TEXTURE_FORMAT_COUNT && (gc->m_TextureFormatSupport & (1ULL << format_index)) != 0;
    }

    HTexture NewTexture(HContext context, const TextureCreationParams& params)
    {
        DM_MEMORY_SCOPE("Graphics/Texture");
        return g_functions.m_NewTexture(context, params);
    }

    void DeleteTexture(HContext context, HTexture t)
    {
        if (t != DM_TEXTURE_BACKBUFFER)
        {
            g_functions.m_DeleteTexture(context, t);
        }
    }

    void SetTexture(HContext context, HTexture texture, const TextureParams& params)
    {
        if (texture != DM_TEXTURE_BACKBUFFER)
        {
            DM_MEMORY_SCOPE("Graphics");
            g_functions.m_SetTexture(context, texture, params);
        }
    }

    void SetTextureAsync(HContext context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        if (texture != DM_TEXTURE_BACKBUFFER)
        {
            DM_MEMORY_SCOPE("Graphics");
            g_functions.m_SetTextureAsync(context, texture, params, callback, user_data);
        }
    }

    void SetTextureParams(HContext context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, float max_anisotropy)
    {
        SetTextureParams(context, texture, minfilter, magfilter, uwrap, vwrap, uwrap, max_anisotropy);
    }

    void SetTextureParams(HContext context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        if (texture != DM_TEXTURE_BACKBUFFER)
        {
            DM_MEMORY_SCOPE("Graphics");
            g_functions.m_SetTextureParams(context, texture, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
        }
    }

    uint32_t GetTextureResourceSize(HContext context, HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*) context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_ResourceSize : 0;
    }

    void EnableTexture(HContext context, uint32_t unit, uint8_t id_index, HTexture texture)
    {
        if (texture != DM_TEXTURE_BACKBUFFER)
        {
            g_functions.m_EnableTexture(context, unit, id_index, texture);
        }
    }

    void DisableTexture(HContext context, uint32_t unit, HTexture texture)
    {
        if (texture != DM_TEXTURE_BACKBUFFER)
        {
            g_functions.m_DisableTexture(context, unit, texture);
        }
    }

    uint32_t GetMaxTextureSize(HContext context)
    {
        return g_functions.m_GetMaxTextureSize(context);
    }

    PixelReadbackLayout GetReadbackLayout(const PixelReadback& read, TextureFormat storage_format, uint32_t row_alignment, uint32_t slice_alignment)
    {
        assert(row_alignment && !(row_alignment & (row_alignment - 1)));
        assert(slice_alignment && !(slice_alignment & (slice_alignment - 1)));
        PixelReadbackLayout layout;
        layout.m_Format     = storage_format;
        layout.m_PixelSize  = GetTextureFormatBitsPerPixel(storage_format) / 8;
        layout.m_RowPitch   = (read.m_Params.m_Width * layout.m_PixelSize + row_alignment - 1) & ~(row_alignment - 1);
        layout.m_SlicePitch = ((uint64_t)layout.m_RowPitch * read.m_Params.m_Height + slice_alignment - 1) & ~(uint64_t)(slice_alignment - 1);
        layout.m_BufferSize = layout.m_SlicePitch * read.m_SliceCount;
        return layout;
    }

    static void CopyReadbackRow(const PixelReadback& read, const PixelReadbackLayout& layout, bool swizzle, const uint8_t* src, uint8_t* dst)
    {
        const uint32_t width = read.m_Params.m_Width;
        const uint32_t bytes = read.m_RowSize / width;
        if (swizzle)
        {
            CopySwizzledPixels(src, dst, width);
        }
        else if (layout.m_Format == TEXTURE_FORMAT_RGBA32F &&
                 (read.m_Format == TEXTURE_FORMAT_R16F || read.m_Format == TEXTURE_FORMAT_RG16F ||
                  read.m_Format == TEXTURE_FORMAT_RGB16F || read.m_Format == TEXTURE_FORMAT_RGBA16F))
        {
            // GLES may expose half-float attachments only as four float32 components.
            for (uint32_t x = 0; x < width; ++x)
            {
                for (uint32_t c = 0; c < bytes / sizeof(uint16_t); ++c)
                {
                    float value;
                    memcpy(&value, src + x * layout.m_PixelSize + c * sizeof(float), sizeof(value));
                    const uint16_t half = dmMath::FloatToHalf(value);
                    memcpy(dst + x * bytes + c * sizeof(half), &half, sizeof(half));
                }
            }
        }
        else if (layout.m_Format == TEXTURE_FORMAT_RGBA &&
                 (read.m_Format == TEXTURE_FORMAT_RGB_16BPP || read.m_Format == TEXTURE_FORMAT_RGBA_16BPP))
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const uint8_t* p = src + x * 4;
                const uint16_t pixel = read.m_Format == TEXTURE_FORMAT_RGB_16BPP
                    ? ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3)
                    : ((p[0] >> 4) << 12) | ((p[1] >> 4) << 8) | ((p[2] >> 4) << 4) | (p[3] >> 4);
                memcpy(dst + x * sizeof(pixel), &pixel, sizeof(pixel));
            }
        }
        else if (layout.m_PixelSize == bytes)
        {
            if (src != dst)
            {
                memcpy(dst, src, read.m_RowSize);
            }
        }
        else
        {
            // Some adapters store extra channels for RGB and single-channel formats.
            assert(bytes < layout.m_PixelSize);
            for (uint32_t x = 0; x < width; ++x)
            {
                memcpy(dst + x * bytes, src + x * layout.m_PixelSize, bytes);
            }
        }
    }

    void CopyReadback(const PixelReadback& read, const PixelReadbackLayout& layout, const void* src, void* dst)
    {
        const uint32_t height = read.m_Params.m_Height;
        const uint32_t slice_size = read.m_RowSize * height;
        const bool swizzle = (layout.m_Format == TEXTURE_FORMAT_RGBA && read.m_Format == TEXTURE_FORMAT_BGRA8U) ||
                             (layout.m_Format == TEXTURE_FORMAT_BGRA8U && read.m_Format == TEXTURE_FORMAT_RGBA);
        const bool packed = layout.m_RowPitch == read.m_RowSize && layout.m_SlicePitch == slice_size;
        if (packed && !read.m_FlipRows && !swizzle)
        {
            if (src != dst)
            {
                memcpy(dst, src, slice_size * read.m_SliceCount);
            }
            return;
        }

        // GL writes directly into the caller's packed buffer. Save one row when flipping in place.
        const bool swap_rows = src == dst && read.m_FlipRows;
        assert(src != dst || packed);
        dmArray<uint8_t> scratch;
        if (swap_rows)
        {
            scratch.SetCapacity(read.m_RowSize);
            scratch.SetSize(read.m_RowSize);
        }
        for (uint32_t i = 0; i < read.m_SliceCount; ++i)
        {
            const uint8_t* in = (const uint8_t*)src + i * layout.m_SlicePitch;
            uint8_t* out = (uint8_t*)dst + i * slice_size;
            const uint32_t row_count = swap_rows ? (height + 1) / 2 : height;
            for (uint32_t row = 0; row < row_count; ++row)
            {
                const uint32_t y = read.m_FlipRows ? height - 1 - row : row;
                uint8_t* to = out + row * read.m_RowSize;
                if (swap_rows && y != row)
                {
                    memcpy(scratch.Begin(), to, read.m_RowSize);
                }
                CopyReadbackRow(read, layout, swizzle, in + (size_t)y * layout.m_RowPitch, to);
                if (swap_rows && y != row)
                {
                    CopyReadbackRow(read, layout, swizzle, scratch.Begin(), out + y * read.m_RowSize);
                }
            }
        }
    }

    static Result PrepareReadback(const TextureInfo& info, TextureFormat output_format, PixelReadback& read, uint32_t* size_out)
    {
        ReadbackParams& p = read.m_Params;
        const bool image = info.m_Type == TEXTURE_TYPE_2D || info.m_Type == TEXTURE_TYPE_IMAGE_2D || info.m_Type == TEXTURE_TYPE_TEXTURE_2D;
        const bool cube = info.m_Type == TEXTURE_TYPE_CUBE_MAP || info.m_Type == TEXTURE_TYPE_TEXTURE_CUBE;
        const bool array = info.m_Type == TEXTURE_TYPE_2D_ARRAY || info.m_Type == TEXTURE_TYPE_TEXTURE_2D_ARRAY;
        const bool volume = IsTextureType3D(info.m_Type) || info.m_Type == TEXTURE_TYPE_TEXTURE_3D;
        if (!(image || cube || array || volume) || (uint32_t)info.m_Format >= TEXTURE_FORMAT_COUNT ||
            (p.m_Origin != READBACK_ORIGIN_TEXTURE && p.m_Origin != READBACK_ORIGIN_TOP_LEFT) ||
            !info.m_Width || !info.m_Height || (volume && !info.m_Depth) || p.m_MipMap >= info.m_MipMapCount || p.m_MipMap >= 16 ||
            (uint32_t)p.m_CubeMapFace >= (cube ? (uint32_t)CUBEMAP_FACE_COUNT : 1u))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        const uint32_t w = dmMath::Max(1u, (uint32_t)info.m_Width >> p.m_MipMap);
        const uint32_t h = dmMath::Max(1u, (uint32_t)info.m_Height >> p.m_MipMap);
        const uint32_t d = volume ? dmMath::Max(1u, (uint32_t)info.m_Depth >> p.m_MipMap) : 1;
        const uint32_t layers = array ? info.m_PageCount : 1;
        if (p.m_X >= w || p.m_Y >= h || p.m_Z >= d || p.m_Slice >= layers ||
            p.m_Width > w - p.m_X || p.m_Height > h - p.m_Y || !p.m_Depth || p.m_Depth > d - p.m_Z ||
            !p.m_LayerCount || p.m_LayerCount > layers - p.m_Slice)
        {
            return RESULT_INVALID_ARGUMENT;
        }
        if (!p.m_Width)
        {
            p.m_Width = (uint16_t)(w - p.m_X);
        }
        if (!p.m_Height)
        {
            p.m_Height = (uint16_t)(h - p.m_Y);
        }

        if (IsTextureFormatCompressed(info.m_Format) || info.m_Format == TEXTURE_FORMAT_DEPTH || info.m_Format == TEXTURE_FORMAT_STENCIL ||
            (info.m_UsageHintFlags & TEXTURE_USAGE_FLAG_MEMORYLESS))
        {
            return RESULT_NOT_SUPPORTED;
        }

        read.m_Format = output_format;
        read.m_RowSize = GetTextureFormatDataSize(output_format, p.m_Width, 1);
        read.m_SliceCount = p.m_Depth * p.m_LayerCount;
        const uint64_t size = (uint64_t)read.m_RowSize * p.m_Height * read.m_SliceCount;
        if (size > UINT32_MAX)
        {
            return RESULT_BUFFER_TOO_SMALL;
        }

        if (cube)
        {
            p.m_Slice = (uint16_t)p.m_CubeMapFace;
        }

        *size_out = (uint32_t)size;
        return RESULT_OK;
    }

    uint32_t GetTextureReadbackSize(const TextureInfo& info, const ReadbackParams& params)
    {
        PixelReadback read = {};
        read.m_Params = params;
        uint32_t size;
        return PrepareReadback(info, info.m_Format, read, &size) == RESULT_OK ? size : 0;
    }

    static bool IsOpenGLAdapter()
    {
        const AdapterFamily family = GetInstalledAdapterFamily();
        return family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES;
    }

    Result ReadTexture(HContext context, HTexture texture, const ReadbackParams& params, void* buffer, uint32_t buffer_size)
    {
        if (!buffer)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        TextureInfo info;
        Result result = GetTextureInfo(context, texture, &info);
        if (result != RESULT_OK)
        {
            return result;
        }

        const bool backbuffer = texture == DM_TEXTURE_BACKBUFFER;
        if (backbuffer && !IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
        {
            return RESULT_NOT_SUPPORTED;
        }

        PixelReadback read = {};
        read.m_Texture = backbuffer ? 0 : texture;
        read.m_Params = params;
        uint32_t size;
        result = PrepareReadback(info, info.m_Format, read, &size);
        if (result != RESULT_OK)
        {
            return result;
        }

        if (buffer_size < size)
        {
            return RESULT_BUFFER_TOO_SMALL;
        }

        // Offscreen images and GL windows store the bottom row first. Translate
        // both the crop and row order when the requested origin differs.
        const bool top_down = backbuffer && !IsOpenGLAdapter();
        read.m_FlipRows = top_down != (params.m_Origin == READBACK_ORIGIN_TOP_LEFT);
        if (read.m_FlipRows)
        {
            const uint32_t height = dmMath::Max(1u, (uint32_t)info.m_Height >> params.m_MipMap);
            read.m_Params.m_Y = (uint16_t)(height - params.m_Y - read.m_Params.m_Height);
        }

        DM_MEMORY_SCOPE("Graphics");
        return g_functions.m_ReadbackPixels(context, read, buffer);
    }

    void ReadPixels(HContext context, int32_t x, int32_t y, uint32_t width, uint32_t height, void* buffer, uint32_t buffer_size)
    {
        // Reject out-of-range values before narrowing the legacy arguments to ReadbackParams.
        if (!buffer || x < 0 || y < 0 || !width || !height || x > UINT16_MAX || y > UINT16_MAX || width > UINT16_MAX || height > UINT16_MAX)
        {
            return;
        }

        PixelReadback read = {};
        TextureInfo info;
        const bool gl = IsOpenGLAdapter();
        // GL converts on read. DX12 checks the native format of promoted attachments.
        const bool check_format = !gl && GetInstalledAdapterFamily() != ADAPTER_FAMILY_DIRECTX;
        if (GetRenderTargetTexture(context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &read.m_Texture, &read.m_Params.m_CubeMapFace) != RESULT_OK ||
            GetTextureInfo(context, read.m_Texture, &info) != RESULT_OK ||
            (check_format && info.m_Format != TEXTURE_FORMAT_RGBA && info.m_Format != TEXTURE_FORMAT_BGRA8U))
        {
            return;
        }

        if (read.m_Texture == DM_TEXTURE_BACKBUFFER)
        {
            read.m_Texture = 0;
        }

        read.m_Params.m_X = (uint16_t)x;
        read.m_Params.m_Y = (uint16_t)y;
        read.m_Params.m_Width = (uint16_t)width;
        read.m_Params.m_Height = (uint16_t)height;
        uint32_t size;
        // glReadPixels converts the attachment to unsigned bytes. Size the
        // destination and its rows for the legacy BGRA8 output on every adapter.
        if (PrepareReadback(info, TEXTURE_FORMAT_BGRA8U, read, &size) != RESULT_OK || buffer_size < size)
        {
            return;
        }
        if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_NULL)
        {
            memset(buffer, 0, size);
            return;
        }

        // Preserve the original bottom-left crop and BGRA row order.
        read.m_FlipRows = gl;
        if (!read.m_FlipRows)
        {
            read.m_Params.m_Y = (uint16_t)(info.m_Height - y - height);
        }

        DM_MEMORY_SCOPE("Graphics");
        g_functions.m_ReadbackPixels(context, read, buffer);
    }

    void RunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
        g_functions.m_RunApplicationLoop(user_data, step_method, is_running);
    }

    HandleResult GetTextureHandle(HTexture texture, void** out_handle)
    {
        if (texture == DM_TEXTURE_BACKBUFFER)
        {
            return HANDLE_RESULT_NOT_AVAILABLE;
        }
        return g_functions.m_GetTextureHandle(texture, out_handle);
    }

    bool IsExtensionSupported(HContext context, const char* extension)
    {
        return g_functions.m_IsExtensionSupported(context, extension);
    }

    uint32_t GetNumSupportedExtensions(HContext context)
    {
        return g_functions.m_GetNumSupportedExtensions(context);
    }

    const char* GetSupportedExtension(HContext context, uint32_t index)
    {
        return g_functions.m_GetSupportedExtension(context, index);
    }

    bool IsContextFeatureSupported(HContext context, ContextFeature feature)
    {
        if (CONTEXT_FEATURE_VSYNC == feature)
        {
            AdapterFamily family = GetInstalledAdapterFamily();
            return !(family == ADAPTER_FAMILY_NULL || family == ADAPTER_FAMILY_NONE);
        }

        GraphicsContext* gc = (GraphicsContext*) context;
        return feature < MAX_CONTEXT_FEATURE_COUNT && (gc->m_ContextFeatureSupport & (1 << feature)) != 0;
    }

    PipelineState GetPipelineState(HContext context)
    {
        return g_functions.m_GetPipelineState(context);
    }

    uint16_t GetTexturePageCount(HTexture texture)
    {
        GraphicsContext* gc = (GraphicsContext*) GetInstalledContext();
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        const Texture* t = GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, texture);
        return t ? t->m_PageCount : 0;
    }

    bool IsAssetHandleValid(HContext context, HAssetHandle asset_handle)
    {
        if (!asset_handle || asset_handle > MAX_ASSET_HANDLE_VALUE)
        {
            return false;
        }

        GraphicsContext* gc = (GraphicsContext*) context;
        AssetType type = GetAssetType(asset_handle);

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(gc->m_AssetHandleContainerMutex);
        switch (type)
        {
            case ASSET_TYPE_TEXTURE:
            {
                return GetAssetFromContainer<Texture>(gc->m_AssetHandleContainer, asset_handle) != 0;
            }
            case ASSET_TYPE_RENDER_TARGET:
            {
                return GetAssetFromContainer<RenderTarget>(gc->m_AssetHandleContainer, asset_handle) != 0;
            }
            default:
            {
                return false;
            }
        }
    }

    void InvalidateGraphicsHandles(HContext context)
    {
        g_functions.m_InvalidateGraphicsHandles(context);
    }

    void RecreateGraphicsHandles(HContext context)
    {
        g_functions.m_RecreateGraphicsHandles(context);
    }

    ContextEvent PollContextEvent(HContext context)
    {
        return g_functions.m_PollContextEvent(context);
    }

    void GetViewport(HContext context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        g_functions.m_GetViewport(context, x, y, width, height);
    }

    HUniformBuffer NewUniformBuffer(HContext context, UniformBufferLayout layout, uint32_t size)
    {
        if (!IsContextFeatureSupported(context, CONTEXT_FEATURE_UNIFORM_BUFFER))
        {
            return 0;
        }
        return g_functions.m_NewUniformBuffer(context, layout, size);
    }

    void DeleteUniformBuffer(HContext context, HUniformBuffer uniform_buffer)
    {
        g_functions.m_DeleteUniformBuffer(context, uniform_buffer);
    }

    void SetUniformBuffer(HContext context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        g_functions.m_SetUniformBuffer(context, uniform_buffer, offset, size, data);
    }

    void EnableUniformBuffer(HContext context, HUniformBuffer uniform_buffer, uint32_t set, uint32_t binding)
    {
        g_functions.m_EnableUniformBuffer(context, uniform_buffer, binding, set);
    }

    void DisableUniformBuffer(HContext context, HUniformBuffer uniform_buffer)
    {
        g_functions.m_DisableUniformBuffer(context, uniform_buffer);
    }

    HUniformBuffer GetBoundUniformBuffer(HContext context, uint32_t set, uint32_t binding)
    {
        if (!g_functions.m_GetBoundUniformBuffer || set >= MAX_SET_COUNT || binding >= MAX_BINDINGS_PER_SET_COUNT)
        {
            return 0;
        }

        return g_functions.m_GetBoundUniformBuffer(context, set, binding);
    }

    HStorageBuffer NewStorageBuffer(HContext context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        // Some backends expose storage buffers as 32-bit raw buffer elements, so
        // the buffer size must be a multiple of four bytes.
        if (!IsContextFeatureSupported(context, CONTEXT_FEATURE_STORAGE_BUFFER) || size == 0 || (size & 3) != 0)
        {
            return 0;
        }

        GraphicsContextLimits limits = {};
        GetGraphicsContextLimits(context, limits);
        if (size > limits.m_MaxStorageBufferRange)
        {
            return 0;
        }

        return g_functions.m_NewStorageBuffer(context, size, data, buffer_usage);
    }

    void DeleteStorageBuffer(HContext context, HStorageBuffer storage_buffer)
    {
        g_functions.m_DeleteStorageBuffer(context, storage_buffer);
    }

    void SetStorageBufferData(HContext context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        if (size == 0 || (size & 3) != 0)
        {
            return;
        }

        GraphicsContextLimits limits = {};
        GetGraphicsContextLimits(context, limits);
        if (size <= limits.m_MaxStorageBufferRange)
        {
            g_functions.m_SetStorageBufferData(context, storage_buffer, size, data, buffer_usage);
        }
    }

    void SetStorageBufferSubData(HContext context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (size == 0 || ((offset | size) & 3) != 0)
        {
            return;
        }

        const uint32_t buffer_size = GetStorageBufferSize(context, storage_buffer);
        if (offset <= buffer_size && size <= buffer_size - offset)
        {
            g_functions.m_SetStorageBufferSubData(context, storage_buffer, offset, size, data);
        }
    }

    bool TrySetStorageBufferSubData(HContext context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (!storage_buffer || !data || size == 0 || ((offset | size) & 3) != 0)
        {
            return false;
        }

        const uint32_t buffer_size = GetStorageBufferSize(context, storage_buffer);
        if (offset > buffer_size || size > buffer_size - offset)
        {
            return false;
        }

        if (g_functions.m_TrySetStorageBufferSubData)
        {
            return g_functions.m_TrySetStorageBufferSubData(context, storage_buffer, offset, size, data);
        }

        g_functions.m_SetStorageBufferSubData(context, storage_buffer, offset, size, data);
        return true;
    }

    uint32_t GetStorageBufferSize(HContext context, HStorageBuffer storage_buffer)
    {
        return g_functions.m_GetStorageBufferSize(context, storage_buffer);
    }

    void EnableStorageBuffer(HContext context, HStorageBuffer storage_buffer, uint32_t set, uint32_t binding)
    {
        if (set >= MAX_SET_COUNT || binding >= MAX_BINDINGS_PER_SET_COUNT)
        {
            return;
        }

        g_functions.m_EnableStorageBuffer(context, storage_buffer, binding, set);
    }

    void DisableStorageBuffer(HContext context, HStorageBuffer storage_buffer)
    {
        g_functions.m_DisableStorageBuffer(context, storage_buffer);
    }

    HStorageBuffer GetBoundStorageBuffer(HContext context, uint32_t set, uint32_t binding)
    {
        if (!g_functions.m_GetBoundStorageBuffer || set >= MAX_SET_COUNT || binding >= MAX_BINDINGS_PER_SET_COUNT)
        {
            return 0;
        }

        return g_functions.m_GetBoundStorageBuffer(context, set, binding);
    }

    HVertexBuffer GetStorageBufferVertexView(HContext context, HStorageBuffer buffer)
    {
        return g_functions.m_GetStorageBufferVertexView ? g_functions.m_GetStorageBufferVertexView(context, buffer) : 0;
    }

    void DrawElementsIndirect(HContext context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
    {
        g_functions.m_DrawElementsIndirect(context, primitive, index_type, indices, arguments, offset);
    }

    HAsyncBufferReadback RequestStorageBufferReadback(HContext context, HStorageBuffer buffer, uint32_t offset, uint32_t size)
    {
        if (!g_functions.m_RequestStorageBufferReadback || size == 0 || ((offset | size) & 3) != 0)
        {
            return 0;
        }

        uint32_t buffer_size = GetStorageBufferSize(context, buffer);
        if (offset > buffer_size || size > buffer_size - offset)
        {
            return 0;
        }

        return g_functions.m_RequestStorageBufferReadback(context, buffer, offset, size);
    }

    BufferReadbackStatus PollStorageBufferReadback(HAsyncBufferReadback request, void* data)
    {
        if (!request || !g_functions.m_PollStorageBufferReadback)
        {
            return BUFFER_READBACK_FAILED;
        }

        return g_functions.m_PollStorageBufferReadback(request, data);
    }

    void DeleteStorageBufferReadback(HAsyncBufferReadback request)
    {
        g_functions.m_DeleteStorageBufferReadback(request);
    }

// TODO: Make graphics.cpp backend agnostic
#if defined(DM_PLATFORM_IOS)
    void AppBootstrap(int argc, char** argv, void* init_ctx, EngineInit init_fn, EngineExit exit_fn, EngineCreate create_fn, EngineDestroy destroy_fn, EngineUpdate update_fn, EngineGetResult result_fn)
    {
#if !defined(DM_GRAPHICS_NULL)
        dmPlatform::AppBootstrap(argc, argv, init_ctx, init_fn, exit_fn, create_fn, destroy_fn, update_fn, result_fn);
#endif
    }

#endif

    ///////////////////////////////////////////////////
    /////////// UNIT TEST ONLY FUNCTIONS //////////////
    const ShaderMeta* GetShaderMeta(HProgram prog)
    {
        Program* p = (Program*)prog;
        return &p->m_ShaderMeta;
    }

}
