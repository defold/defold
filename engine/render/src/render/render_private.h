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

#ifndef RENDERINTERNAL_H
#define RENDERINTERNAL_H

#include <string.h> // For memset

#include <dmsdk/dlib/vmath.h>
#include <dmsdk/font/text_layout.h>
#include <font/text_curve.hpp>

#include <dlib/opaque_handle_container.h>
#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/message.h>
#include <dlib/hashtable.h>
#include <dlib/index_pool.h>

#include "render.h"
#include <dmsdk/dlib/intersection.h>

extern "C"
{
#include <lua/lua.h>
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

namespace dmRender
{
    using namespace dmVMath;

#define DEBUG_3D_NAME "_debug3d"

    struct Sampler
    {
        dmhash_t                     m_NameHash;
        dmGraphics::TextureType      m_Type;
        dmGraphics::TextureFilter    m_MinFilter;
        dmGraphics::TextureFilter    m_MagFilter;
        dmGraphics::TextureWrap      m_UWrap;
        dmGraphics::TextureWrap      m_VWrap;
        dmGraphics::TextureWrap      m_WWrap;
        dmGraphics::HUniformLocation m_Location;
        float                        m_MaxAnisotropy;
        uint8_t                      m_UnitValueCount;

        Sampler()
            : m_NameHash(0)
            , m_Type(dmGraphics::TEXTURE_TYPE_2D)
            , m_MinFilter(dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST)
            , m_MagFilter(dmGraphics::TEXTURE_FILTER_LINEAR)
            , m_UWrap(dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE)
            , m_VWrap(dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE)
            , m_WWrap(dmGraphics::TEXTURE_WRAP_REPEAT)
            , m_Location(dmGraphics::INVALID_UNIFORM_LOCATION)
            , m_MaxAnisotropy(1.0f)
            , m_UnitValueCount(0)
        {
        }
    };

    struct MaterialAttribute
    {
        dmhash_t m_ElementIds[4];
        int32_t  m_Location;
        uint16_t m_ValueIndex;
        uint16_t m_ValueCount;
    };

    struct MaterialUniformBufferBinding
    {
        dmGraphics::UniformBufferLayout m_Layout;
        uint32_t                        m_Size;
        uint16_t                        m_Set;
        uint16_t                        m_Binding;
        uint8_t                         m_Valid : 1;
    };

    struct Material
    {
        Material()
        {
            memset(this, 0, sizeof(*this));
            m_VertexSpace = dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL;
        }

        dmHashTable64<dmGraphics::HUniformLocation> m_NameHashToLocation;
        dmHashTable64<MaterialUniformBufferBinding> m_UniformBufferBindings;
        dmHashTable64<dmhash_t>                     m_ConstantUniformBuffers;
        dmArray<dmGraphics::VertexAttributeInfo>    m_VertexAttributeInfos;
        dmArray<MaterialAttribute>                  m_MaterialAttributes;
        dmArray<uint8_t>                            m_MaterialAttributeValues;
        dmArray<RenderConstant>                     m_Constants;
        dmArray<Sampler>                            m_Samplers;
        dmGraphics::VertexAttributeInfoMetadata     m_VertexAttributeInfoMetadata;
        dmRenderDDF::MaterialDesc::PbrParameters    m_PbrParameters;
        uint64_t                                    m_UniformBufferProgramVersion;
        uint64_t                                    m_UniformLocationProgramVersion;
        dmRender::HRenderContext                    m_RenderContext;
        dmGraphics::HProgram                        m_Program;
        dmGraphics::HVertexDeclaration              m_VertexDeclarationShared;
        dmGraphics::HVertexDeclaration              m_VertexDeclarationPerVertex;
        dmGraphics::HVertexDeclaration              m_VertexDeclarationPerInstance;
        uint32_t                                    m_VertexLayoutVersion;
        uint32_t                                    m_TagListKey; // the key to use with GetMaterialTagList()
        dmRenderDDF::MaterialDesc::VertexSpace      m_VertexSpace;
        uint16_t                                    m_LightBufferSet;
        uint16_t                                    m_LightBufferBinding;
        uint16_t                                    m_LightBufferCapacity;
        uint8_t                                     m_HasLightBuffer : 1;
        uint8_t                                     m_InstancingSupported : 1;
        uint8_t                                     m_HasSkinnedAttributes : 1;
        uint8_t                                     m_HasSkinnedMatrixCache : 1;
        uint8_t                                     m_HasMorphTargetsSampler : 1;
        uint8_t                                     m_HasMorphTargetWeightsAttribute : 1;
    };

    struct ComputeProgram
    {
        dmRender::HRenderContext                    m_RenderContext;
        dmGraphics::HProgram                        m_Program;
        dmArray<RenderConstant>                     m_Constants;
        dmArray<Sampler>                            m_Samplers;
        dmHashTable64<dmGraphics::HUniformLocation> m_NameHashToLocation;
        uint64_t                                    m_UniformLocationProgramVersion;
        uint16_t                                    m_LightBufferSet;
        uint16_t                                    m_LightBufferBinding;
        uint16_t                                    m_LightBufferCapacity;
        uint8_t                                     m_HasLightBuffer : 1;
    };

    // The order of this enum also defines the order in which the corresponding ROs should be rendered
    enum DebugRenderType
    {
        DEBUG_RENDER_TYPE_FACE_3D,
        DEBUG_RENDER_TYPE_LINE_3D,
        MAX_DEBUG_RENDER_TYPE_COUNT
    };

    struct DebugRenderTypeData
    {
        dmRender::RenderObject  m_RenderObject;
        void*                   m_ClientBuffer;
        HRenderItem             m_RenderItem;
    };

    struct DebugRenderer
    {
        DebugRenderTypeData             m_TypeData[MAX_DEBUG_RENDER_TYPE_COUNT];
        HRenderItemDispatch             m_RenderDispatch;
        Predicate                       m_3dPredicate;
        dmRender::HRenderContext        m_RenderContext;
        dmGraphics::HVertexBuffer       m_VertexBuffer;
        dmGraphics::HVertexDeclaration  m_VertexDeclaration;
        // Embedded in the engine, kept to reload the program after a lost graphics context
        const void*                     m_ShaderProgramDesc;
        uint32_t                        m_ShaderProgramDescSize;
        uint32_t                        m_MaxVertexCount;
        uint32_t                        m_RenderBatchVersion;
        uint32_t                        m_UploadedVertexCount;
    };

    const int MAX_TEXT_RENDER_CONSTANTS = 16;

    struct TextEntry
    {
        Matrix4                 m_Transform;
        dmVMath::Point3         m_FrustumCullingCenter;

        HConstant               m_RenderConstants[MAX_TEXT_RENDER_CONSTANTS];
        HFontMap                m_FontMap;
        HMaterial               m_Material;
        HTextLayout             m_TextLayout;
        HFontTextCurve          m_Curve;
        uint64_t                m_BatchKey;

        StencilTestParams       m_StencilTestParams;
        dmGraphics::BlendFactor m_SourceBlendFactor;
        dmGraphics::BlendFactor m_DestinationBlendFactor;
        uint32_t                m_FaceColor;
        uint32_t                m_StringOffset;
        uint32_t                m_OutlineColor;
        uint32_t                m_ShadowColor;
        // Keep effect alpha in float until the per-glyph style has been applied.
        float                   m_OutlineAlpha;
        float                   m_ShadowAlpha;
        uint32_t                m_RenderOrder;
        float                   m_Width;
        float                   m_Height;
        float                   m_Leading;
        float                   m_Tracking;
        float                   m_FontSize;
        float                   m_ArcRadius;
        float                   m_ArcAngle;
        int32_t                 m_Next;
        int32_t                 m_Tail;
        float                   m_FrustumCullingRadiusSq;
        uint32_t                m_Align : 2;
        uint32_t                m_VAlign : 2;
        uint32_t                m_StencilTestParamsSet : 1;

        uint8_t                 m_NumRenderConstants;
        bool                    m_LineBreak;
    };

    struct TextContext
    {
        HRenderItemDispatch                     m_RenderDispatch;
        dmArray<HRenderItem>                    m_RenderItems;
        uint32_t                                m_ActiveRenderItemCount;
        dmArray<dmRender::RenderObject>         m_RenderObjects;
        dmArray<dmRender::HNamedConstantBuffer> m_ConstantBuffers;
        void*                                   m_ClientBuffer;
        dmArray<char>                           m_TextBuffer;
        // Map from batch id (hash of font-map etc) to index into m_TextEntries
        dmArray<TextEntry>                      m_TextEntries;
        HBufferedRenderBuffer                   m_VertexBuffer;
        dmGraphics::HVertexDeclaration          m_VertexDecl;
        uint32_t                                m_RenderObjectIndex;
        uint32_t                                m_VertexIndex;
        uint32_t                                m_MaxVertexCount;
        uint32_t                                m_VerticesFlushed;
        uint32_t                                m_TextEntriesFlushed;
        uint32_t                                m_Frame;
        uint32_t                                m_PreviousFrame;
    };

    struct RenderScriptContext
    {
        RenderScriptContext();

        lua_State*                  m_LuaState;
        uint32_t                    m_CommandBufferSize;
    };

    struct RenderListDispatch
    {
        // Receives begin/batch/end operations for the entries selected by a draw.
        RenderListDispatchFn        m_DispatchFn;
        // Culls legacy entries and retained items without typed bounds. Null means visible.
        RenderListVisibilityFn      m_VisibilityFn;
        // Borrowed renderer state for captured components; legacy inline callers
        // may still use a component world. Never read live game data during replay.
        void*                       m_UserData;
    };

    struct RenderListSortValue
    {
        union
        {
            struct
            {
                uint32_t m_BatchKey:24;
                uint32_t m_Dispatch:8;
                uint32_t m_Order:24;
                uint32_t m_MajorOrder:4;        // currently only 2 bits used (dmRender::RenderOrder)
                uint32_t m_MinorOrder:4;
            };
            // only temporarily used
            float m_ZW;
            // final sort value
            uint64_t m_SortKey;
        };
    };

    struct RenderListRange
    {
        uint32_t m_TagListKey;
        uint32_t m_Start;       // Offset in the logical concatenation of tag spans
        uint32_t m_Count:31;
        uint32_t m_Skip:1;      // During the current draw call
        uint32_t m_SpanStart;
        uint32_t m_SpanCount;
    };

    struct RenderListSpan
    {
        const uint32_t*     m_Indices;
        uint32_t            m_Count;
        uint32_t            m_TagListKey;
        HRenderItemDispatch m_Dispatch; // 0 for frame-local indices
    };

    // Render-owner working memory, reused across draws and frames. Tag spans/ranges
    // describe this frame's submissions; sort values and indices are rebuilt for
    // each view/predicate. These arrays never belong to recording or frame packets.
    // Visibility is cached separately in the renderer's item entries, invalidated
    // by bounds/transform edits and by new frame inputs for custom culling.
    struct RenderListScratch
    {
        dmArray<RenderListSortValue> m_SortValues;
        dmArray<uint32_t>            m_SortBuffer;
        dmArray<RenderListRange>     m_SortedRanges;
        dmArray<RenderListSpan>      m_Spans;
        dmArray<RenderListRange>     m_Ranges;
        dmHashTable64<uint32_t>      m_BatchEnds;
    };

    struct RenderItemRange
    {
        uint32_t m_TagListKey;
        uint32_t m_Start;
        uint32_t m_Count;
    };

    static const uint32_t MAX_RENDER_ITEM_CACHE_CHANGES = 8;

    struct RenderItemCacheChange
    {
        uint32_t m_Index;
        uint32_t m_TagListKey; // Key in the cached ranges, before the first edit
    };

    // A component type normally registers one dispatch per world. It keeps the
    // callbacks and borrowed user data until unregistration.
    //
    // Enabled item slots and tag-sorted ranges persist across frames. Changes
    // to membership or tags update that cache before drawing, so unchanged
    // items do not need to be rebuilt on every submission.
    //
    // m_EnabledItems, m_SortIndices and m_Changes contain slot indices, not
    // generation-checked render item handles.
    struct RenderItemDispatch
    {
        // Pending membership, tag and order edits, deduplicated by slot. Each record keeps
        // the tag key from before its first edit so an old cached entry can be found,
        // including after deletion or slot reuse. Small edits patch the caches in place.
        RenderItemCacheChange m_Changes[MAX_RENDER_ITEM_CACHE_CHANGES];

        // Current enabled slots, densely packed and unsorted. Enable appends; disable
        // swaps out the slot using PersistentRenderItem::m_EnabledIndex for constant-time removal.
        dmArray<uint32_t> m_EnabledItems;

        // Enabled slots grouped by material tags and kept in submission order.
        // Each pass filters these indices before applying its depth and batch order.
        dmArray<uint32_t> m_SortIndices;

        // Contiguous material-tag groups in m_SortIndices. Frame spans reference these
        // ranges directly, so unchanged item indices do not need copying each frame.
        dmArray<RenderItemRange> m_Ranges;

        // Callback metadata copied into the frame's RenderListDispatch table on submission.
        // Owns neither the callbacks nor their user data.
        RenderListDispatch m_Dispatch;

        // Change this when the list of GPU batches changes, even if the item count
        // stays the same. Moving an item only updates its transform buffer.
        uint64_t m_GpuBatchRevision;

        // Number of valid m_Changes records; cleared after patching or a full rebuild.
        uint32_t m_NumChanges;

        // Index in this frame's RenderListDispatch table, assigned by successful submission.
        // RENDERLIST_INVALID_DISPATCH before submission; reset by RenderListBegin().
        HRenderListDispatch m_FrameDispatch;

        // Preserves logical sprite order when sprites move around in memory.
        // Deleting A from three overlapping sprites A, B, C can leave C, B in memory.
        // This flag ensures they still draw B, C when their sort keys are equal.
        uint8_t m_OrderByUserData : 1;

        // Rebuild m_SortIndices and m_Ranges from m_EnabledItems before the next draw.
        // Set on first use, when the ordering mode changes or when the edit queue fills up.
        uint8_t m_RebuildCache : 1;
    };

    struct MaterialTagList
    {
        uint32_t m_Count;
        dmhash_t m_Tags[MAX_MATERIAL_TAG_COUNT];
    };

    struct TextureBinding
    {
        dmhash_t             m_Samplerhash;
        dmGraphics::HTexture m_Texture;
    };

    struct RenderCamera
    {
        dmMessage::URL   m_URL;
        HOpaqueHandle    m_Handle;
        dmVMath::Matrix4 m_View;
        dmVMath::Matrix4 m_Projection;
        dmVMath::Matrix4 m_ViewProjection;

        // These are cached each update in case
        // the camera data has changed and we need to update
        // based on the new parameters
        dmVMath::Point3  m_LastPosition;
        dmVMath::Quat    m_LastRotation;
        float            m_OrthographicAutoZoom;

        RenderCameraData m_Data;
        uint8_t          m_UseFrustum : 1;
        uint8_t          m_Dirty : 1;
        uint8_t          m_Enabled : 1;
        uint8_t          m_ProjectionValid : 1;
    };

    struct LightPrototype
    {
        dmVMath::Vector4 m_Color;
        LightType        m_Type;
        float            m_Intensity;
        float            m_Range;
        float            m_InnerConeAngle;
        float            m_OuterConeAngle;
    };

    struct LightInstance
    {
        HLightPrototype m_LightPrototype;
        uint16_t        m_LightBufferIndex;
        uint16_t        m_Version;
    };

    const LightPrototype* GetLightPrototype(HRenderContext render_context, HLightPrototype light_prototype);

    // CPU-mapped representation of a light in std140 layout.
    struct LightSTD140
    {
        dmVMath::Vector4 m_Position;
        dmVMath::Vector4 m_Color;
        dmVMath::Vector4 m_DirectionRange;
        dmVMath::Vector4 m_Params;
    };

    // Drives the chunked recreation of GPU resources after a graphics context restore.
    // Defined in render.cpp; only ever referenced by pointer here.
    struct ResourceReloadState;

    enum LightBufferLayout
    {
        LIGHT_BUFFER_HEADER_SIZE  = 16,
        LIGHT_BUFFER_LIGHT_STRIDE = 64,
    };

    static const dmhash_t FRUSTUM_HASH_UNINITIALIZED = 0;
    // GPU candidates have no CPU visibility result. Retain their classification
    // in the hot render-list entry so batching need not fetch persistent bounds.
    static const uint32_t FRUSTUM_HASH_GPU_CULLING = 0xffffffffu;

    enum BoundingVolumeType
    {
        BOUNDING_VOLUME_NONE,
        BOUNDING_VOLUME_SPHERE,
        BOUNDING_VOLUME_AABB,
        BOUNDING_VOLUME_OBB,
    };

    // Renderer-owned bounds and transforms, indexed by the same slot as the draw
    // entry. Snapshot consumers update these through the item setters. Central
    // culling visits these arrays, not component worlds or game-side pools.
    struct PersistentRenderItem
    {
        dmVMath::Matrix4 m_WorldTransform;
        // Last transform or bounds edit. Each camera's batch checks this independently.
        uint64_t         m_GpuRevision;
        // Sphere: center xyz and radius squared. Boxes: min xyz and max xyz.
        float            m_Bounds[6];
        uint32_t         m_Generation;
        // Index in the dense GPU buffers, or ~0u when the item is not GPU-driven.
        uint32_t         m_GpuSlot;
        union
        {
            uint32_t m_NextFree;     // Deleted slot
            uint32_t m_EnabledIndex; // Index in its world's dense enabled list
        };
        uint32_t m_Dispatch : 24;
        uint32_t m_Alive : 1;
        uint32_t m_Enabled : 1;
        uint32_t m_BoundingVolumeType : 2;
        uint32_t m_GpuBoundsDirty : 1;
        uint32_t m_GpuWorldDirty : 1;
        uint32_t : 2;
    };

    // Scalar SSBO layout: eight four-byte words per item. Sphere/AABB data is
    // world-space; OBB center/extents are local and reuse the world buffer.
    struct GpuCullingBounds
    {
        uint32_t m_Type;
        float    m_Data[7];
    };

    // A dispatch revision is unique across registrations. Together with the tag
    // it identifies a span without retaining a pointer into the dispatch's indices.
    struct GpuRenderListSource
    {
        uint64_t            m_Revision;
        uint32_t            m_TagListKey;
        HRenderListDispatch m_FrameDispatch;
        uint8_t             m_Eligible;
    };

    struct GpuRenderListBatch
    {
        uint32_t            m_End;
        HRenderListDispatch m_Dispatch;
    };

    // One cache per draw position. Only draws consisting entirely of eligible,
    // depth-independent GPU instances can reuse the sorted candidates and batches.
    struct GpuRenderListCache
    {
        dmArray<GpuRenderListSource> m_Sources;
        dmArray<uint32_t>            m_Indices;
        dmArray<GpuRenderListBatch>  m_Batches;
        uint64_t                     m_Generation;
        HMaterial                    m_OverrideMaterial; // Only compared between draws in the same frame.
        SortOrder                    m_SortOrder;
        bool                         m_Prepared;
        bool                         m_CheckBatchVisibility;
    };

    typedef struct GpuRenderBatch* HGpuRenderBatch;

    struct GpuRenderBatch
    {
        dmIntersection::Frustum          m_Frustum;
        dmVMath::Matrix4                 m_View;
        // Membership uses renderer slots; the GPU buffer stores dense model slots.
        dmArray<uint32_t>                m_Slots;
        dmGraphics::HVertexBuffer        m_FallbackBuffer;
        dmGraphics::HStorageBuffer       m_SlotBuffer;
        dmGraphics::HStorageBuffer       m_InstanceBuffer;
        dmGraphics::HProgram             m_VisibleInstanceProgram;
        dmGraphics::HStorageBuffer       m_ArgumentBuffer;
        dmGraphics::HAsyncBufferReadback m_Readback;
        uint64_t                         m_Revision;
        uint64_t                         m_SlotRevision;
        // Borrows the renderer's immutable candidate list during this draw.
        GpuRenderListCache*              m_ListCache;
        const uint32_t*                  m_CachedSlots;
        uint64_t                         m_ListGeneration;
        uint32_t                         m_ReadbackCandidates;
        uint32_t                         m_ReadbackFrame;
        uint32_t                         m_StatisticsFrame;
        uint32_t                         m_StatisticsCandidates;
        uint32_t                         m_StatisticsVisible;
        InstanceTransformLayout          m_Layout;
        uint32_t                         m_IndexCount;
        uint32_t                         m_FirstIndex;
        uint8_t                          m_Computed;
        uint8_t                          m_StatisticsDirty;

        bool HasFrustum(const dmIntersection::Frustum& frustum) const
        {
            return m_Frustum.m_NumPlanes == frustum.m_NumPlanes &&
                   memcmp(m_Frustum.m_Planes, frustum.m_Planes, frustum.m_NumPlanes * sizeof(dmVMath::Vector4)) == 0;
        }

    };

    struct GpuCullingContext
    {
        dmIntersection::Frustum      m_Frustum;
        dmArray<dmVMath::Matrix4>    m_Worlds;
        dmArray<GpuCullingBounds>    m_Bounds;
        // Queues retain renderer slots until upload so slot moves resolve current ownership.
        dmArray<uint32_t>            m_DirtyWorldSlots;
        dmArray<uint32_t>            m_DirtyBoundsSlots;
        // Dense GPU slot -> renderer slot. Items retain the reverse mapping.
        dmArray<uint32_t>            m_RenderSlots;
        dmArray<uint32_t>            m_UploadSlots;
        // Distinct views retain outputs in GPU submission order. A repeated
        // draw of the same view can reuse the preceding draw's outputs.
        dmArray<HGpuRenderBatch>     m_Batches;
        // Indexed by render object, populated only up to the last indirect draw.
        dmArray<HGpuRenderBatch>     m_RenderBatches;
        dmArray<GpuRenderListCache*> m_DrawCaches;
        GpuRenderListCache*          m_DrawCache;
        dmGraphics::HStorageBuffer   m_WorldBuffer;
        dmGraphics::HStorageBuffer   m_BoundsBuffer;
        dmGraphics::HProgram         m_Program;
        dmGraphics::HUniformLocation m_PlanesLocation;
        dmGraphics::HUniformLocation m_ParamsLocation;
        dmGraphics::HUniformLocation m_InstanceParamsLocation;
        dmGraphics::HUniformLocation m_ViewLocation;
        uint64_t                     m_Revision;
        uint64_t                     m_SlotRevision;
        uint64_t                     m_BatchRevision;
        uint32_t                     m_DrawCursor;
        uint32_t                     m_BatchCursor;
        uint32_t                     m_Frame;
        uint8_t                      m_DrawEnabled;
        uint8_t                      m_StatisticsEnabled;

        HGpuRenderBatch GetRenderBatch(uint32_t index) const
        {
            return index < m_RenderBatches.Size() ? m_RenderBatches[index] : 0;
        }

    };

    // Borrows the parent program's companion for a world-instance material.
    dmGraphics::HProgram GetMaterialVisibleInstanceProgram(HMaterial material);

    bool                 TestRenderItemBoundingVolume(const dmIntersection::Frustum& frustum, const PersistentRenderItem& item);

    // Persistent GPU inputs used only by eligible model draws.
    void InitializeGpuIndirect(HRenderContext context, const RenderContextParams& params);
    void RestoreGpuIndirect(HRenderContext context);
    void FinalizeGpuIndirect(HRenderContext context);
    void TrimGpuRenderBatches(HRenderContext context, uint32_t count);
    void MarkGpuWorldDirty(HRenderContext context, uint32_t slot);
    void MarkGpuBoundsDirty(HRenderContext context, uint32_t slot);

    // Game-owner state. Lua and camera edits never belong to the consumer.
    // All render-script commands snapshot their inputs into frame storage.
    struct RenderRecordingContext
    {
        dmOpaqueHandleContainer<RenderCamera>  m_RenderCameras;
        RenderScriptContext                    m_RenderScriptContext;
        dmScript::HContext                     m_ScriptContext;
        dmScript::ScriptWorld*                 m_ScriptWorld;
        dmScript::LuaCallbackInfo*             m_CallbackInfo;
        float                                  m_Time;
        float                                  m_Dt;
    };

    // Execution state is separate from producer recording state. Legacy component
    // list updates still access this context inline. Before enabling the production
    // threaded executor, components must publish inputs for the render owner to use
    // when building lists, rather than modify execution state on the game owner.
    enum RenderPauseReason
    {
        RENDER_PAUSE_REASON_MANUAL       = 1 << 0,
        RENDER_PAUSE_REASON_CONTEXT_LOST = 1 << 1,
    };

    struct RenderContext
    {
        RenderRecordingContext      m_Recording;
        RenderListScratch           m_RenderListScratch;
        DebugRenderer               m_DebugRenderer;
        GpuCullingContext           m_GpuCullingContext;
        TextContext                 m_TextContext;
        HRenderExecution            m_Execution;
        HGraphicsService            m_GraphicsService;
        dmArray<RenderObject*>      m_RenderObjects;
        ResourceReloadState*        m_ResourceReload; // != 0 while a render.reload_resources() is in flight

        dmArray<RenderListEntry>    m_RenderList;
        // Retained entries occupy the draw-list prefix. Legacy allocations have
        // independent storage; their draw-list snapshot follows the prefix.
        dmArray<PersistentRenderItem> m_PersistentRenderItems;
        dmArray<RenderListEntry>      m_TransientRenderList;
        dmArray<uint32_t>             m_TransientRenderListIndices;
        dmArray<RenderItemDispatch*>  m_RenderItemDispatches;
        dmArray<HRenderItemDispatch>  m_SubmittedRenderItemDispatches;
        bool                          m_TransientRenderListDirty;
        uint32_t                      m_FirstFreeRenderItem;
        dmArray<RenderListDispatch> m_RenderListDispatch;
        dmArray<TextureBinding>     m_TextureBindTable;

        dmHashTable32<MaterialTagList>  m_MaterialTagLists;

        HRenderCamera                         m_CurrentRenderCamera; // When != 0, the renderer will use the matrices from this camera.

        dmOpaqueHandleContainer<LightPrototype> m_LightPrototypes;
        dmArray<LightInstance>                  m_RenderLights;
        dmIndexPool16                          m_RenderLightsIndices;

        dmArray<LightSTD140>                   m_LightBufferScratch;
        dmArray<LightSTD140>                   m_LightBufferUploadScratch;
        dmArray<uint8_t>                       m_LightBufferSubmitted;
        dmGraphics::HUniformBuffer              m_LightUniformBuffer;
        dmVMath::Vector3                       m_AmbientLight;

        HFontMap                    m_SystemFontMap;
        uint32_t                    m_VectorFontBands;
        Matrix4                     m_View;
        Matrix4                     m_Projection;
        Matrix4                     m_ViewProj;
        Matrix4                     m_ProjectionAdjustedNDC;
        Matrix4                     m_ViewProjAdjustedNDC;
        float                       m_Time;
        float                       m_Dt;
        dmGraphics::HContext        m_GraphicsContext;
        uint32_t                    m_LastWindowWidth;
        uint32_t                    m_LastWindowHeight;
        HMaterial                   m_Material;
        HComputeProgram             m_ComputeProgram;
        dmMessage::HSocket          m_Socket;

        // See SetRenderContextEventListener (render.h)
        RenderContextEventListener  m_ContextEventListener;
        void*                       m_ContextEventListenerUserData;

        uint32_t                    m_GraphicsContextVersion; // See GetGraphicsContextVersion (render.h)

        uint32_t                    m_LightBufferInfoWriteStart;
        uint32_t                    m_LightBufferDataWriteStart;
        // Full type for atomic access between context events and the graphics owner.
        int32_atomic_t              m_IsContextLost;
        int32_atomic_t              m_NextVertexLayoutVersion;
        uint16_t                    m_MaxLightCount;
        // RenderPauseReason bits, rendering is paused while any is set
        uint8_t                     m_RenderPauseReasons;
        uint16_t                    m_LightBufferDirty             : 1;
        uint16_t                    m_OutOfResources                : 1;
        uint16_t                    m_StencilBufferCleared          : 1;
        uint16_t                    m_MultiBufferingRequired        : 1;
        uint16_t                    m_UseAdjustedNDC               : 1;
        uint16_t                    m_CurrentRenderCameraUseFrustum : 1;
        uint16_t                    m_RendererInitialized           : 1;
        uint16_t                    m_OwnsGraphicsService           : 1;
        uint16_t                    m_RunWhileIconified             : 1;
        // CONTEXT_LOST was sent to the native listener and CONTEXT_RESTORED not yet, so that the two alternate
        uint16_t                    m_ContextLostNotified           : 1;
    };

    struct BufferedRenderBuffer
    {
        dmArray<HRenderBuffer> m_Buffers;
        RenderBufferType       m_Type;
        uint16_t               m_BufferIndex;
    };

    void RenderTypeTextBegin(HRenderContext rendercontext, void* user_context);
    void RenderTypeTextDraw(HRenderContext rendercontext, void* user_context, RenderObject* ro_, uint32_t count);

    void RenderTypeDebugBegin(HRenderContext rendercontext, void* user_context);
    void RenderTypeDebugDraw(HRenderContext rendercontext, void* user_context, RenderObject* ro, uint32_t count);

    Result GenerateKey(HRenderContext render_context, const Matrix4& view_matrix);

    const Matrix4& GetProjectionMatrixForProgram(HRenderContext render_context);
    const Matrix4& GetViewProjectionMatrixForProgram(HRenderContext render_context);
    void     GetProgramUniformCount(dmGraphics::HProgram program, uint32_t total_constants_count, uint32_t* constant_count_out, uint32_t* samplers_count_out);
    void     SetProgramConstantValues(dmGraphics::HContext graphics_context, dmGraphics::HProgram program, uint32_t total_constants_count, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmArray<RenderConstant>& constants, dmArray<Sampler>& samplers);
    // Reads the locations again from a reloaded program, keeping the constant values and the sampler settings
    void     UpdateProgramUniformLocations(dmGraphics::HProgram program, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmArray<RenderConstant>& constants, dmArray<Sampler>& samplers);
    void     SetProgramConstant(dmRender::HRenderContext render_context, dmGraphics::HContext graphics_context, const dmVMath::Matrix4& world_matrix, const dmVMath::Matrix4& texture_matrix, dmRenderDDF::MaterialDesc::ConstantType type, dmGraphics::HUniformLocation location, HConstant constant);
    void     SetProgramRenderConstant(const dmArray<RenderConstant>& constants, dmhash_t name_hash, const dmVMath::Vector4* values, uint32_t count);
    void     SetProgramConstantType(const dmArray<RenderConstant>& constants, dmhash_t name_hash, dmRenderDDF::MaterialDesc::ConstantType type);
    bool     GetProgramConstant(const dmArray<RenderConstant>& constants, dmhash_t name_hash, HConstant& out_value);
    bool     SetProgramSampler(dmArray<Sampler>& samplers, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureWrap w_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy);
    uint32_t GetProgramSamplerUnit(const dmArray<Sampler>& samplers, dmhash_t name_hash);
    int32_t  GetProgramSamplerIndex(const dmArray<Sampler>& samplers, dmhash_t name_hash);
    HSampler GetProgramSampler(const dmArray<Sampler>& samplers, uint32_t unit);
    void     ApplyProgramSampler(dmRender::HRenderContext render_context, HSampler sampler, uint8_t unit, dmGraphics::HTexture texture);

    void FillElementIds(const char* name, char* buffer, uint32_t buffer_size, dmhash_t element_ids[4]);

    // Return true if the predicate tags all exist in the material tag list
    bool                            MatchMaterialTags(uint32_t material_tag_count, const dmhash_t* material_tags, uint32_t tag_count, const dmhash_t* tags);
    // Returns a hashkey that the material can use to get the list
    uint32_t                        RegisterMaterialTagList(HRenderContext context, uint32_t tag_count, const dmhash_t* tags);
    // Gets the list associated with a hash of all the tags (see RegisterMaterialTagList)
    void                            GetMaterialTagList(HRenderContext context, uint32_t list_hash, MaterialTagList* list);

    void    SetTextureBindingByHash(dmRender::HRenderContext render_context, dmhash_t sampler_hash, dmGraphics::HTexture texture);
    void    SetTextureBindingByUnit(dmRender::HRenderContext render_context, uint32_t unit, dmGraphics::HTexture texture);
    bool    GetCanBindTexture(dmGraphics::HContext context, dmGraphics::HTexture texture, HSampler sampler, uint32_t unit);
    int32_t GetMaterialSamplerIndex(HMaterial material, dmhash_t name_hash);
    void    DispatchCompute(HRenderContext render_context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z, HNamedConstantBuffer constant_buffer);
    void    ApplyComputeProgramConstants(HRenderContext render_context, HComputeProgram compute_program);
    int32_t GetComputeProgramSamplerIndex(HComputeProgram program, dmhash_t name_hash);

    // Render object uniform buffers
    bool ValidateRenderObjectUniformBuffers(HMaterial material, const RenderObject* render_object);
    bool IsRenderObjectUniformBufferConstant(HMaterial material, const RenderObject* render_object, dmhash_t name_hash);
    void EnableRenderObjectUniformBuffers(HRenderContext render_context, HMaterial material, const RenderObject* render_object);
    void DisableRenderObjectUniformBuffers(HRenderContext render_context, const RenderObject* render_object);

    // Render constants
    void                 CopyNamedConstantBuffer(HNamedConstantBuffer destination, HNamedConstantBuffer source);

    // Render camera
    RenderCamera* GetRenderCameraByUrl(HRenderContext render_context, const dmMessage::URL& camera_url);
    RenderCamera* CheckRenderCamera(lua_State* L, int index, HRenderContext render_context);

    // Lights
    void FinalizeLightData(HRenderContext render_context);
    void InvalidateLightBuffer(HRenderContext render_context);
    void GetProgramLightBufferBinding(HRenderContext render_context, dmGraphics::HProgram program, bool* out_has_light_buffer, uint16_t* out_set, uint16_t* out_binding, uint16_t* out_capacity);
    void ApplyMaterialProgramLightBuffers(HRenderContext render_context, HMaterial material);
    void ApplyComputeProgramLightBuffers(HRenderContext render_context, HComputeProgram compute_program);

    // Exposed here for unit testing
    struct RenderListEntrySorter
    {
        bool operator()(int a, int b) const
        {
            const RenderListEntry& ea = m_Base[a];
            const RenderListEntry& eb = m_Base[b];
            return ea.m_TagListKey < eb.m_TagListKey;
        }
        RenderListEntry* m_Base;
    };

    struct FindRangeComparator
    {
        RenderListEntry* m_Entries;
        bool operator() (const uint32_t& a, const uint32_t& b) const
        {
            return m_Entries[a].m_TagListKey < m_Entries[b].m_TagListKey;
        }
    };

    typedef void (*RangeCallback)(void* ctx, uint32_t val, size_t start, size_t count);
    typedef void (*ContextEventCallback)(void* ctx, RenderContextEvent event_type);

    // Invokes the callback for each range. Two ranges are not guaranteed to preceed/succeed one another.
    void FindRenderListRanges(uint32_t* first, size_t offset, size_t size, RenderListEntry* entries, FindRangeComparator& comp, void* ctx, RangeCallback callback );

    bool FindTagListRange(RenderListRange* ranges, uint32_t num_ranges, uint32_t tag_list_key, RenderListRange& range);

    // Set the renderer's time and clear submitted lights at the start of a frame,
    // on the render owner. Leaves the game's recording time unchanged.
    void BeginRenderFrameExecution(HRenderContext context, float time, float dt);

    /*
    * Possible event_type see in dmRender::RenderContextEvent enum.
    * Values matches "context_lost"/"context_restored" events from JS code.
    */
    void OnContextEvent(void* context, RenderContextEvent event_type);
    void SetupContextEventCallback(void* context, ContextEventCallback callback);
    void PlatformSetupContextEventCallback(void* context, ContextEventCallback callback);

    // ******************************************************************************************************

    template <typename T>
    class BatchIterator
    {
    public:
        BatchIterator(uint32_t num_entries, T entries, bool (*test_eq_fn)(T prev, T current));
        bool     Next();
        T        Begin();
        uint32_t Length();

    protected:
        T         m_EntriesEnd;
        T         m_Iterator;
        T         m_BatchStart;
        bool      (*m_TestEqFn)(T prev, T current);
    };

    template<typename T>
    BatchIterator<T>::BatchIterator(uint32_t num_entries, T entries, bool (*test_eq_fn)(T prev, T current))
    : m_EntriesEnd(entries + num_entries)
    , m_Iterator(entries)
    , m_BatchStart(0)
    , m_TestEqFn(test_eq_fn)
    {}

    template<typename T>
    bool BatchIterator<T>::Next()
    {
        m_BatchStart = m_Iterator;

        T prev = m_Iterator;
        while (m_Iterator < m_EntriesEnd)
        {
            T next = ++m_Iterator;
            if ((next >= m_EntriesEnd) || !m_TestEqFn(prev, next))
            {
                break;
            }
            prev = next;
        }

        return m_BatchStart < m_EntriesEnd;
    }

    template<typename T>
    T BatchIterator<T>::Begin()
    {
        return m_BatchStart;
    }

    template<typename T>
    uint32_t BatchIterator<T>::Length()
    {
        return (uint32_t)(uintptr_t)(m_Iterator - m_BatchStart);
    }

    // ******************************************************************************************************
}

#endif
