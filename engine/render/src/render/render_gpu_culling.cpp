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

#include "render.h"
#include "render_private.h"
#include "render/culling_instances.spc.embed.h"
#include <algorithm>
#include <dlib/math.h>
#include <dmsdk/dlib/static_assert.h>
#include <dlib/profile.h>
#include <dlib/log.h>
#include <graphics/graphics.h>

DM_PROPERTY_EXTERN(rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectDraws, 0, PROFILE_PROPERTY_FRAME_RESET, "# GPU indirect draw submissions", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectCandidates, 0, PROFILE_PROPERTY_FRAME_RESET, "# model candidates submitted to GPU draws", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectVisible, 0, PROFILE_PROPERTY_FRAME_RESET, "# visible model instances from completed GPU snapshots", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectCulled, 0, PROFILE_PROPERTY_FRAME_RESET, "# culled model instances from completed GPU snapshots", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectStatsReady, 0, PROFILE_PROPERTY_FRAME_RESET, "# draws with completed asynchronous visibility statistics", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectPasses, 0, PROFILE_PROPERTY_FRAME_RESET, "# model compaction dispatches", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuInstanceOutputCapacityBytes, 0, PROFILE_PROPERTY_FRAME_RESET, "# visible instance output buffer bytes, summed per submitted draw", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuInstanceUploadedBytes, 0, PROFILE_PROPERTY_FRAME_RESET, "# persistent model matrix and membership bytes uploaded", &rmtp_Render);

DM_PROPERTY_U32(rmtp_GpuIndirectStatsCandidates, 0, PROFILE_PROPERTY_FRAME_RESET, "# candidates paired with completed GPU snapshots", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectStatsAge, 0, PROFILE_PROPERTY_FRAME_RESET, "Age in frames of the last completed GPU snapshot", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuIndirectStatsRequests, 0, PROFILE_PROPERTY_FRAME_RESET, "# asynchronous visibility statistics copies requested", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuBoundsUploadedBytes, 0, PROFILE_PROPERTY_FRAME_RESET, "# persistent culling bounds bytes uploaded", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuBoundsUploads, 0, PROFILE_PROPERTY_FRAME_RESET, "# persistent culling bounds upload ranges", &rmtp_Render);
DM_PROPERTY_U32(rmtp_GpuBufferResizes, 0, PROFILE_PROPERTY_FRAME_RESET, "# persistent GPU buffer allocations and capacity/layout changes", &rmtp_Render);

namespace dmRender
{
    using namespace dmVMath;

    DM_STATIC_ASSERT(sizeof(GpuCullingBounds) == 8 * sizeof(uint32_t), Invalid_GpuCullingBounds_Size);
    DM_STATIC_ASSERT(BOUNDING_VOLUME_NONE == 0 && BOUNDING_VOLUME_SPHERE == 1 &&
                     BOUNDING_VOLUME_AABB == 2 && BOUNDING_VOLUME_OBB == 3,
                     Invalid_GpuCullingBounds_Types);

    // Must match the workgroup size, scratch layout and passes in culling_instances.cp.
    static const uint32_t GROUP_SIZE = 128;
    static const uint32_t GROUP_WORDS = 5;
    static const uint32_t ARGUMENT_WORDS = 5;

    enum CullingPass
    {
        CULLING_PASS_TEST    = 0,
        CULLING_PASS_SCAN    = 1,
        CULLING_PASS_SCATTER = 2,
    };

    static dmGraphics::ShaderDesc* LoadCullingShaderDesc()
    {
        dmGraphics::ShaderDesc* desc = 0;
        if (dmDDF::LoadMessage(CULLING_INSTANCES_SPC, CULLING_INSTANCES_SPC_SIZE, &desc) != dmDDF::RESULT_OK)
        {
            dmLogWarning("Unable to load the embedded GPU culling program.");
            return 0;
        }

        return desc;
    }

    static void FindCullingUniforms(GpuCullingContext& gpu)
    {
        gpu.m_PlanesLocation = dmGraphics::FindUniformLocation(gpu.m_Program, "frustum_planes");
        gpu.m_ParamsLocation = dmGraphics::FindUniformLocation(gpu.m_Program, "culling_params");
        gpu.m_InstanceParamsLocation = dmGraphics::FindUniformLocation(gpu.m_Program, "instance_params");
        gpu.m_ViewLocation = dmGraphics::FindUniformLocation(gpu.m_Program, "view");
    }

    void InitializeGpuIndirect(HRenderContext context, const RenderContextParams& params)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        gpu.m_Program = 0;
        gpu.m_WorldBuffer = 0;
        gpu.m_Revision = 1;
        gpu.m_SlotRevision = 1;
        gpu.m_BatchRevision = 1;
        gpu.m_DrawCursor = 0;
        gpu.m_BatchCursor = 0;
        gpu.m_DrawCache = 0;
        gpu.m_Frame = 0;
        gpu.m_BoundsBuffer = 0;
        gpu.m_DrawEnabled = 0;
        gpu.m_StatisticsEnabled = 0;
        memset(&gpu.m_Frustum, 0, sizeof(gpu.m_Frustum));

        if (!params.m_GpuDrivenInstancingEnabled ||
            !dmGraphics::IsContextFeatureSupported(context->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_COMPUTE_SHADER) ||
            !dmGraphics::IsContextFeatureSupported(context->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_STORAGE_BUFFER) ||
            !dmGraphics::IsContextFeatureSupported(context->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_INDIRECT_DRAW))
        {
            return;
        }

        dmGraphics::ShaderDesc* desc = LoadCullingShaderDesc();
        if (!desc)
        {
            return;
        }

        // The built-in culling program has only a compute stage.
        dmGraphics::GraphicsContextLimits limits;
        dmGraphics::GetGraphicsContextLimits(context->m_GraphicsContext, limits);
        if (desc->m_Reflection.m_StorageBuffers.m_Count > limits.m_MaxStorageBuffersPerStage)
        {
            dmDDF::FreeMessage(desc);
            return;
        }

        char                 error[512] = {};
        dmGraphics::HProgram program = dmGraphics::NewProgram(context->m_GraphicsContext, desc, error, sizeof(error));
        dmDDF::FreeMessage(desc);
        if (!program)
        {
            dmLogWarning("Model GPU compaction unavailable: %s", error);
            return;
        }

        // A driver can accept the shader module but reject the pipeline. Check
        // before assigning GPU slots, while CPU culling can still see every item.
        if (!dmGraphics::PrepareComputePipeline(context->m_GraphicsContext, program))
        {
            dmGraphics::DeleteProgram(context->m_GraphicsContext, program);
            dmLogWarning("Failed to prepare the model culling pipeline. Using CPU culling.");
            return;
        }

        gpu.m_Program = program;
        FindCullingUniforms(gpu);
        assert(gpu.m_PlanesLocation != dmGraphics::INVALID_UNIFORM_LOCATION);
        assert(gpu.m_ParamsLocation != dmGraphics::INVALID_UNIFORM_LOCATION);
        assert(gpu.m_InstanceParamsLocation != dmGraphics::INVALID_UNIFORM_LOCATION);
        assert(gpu.m_ViewLocation != dmGraphics::INVALID_UNIFORM_LOCATION);
        dmLogInfo("GPU model compaction and indirect draws enabled; other items use CPU culling.");
    }

    void RestoreGpuIndirect(HRenderContext context)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        if (!gpu.m_Program)
        {
            return;
        }

        // The outputs written by the compute shader were lost, even if the view and the items stay the same
        for (uint32_t i = 0; i < gpu.m_Batches.Size(); ++i)
        {
            gpu.m_Batches[i]->m_Computed = 0;
        }

        dmGraphics::ShaderDesc* desc = LoadCullingShaderDesc();
        if (!desc)
        {
            return;
        }

        char error[512] = {};
        if (dmGraphics::ReloadProgram(context->m_GraphicsContext, gpu.m_Program, desc, error, sizeof(error)))
        {
            FindCullingUniforms(gpu);
        }
        else
        {
            dmLogWarning("Failed to restore the model culling program: %s", error);
        }

        dmDDF::FreeMessage(desc);
    }

    static void DeleteGpuRenderBatch(HRenderContext context, HGpuRenderBatch batch);

    void TrimGpuRenderBatches(HRenderContext context, uint32_t count)
    {
        dmArray<HGpuRenderBatch>& batches = context->m_GpuCullingContext.m_Batches;
        while (batches.Size() > count)
        {
            DeleteGpuRenderBatch(context, batches.Back());
            batches.Pop();
        }
    }

    void FinalizeGpuIndirect(HRenderContext context)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        TrimGpuRenderBatches(context, 0);

        for (uint32_t i = 0; i < gpu.m_DrawCaches.Size(); ++i)
        {
            delete gpu.m_DrawCaches[i];
        }

        if (gpu.m_BoundsBuffer)
        {
            dmGraphics::DeleteStorageBuffer(context->m_GraphicsContext, gpu.m_BoundsBuffer);
        }

        if (gpu.m_WorldBuffer)
        {
            dmGraphics::DeleteStorageBuffer(context->m_GraphicsContext, gpu.m_WorldBuffer);
        }

        if (gpu.m_Program)
        {
            dmGraphics::DeleteProgram(context->m_GraphicsContext, gpu.m_Program);
        }
    }

    bool IsGpuIndirectSupported(HRenderContext context)
    {
        return context->m_GpuCullingContext.m_Program != 0;
    }

    static void QueueGpuUpload(HRenderContext context, dmArray<uint32_t>& dirty, uint32_t slot)
    {
        if (dirty.Full())
        {
            dirty.OffsetCapacity(dmMath::Max(256u, dirty.Capacity() / 2));
        }

        dirty.Push(slot);
        context->m_PersistentRenderItems[slot].m_GpuRevision = ++context->m_GpuCullingContext.m_Revision;
    }

    void MarkGpuWorldDirty(HRenderContext context, uint32_t slot)
    {
        PersistentRenderItem& item = context->m_PersistentRenderItems[slot];
        if (item.m_GpuSlot != ~0u && !item.m_GpuWorldDirty)
        {
            QueueGpuUpload(context, context->m_GpuCullingContext.m_DirtyWorldSlots, slot);
            item.m_GpuWorldDirty = 1;
        }
    }

    void MarkGpuBoundsDirty(HRenderContext context, uint32_t slot)
    {
        PersistentRenderItem& item = context->m_PersistentRenderItems[slot];
        if (item.m_GpuSlot != ~0u && !item.m_GpuBoundsDirty)
        {
            QueueGpuUpload(context, context->m_GpuCullingContext.m_DirtyBoundsSlots, slot);
            item.m_GpuBoundsDirty = 1;
        }
    }

    void SetRenderItemGpuDriven(HRenderContext context, HRenderItem handle, bool eligible)
    {
        uint32_t              slot = (uint32_t)handle;
        PersistentRenderItem& item = context->m_PersistentRenderItems[slot];
        assert(item.m_Alive && item.m_Generation == (uint32_t)(handle >> 32));
        eligible &= IsGpuIndirectSupported(context);
        if ((item.m_GpuSlot != ~0u) == eligible)
        {
            return;
        }

        GpuCullingContext& gpu = context->m_GpuCullingContext;
        if (eligible)
        {
            if (gpu.m_RenderSlots.Full())
            {
                gpu.m_RenderSlots.OffsetCapacity(dmMath::Max(256u, gpu.m_RenderSlots.Capacity() / 2));
            }

            item.m_GpuSlot = gpu.m_RenderSlots.Size();
            gpu.m_RenderSlots.Push(slot);
            MarkGpuBoundsDirty(context, slot);
            MarkGpuWorldDirty(context, slot);
        }
        else
        {
            uint32_t moved = gpu.m_RenderSlots.Back();
            gpu.m_RenderSlots[item.m_GpuSlot] = moved;
            gpu.m_RenderSlots.SetSize(gpu.m_RenderSlots.Size() - 1);
            if (moved != slot)
            {
                context->m_PersistentRenderItems[moved].m_GpuSlot = item.m_GpuSlot;
                MarkGpuBoundsDirty(context, moved);
                MarkGpuWorldDirty(context, moved);
            }

            item.m_GpuSlot = ~0u;
        }

        ++gpu.m_SlotRevision;
        context->m_RenderItemDispatches[item.m_Dispatch]->m_GpuBatchRevision = ++gpu.m_BatchRevision;
        context->m_RenderList[slot].m_FrustumHash = FRUSTUM_HASH_UNINITIALIZED;
    }

    static void DeleteGpuRenderBatch(HRenderContext context, HGpuRenderBatch batch)
    {
        if (batch->m_FallbackBuffer)
        {
            dmGraphics::DeleteVertexBuffer(batch->m_FallbackBuffer);
        }

        if (batch->m_SlotBuffer)
        {
            dmGraphics::DeleteStorageBuffer(context->m_GraphicsContext, batch->m_SlotBuffer);
        }

        if (batch->m_InstanceBuffer)
        {
            dmGraphics::DeleteStorageBuffer(context->m_GraphicsContext, batch->m_InstanceBuffer);
        }

        if (batch->m_ArgumentBuffer)
        {
            dmGraphics::DeleteStorageBuffer(context->m_GraphicsContext, batch->m_ArgumentBuffer);
        }

        if (batch->m_Readback)
        {
            dmGraphics::DeleteStorageBufferReadback(batch->m_Readback);
        }

        delete batch;
    }

    static void PackBounds(const PersistentRenderItem& item, GpuCullingBounds* bounds)
    {
        memset(bounds, 0, sizeof(*bounds));
        if (!item.m_Alive || !item.m_Enabled || item.m_GpuSlot == ~0u)
        {
            return;
        }

        bounds->m_Type = item.m_BoundingVolumeType;
        if (item.m_BoundingVolumeType == BOUNDING_VOLUME_SPHERE)
        {
            memcpy(bounds->m_Data, item.m_Bounds, 4 * sizeof(float));
            return;
        }

        if (item.m_BoundingVolumeType == BOUNDING_VOLUME_NONE)
        {
            return;
        }

        const float* b = item.m_Bounds;
        Vector3      min(b[0], b[1], b[2]);
        Vector3      max(b[3], b[4], b[5]);
        Point3       center((min + max) * 0.5f);
        Vector3      extents = (max - min) * 0.5f;
        for (uint32_t i = 0; i < 3; ++i)
        {
            bounds->m_Data[i] = center[i];
            bounds->m_Data[3 + i] = extents[i];
        }
    }

    static bool UseDirtySpan(const dmArray<uint32_t>& dirty)
    {
        // Scattered updates otherwise allocate a staging buffer and encoder for
        // every small range. Bound this CPU cost by copying the covering span.
        uint32_t ranges = 1;
        for (uint32_t i = 1; i < dirty.Size(); ++i)
        {
            if (dirty[i] > dirty[i - 1] + 2 && ++ranges > 64)
            {
                return true;
            }
        }

        return false;
    }

    // Keep the previous allocation usable until its replacement succeeds.
    static bool ResizeStorageBuffer(HRenderContext context, dmGraphics::HStorageBuffer* buffer, uint64_t size, bool replace)
    {
        dmGraphics::HContext graphics = context->m_GraphicsContext;
        uint64_t current_size = *buffer ? dmGraphics::GetStorageBufferSize(graphics, *buffer) : 0;
        if (!replace && current_size >= size)
        {
            return true;
        }

        dmGraphics::GraphicsContextLimits limits = {};
        dmGraphics::GetGraphicsContextLimits(graphics, limits);
        uint64_t max_size = dmMath::Min((uint64_t)UINT32_MAX, limits.m_MaxStorageBufferRange) & ~3ULL;
        if (size > max_size)
        {
            return false;
        }

        // Grow reused outputs geometrically. Exact-size reallocations for every
        // scene increment can retain many old GPU allocations until frame end.
        uint64_t capacity = size;
        if (!replace && current_size)
        {
            capacity = dmMath::Max(size, dmMath::Min(current_size * 2, max_size));
        }

        dmGraphics::HStorageBuffer replacement = dmGraphics::NewStorageBuffer(graphics, (uint32_t)capacity, 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        if (!replacement && capacity != size)
        {
            replacement = dmGraphics::NewStorageBuffer(graphics, (uint32_t)size, 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        }

        if (!replacement)
        {
            return false;
        }

        if (*buffer)
        {
            dmGraphics::DeleteStorageBuffer(graphics, *buffer);
        }

        *buffer = replacement;
        DM_PROPERTY_ADD_U32(rmtp_GpuBufferResizes, 1);
        return true;
    }

    static bool EnsureGpuBatchCapacity(HRenderContext context, HGpuRenderBatch batch, uint32_t count, uint32_t stride, uint32_t groups)
    {
        // Changing the offsets requires new outputs, but the same storage fits.
        // A stride change can switch between matrices and compact instance IDs.
        bool stride_changed = !batch->m_Computed || batch->m_Layout.m_Stride != stride;
        if (!stride_changed && count <= batch->m_Slots.Size())
        {
            return true;
        }

        // The shader stores a count and four visibility words per group after the draw arguments.
        const uint32_t scratch_words = groups > 1 ? groups * GROUP_WORDS : 0;
        const uint32_t argument_bytes = (ARGUMENT_WORDS + scratch_words) * sizeof(uint32_t);
        return ResizeStorageBuffer(context, &batch->m_SlotBuffer, (uint64_t)count * sizeof(uint32_t), false) &&
               ResizeStorageBuffer(context, &batch->m_InstanceBuffer, (uint64_t)count * stride, stride_changed) &&
               ResizeStorageBuffer(context, &batch->m_ArgumentBuffer, argument_bytes, false);
    }

    static Result AddToRenderCpuBatch(HRenderContext context, RenderObject* object, HGpuRenderBatch batch,
                                      const uint32_t* slots, uint32_t count, const InstanceTransformLayout& layout)
    {
        // GPU classification has already bypassed CPU visibility and packing.
        // Recover both here if a storage-buffer limit or allocation prevents compaction.
        // A failed slot or argument upload also requires a fresh GPU batch next time.
        batch->m_Computed = 0;
        batch->m_VisibleInstanceProgram = 0;
        const uint32_t stride = layout.m_Stride;
        if ((uint64_t)count * stride > UINT32_MAX)
        {
            return RESULT_OUT_OF_RESOURCES;
        }

        dmArray<uint8_t> instances;
        instances.SetCapacity(count * stride);
        instances.SetSize(count * stride);
        uint32_t visible = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PersistentRenderItem& item = context->m_PersistentRenderItems[slots[i]];
            if (context->m_GpuCullingContext.m_Frustum.m_NumPlanes && !TestRenderItemBoundingVolume(context->m_GpuCullingContext.m_Frustum, item))
            {
                continue;
            }

            uint8_t* instance = instances.Begin() + visible++ * stride;
            memset(instance, 0, stride);
            if (layout.m_WorldOffset >= 0)
            {
                memcpy(instance + layout.m_WorldOffset, &item.m_WorldTransform, sizeof(Matrix4));
            }

            if (layout.m_NormalOffset >= 0)
            {
                Matrix4 normal = GetNormalMatrix(context, item.m_WorldTransform);
                const float* normal_values = (const float*)&normal;
                size_t column_size = layout.m_NormalDimension * sizeof(float);
                for (uint32_t column = 0; column < layout.m_NormalDimension; ++column)
                {
                    memcpy(instance + layout.m_NormalOffset + column * column_size, normal_values + column * 4, column_size);
                }
            }
        }

        if (!visible)
        {
            return RESULT_OK;
        }

        if (!batch->m_FallbackBuffer)
        {
            batch->m_FallbackBuffer = dmGraphics::NewVertexBuffer(context->m_GraphicsContext, visible * stride,
                                                                  instances.Begin(), dmGraphics::BUFFER_USAGE_STREAM_DRAW);
        }
        else
        {
            dmGraphics::SetVertexBufferData(batch->m_FallbackBuffer, visible * stride, instances.Begin(), dmGraphics::BUFFER_USAGE_STREAM_DRAW);
        }

        if (!batch->m_FallbackBuffer)
        {
            return RESULT_OUT_OF_RESOURCES;
        }

        object->m_VertexBuffers[1] = batch->m_FallbackBuffer;
        object->m_VertexBufferOffsets[1] = 0;
        object->m_InstanceCount = visible;
        return AddToRender(context, object);
    }

    static Result FallbackGpuBatch(HRenderContext context, RenderObject* object, HGpuRenderBatch batch,
                                   const uint32_t* slots, uint32_t count, const InstanceTransformLayout& layout)
    {
        uint32_t previous_count = context->m_RenderObjects.Size();
        Result result = AddToRenderCpuBatch(context, object, batch, slots, count, layout);
        // An entirely culled or failed fallback has no queued buffer user.
        if (context->m_RenderObjects.Size() != previous_count)
        {
            ++context->m_GpuCullingContext.m_BatchCursor;
        }

        return result;
    }

    // Both queues refer to renderer slots until upload. The dense GPU slot can
    // change when an item is removed, so resolve it only after the last edit.
    static void UpdateGpuInput(PersistentRenderItem& item, dmArray<GpuCullingBounds>& bounds)
    {
        if (item.m_GpuSlot != ~0u)
        {
            PackBounds(item, &bounds[item.m_GpuSlot]);
        }
    }

    static void UpdateGpuInput(PersistentRenderItem& item, dmArray<Matrix4>& worlds)
    {
        if (item.m_GpuSlot != ~0u)
        {
            worlds[item.m_GpuSlot] = item.m_WorldTransform;
        }
    }

    static void ClearGpuInputDirty(PersistentRenderItem& item, const dmArray<GpuCullingBounds>&)
    {
        item.m_GpuBoundsDirty = 0;
    }

    static void ClearGpuInputDirty(PersistentRenderItem& item, const dmArray<Matrix4>&)
    {
        item.m_GpuWorldDirty = 0;
    }

    template <typename T>
    static bool UploadGpuInputs(HRenderContext context, dmGraphics::HStorageBuffer* buffer, dmArray<T>& data, dmArray<uint32_t>& dirty)
    {
        GpuCullingContext& gpu = context->m_GpuCullingContext;
        const dmArray<uint32_t>& slots = gpu.m_RenderSlots;
        if (dirty.Empty() && *buffer && data.Size() == slots.Size())
        {
            return true;
        }

        DM_PROFILE("GpuInstanceUpload");
        if (data.Capacity() < slots.Capacity())
        {
            data.SetCapacity(slots.Capacity());
        }

        data.SetSize(slots.Size());

        dmGraphics::HContext graphics = context->m_GraphicsContext;
        uint64_t capacity = (uint64_t)data.Capacity() * sizeof(T);
        bool resized = !*buffer || dmGraphics::GetStorageBufferSize(graphics, *buffer) < capacity;
        if (resized && !ResizeStorageBuffer(context, buffer, capacity, false))
        {
            return false;
        }

        // Keep renderer-slot dirty entries intact until every upload succeeds.
        // The scratch list holds dense GPU slots for sorting and range merging.
        dmArray<uint32_t>& dirty_slots = gpu.m_UploadSlots;
        if (dirty_slots.Capacity() < dirty.Size())
        {
            dirty_slots.SetCapacity(dirty.Size());
        }

        dirty_slots.SetSize(0);
        for (uint32_t i = 0; i < dirty.Size(); ++i)
        {
            PersistentRenderItem& item = context->m_PersistentRenderItems[dirty[i]];
            UpdateGpuInput(item, data);
            if (item.m_GpuSlot != ~0u)
            {
                dirty_slots.Push(item.m_GpuSlot);
            }
        }

        uint32_t count = dirty_slots.Size();

        bool full = resized || count > slots.Size() / 2;
        if (!full && count > 1)
        {
            std::sort(dirty_slots.Begin(), dirty_slots.End());
        }

        uint32_t bytes = 0;
        uint32_t uploads = 0;
        if (full || (count && UseDirtySpan(dirty_slots)))
        {
            uint32_t first = full ? 0 : dirty_slots[0];
            uint32_t end = full ? slots.Size() : dirty_slots.Back() + 1;
            bytes = (end - first) * sizeof(T);
            if (!dmGraphics::TrySetStorageBufferSubData(graphics, *buffer, first * sizeof(T), bytes, data.Begin() + first))
            {
                // A new buffer has no old records to preserve. Recreate it so
                // the next attempt uploads every slot, including clean ones.
                if (resized)
                {
                    dmGraphics::DeleteStorageBuffer(graphics, *buffer);
                    *buffer = 0;
                }

                return false;
            }

            uploads = 1;
        }
        else
        {
            for (uint32_t i = 0; i < count;)
            {
                uint32_t first = dirty_slots[i++];
                uint32_t end = first + 1;
                // A one-record gap costs less than a separate staging upload.
                while (i < count && dirty_slots[i] <= end + 1)
                {
                    end = dirty_slots[i++] + 1;
                }

                uint32_t size = (end - first) * sizeof(T);
                if (!dmGraphics::TrySetStorageBufferSubData(graphics, *buffer, first * sizeof(T), size, data.Begin() + first))
                {
                    if (resized)
                    {
                        dmGraphics::DeleteStorageBuffer(graphics, *buffer);
                        *buffer = 0;
                    }

                    return false;
                }

                bytes += size;
                ++uploads;
            }
        }

        for (uint32_t i = 0; i < dirty.Size(); ++i)
        {
            ClearGpuInputDirty(context->m_PersistentRenderItems[dirty[i]], data);
        }

        dirty.SetSize(0);
        if (buffer == &context->m_GpuCullingContext.m_BoundsBuffer)
        {
            DM_PROPERTY_ADD_U32(rmtp_GpuBoundsUploadedBytes, bytes);
            DM_PROPERTY_ADD_U32(rmtp_GpuBoundsUploads, uploads);
        }
        else
        {
            DM_PROPERTY_ADD_U32(rmtp_GpuInstanceUploadedBytes, bytes);
        }

        return true;
    }

    static bool BatchInputsChanged(HRenderContext context, const GpuRenderBatch& batch)
    {
        const GpuCullingContext& gpu = context->m_GpuCullingContext;
        if (batch.m_Revision == gpu.m_Revision)
        {
            return false;
        }

        if (batch.m_SlotRevision == gpu.m_SlotRevision && batch.m_Slots.Size() == gpu.m_RenderSlots.Size())
        {
            return true;
        }

        // Assigning or moving a dense slot also dirties the item's inputs.
        // An edit to one mesh must not invalidate every other batch.
        for (uint32_t i = 0; i < batch.m_Slots.Size(); ++i)
        {
            if (context->m_PersistentRenderItems[batch.m_Slots[i]].m_GpuRevision > batch.m_Revision)
            {
                return true;
            }
        }

        return false;
    }

    static void DispatchGpuCulling(HRenderContext context, HGpuRenderBatch batch, uint32_t groups)
    {
        dmGraphics::HContext graphics = context->m_GraphicsContext;
        const GpuCullingContext& gpu = context->m_GpuCullingContext;
        // The compute program owns set 0, binding 5. An application buffer at
        // that binding could replace the frustum constants or be discarded by
        // pipeline layout validation, so borrow the binding for this dispatch.
        dmGraphics::HUniformBuffer previous_constants = dmGraphics::GetBoundUniformBuffer(graphics, 0, 5);
        dmGraphics::EnableUniformBuffer(graphics, 0, 0, 5);
        dmGraphics::EnableProgram(graphics, gpu.m_Program);
        if (batch->m_Frustum.m_NumPlanes)
        {
            dmGraphics::SetConstantV4(graphics, batch->m_Frustum.m_Planes, batch->m_Frustum.m_NumPlanes, gpu.m_PlanesLocation);
        }

        const InstanceTransformLayout& layout = batch->m_Layout;
        Vector4 params((float)batch->m_Slots.Size(), (float)batch->m_Frustum.m_NumPlanes,
                       layout.m_Stride / 4.0f, layout.m_WorldOffset / 4.0f);
        Vector4 instance_params(layout.m_NormalOffset / 4.0f, batch->m_VisibleInstanceProgram ? 1.0f : 0.0f,
                                (float)layout.m_NormalDimension, CULLING_PASS_TEST);
        dmGraphics::SetConstantV4(graphics, &params, 1, gpu.m_ParamsLocation);
        dmGraphics::SetConstantV4(graphics, &instance_params, 1, gpu.m_InstanceParamsLocation);
        dmGraphics::SetConstantM4(graphics, (const Vector4*)&batch->m_View, 1, gpu.m_ViewLocation);

        // Borrow the compute bindings only for the duration of this dispatch.
        dmGraphics::HStorageBuffer buffers[] = {
            gpu.m_BoundsBuffer, gpu.m_WorldBuffer, batch->m_SlotBuffer, batch->m_InstanceBuffer, batch->m_ArgumentBuffer
        };
        dmGraphics::HStorageBuffer previous[DM_ARRAY_SIZE(buffers)];
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(buffers); ++i)
        {
            previous[i] = dmGraphics::GetBoundStorageBuffer(graphics, 0, i);
            dmGraphics::EnableStorageBuffer(graphics, buffers[i], 0, i);
        }

        dmGraphics::DispatchCompute(graphics, groups, 1, 1);
        if (groups > 1)
        {
            // Scan group counts, then scatter visible instances in draw order.
            instance_params.setW(CULLING_PASS_SCAN);
            dmGraphics::SetConstantV4(graphics, &instance_params, 1, gpu.m_InstanceParamsLocation);
            dmGraphics::DispatchCompute(graphics, 1, 1, 1);
            instance_params.setW(CULLING_PASS_SCATTER);
            dmGraphics::SetConstantV4(graphics, &instance_params, 1, gpu.m_InstanceParamsLocation);
            dmGraphics::DispatchCompute(graphics, groups, 1, 1);
        }

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(buffers); ++i)
        {
            dmGraphics::EnableStorageBuffer(graphics, previous[i], 0, i);
        }

        dmGraphics::DisableProgram(graphics);
        dmGraphics::EnableUniformBuffer(graphics, previous_constants, 0, 5);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectPasses, groups > 1 ? 3 : 1);
    }

    Result AddToRender(HRenderContext context, RenderObject* object, const uint32_t* slots, uint32_t count,
                       const InstanceTransformLayout& layout)
    {
        DM_PROFILE("GpuModelBatch");
        if (!context)
        {
            return RESULT_INVALID_CONTEXT;
        }

        assert(layout.m_Stride && layout.m_Stride % sizeof(float) == 0);
        assert(layout.m_NormalOffset < 0 || layout.m_NormalDimension == 3 || layout.m_NormalDimension == 4);
        if (count == 0)
        {
            return RESULT_OK;
        }

        if (context->m_RenderObjects.Full())
        {
            // Use the ordinary draw limit warning and result.
            return AddToRender(context, object);
        }

        GpuCullingContext& gpu = context->m_GpuCullingContext;
        // Each queued instance draw needs distinct outputs. Ordinary draws do
        // not advance this cursor, so CPU batching does not churn GPU caches.
        uint32_t index = gpu.m_BatchCursor;
        if (index == gpu.m_Batches.Size())
        {
            if (gpu.m_Batches.Full())
            {
                gpu.m_Batches.OffsetCapacity(dmMath::Max(16u, gpu.m_Batches.Capacity() / 2));
            }

            gpu.m_Batches.Push(new GpuRenderBatch());
        }

        HGpuRenderBatch batch = gpu.m_Batches[index];
        dmGraphics::HContext graphics = context->m_GraphicsContext;
        // Keep the material's matrix layout for CPU fallback even when the GPU writes only IDs.
        InstanceTransformLayout output_layout = layout;
        // The object's material selects the pass by tag. Its override supplies
        // the actual shader, which may use a different instance stream.
        HMaterial material = context->m_Material ? context->m_Material : object->m_Material;
        batch->m_VisibleInstanceProgram = 0;
        if (material && layout.m_WorldOffset >= 0 && layout.m_NormalOffset < 0)
        {
            batch->m_VisibleInstanceProgram = GetMaterialVisibleInstanceProgram(material);
        }

        if (batch->m_VisibleInstanceProgram)
        {
            output_layout.m_Stride = sizeof(uint32_t);
            output_layout.m_WorldOffset = -1;
        }

        if (batch->m_Readback)
        {
            uint32_t arguments[ARGUMENT_WORDS];
            dmGraphics::BufferReadbackStatus status = dmGraphics::PollStorageBufferReadback(batch->m_Readback, arguments);
            if (status == dmGraphics::BUFFER_READBACK_READY)
            {
                batch->m_StatisticsCandidates = batch->m_ReadbackCandidates;
                batch->m_StatisticsVisible = arguments[1];
                batch->m_StatisticsFrame = batch->m_ReadbackFrame;
            }
            else if (status == dmGraphics::BUFFER_READBACK_FAILED)
            {
                // Retry the count even if the cached draw needs no new culling.
                batch->m_StatisticsDirty = 1;
            }

            if (status != dmGraphics::BUFFER_READBACK_PENDING)
            {
                dmGraphics::DeleteStorageBufferReadback(batch->m_Readback);
                batch->m_Readback = 0;
            }
        }

        bool cached_membership = gpu.m_DrawCache && batch->m_ListCache == gpu.m_DrawCache &&
                                 batch->m_ListGeneration == gpu.m_DrawCache->m_Generation && batch->m_CachedSlots == slots;
        // A slot edit requires checking this batch even when a new camera
        // would otherwise skip the input check and just rerun compaction.
        bool slots_changed = batch->m_SlotRevision != gpu.m_SlotRevision;
        bool membership_changed = !batch->m_Computed || batch->m_Slots.Size() != count ||
                                  (!cached_membership && memcmp(batch->m_Slots.Begin(), slots, count * sizeof(uint32_t))) ||
                                  (slots_changed && BatchInputsChanged(context, *batch));
        batch->m_ListCache = gpu.m_DrawCache;
        batch->m_ListGeneration = gpu.m_DrawCache ? gpu.m_DrawCache->m_Generation : 0;
        batch->m_CachedSlots = gpu.m_DrawCache ? slots : 0;

        const uint32_t groups = (count + GROUP_SIZE - 1) / GROUP_SIZE;
        dmGraphics::HStorageBuffer previous_arguments = batch->m_ArgumentBuffer;
        if (!EnsureGpuBatchCapacity(context, batch, count, output_layout.m_Stride, groups) ||
            !UploadGpuInputs(context, &gpu.m_BoundsBuffer, gpu.m_Bounds, gpu.m_DirtyBoundsSlots) ||
            !UploadGpuInputs(context, &gpu.m_WorldBuffer, gpu.m_Worlds, gpu.m_DirtyWorldSlots))
        {
            return FallbackGpuBatch(context, object, batch, slots, count, layout);
        }

        if (membership_changed)
        {
            if (batch->m_Slots.Capacity() < count)
            {
                batch->m_Slots.SetCapacity(count);
            }

            batch->m_Slots.SetSize(count);
            memcpy(batch->m_Slots.Begin(), slots, count * sizeof(uint32_t));
            if (gpu.m_UploadSlots.Capacity() < count)
            {
                gpu.m_UploadSlots.SetCapacity(count);
            }

            gpu.m_UploadSlots.SetSize(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t slot = context->m_PersistentRenderItems[slots[i]].m_GpuSlot;
                assert(slot != ~0u);
                gpu.m_UploadSlots[i] = slot;
            }

            if (!dmGraphics::TrySetStorageBufferSubData(graphics, batch->m_SlotBuffer, 0, count * sizeof(uint32_t), gpu.m_UploadSlots.Begin()))
            {
                return FallbackGpuBatch(context, object, batch, slots, count, layout);
            }

            DM_PROPERTY_ADD_U32(rmtp_GpuInstanceUploadedBytes, count * sizeof(uint32_t));
        }

        uint32_t first_index = object->m_VertexStart / (object->m_IndexType == dmGraphics::TYPE_UNSIGNED_INT ? 4u : 2u);
        bool arguments_changed = !batch->m_Computed || batch->m_ArgumentBuffer != previous_arguments ||
                                 batch->m_IndexCount != object->m_VertexCount || batch->m_FirstIndex != first_index;
        bool layout_changed = memcmp(&batch->m_Layout, &output_layout, sizeof(output_layout)) != 0;
        bool recompute = membership_changed || layout_changed || arguments_changed ||
                         !batch->HasFrustum(gpu.m_Frustum) ||
                         (layout.m_NormalOffset >= 0 && memcmp(&batch->m_View, &context->m_View, sizeof(Matrix4)) != 0) ||
                         (!slots_changed && BatchInputsChanged(context, *batch));
        if (recompute)
        {
            DM_PROFILE("GpuModelCompaction");
            // Compute overwrites the instance count. Avoid resetting it via a CPU
            // upload, which would submit the preceding command encoder on WebGPU.
            if (arguments_changed)
            {
                uint32_t arguments[ARGUMENT_WORDS] = { object->m_VertexCount, 0, first_index, 0, 0 };
                if (!dmGraphics::TrySetStorageBufferSubData(graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments))
                {
                    return FallbackGpuBatch(context, object, batch, slots, count, layout);
                }
            }

            batch->m_Frustum = gpu.m_Frustum;
            batch->m_View = context->m_View;
            batch->m_Layout = output_layout;
            batch->m_IndexCount = object->m_VertexCount;
            batch->m_FirstIndex = first_index;
            DispatchGpuCulling(context, batch, groups);
            batch->m_Computed = 1;
            batch->m_StatisticsDirty = 1;
        }

        batch->m_Revision = gpu.m_Revision;
        batch->m_SlotRevision = gpu.m_SlotRevision;
        // Statistics are optional. Cached compaction keeps its previous snapshot
        // instead of splitting a render pass for another copy of the same count.
        // If a previous readback is pending, capture the newer result once ready.
        if (gpu.m_StatisticsEnabled && batch->m_StatisticsDirty && !batch->m_Readback)
        {
            batch->m_Readback = dmGraphics::RequestStorageBufferReadback(graphics, batch->m_ArgumentBuffer, 0, ARGUMENT_WORDS * sizeof(uint32_t));
            if (batch->m_Readback)
            {
                batch->m_ReadbackCandidates = count;
                batch->m_ReadbackFrame = gpu.m_Frame;
                batch->m_StatisticsDirty = 0;
                DM_PROPERTY_ADD_U32(rmtp_GpuIndirectStatsRequests, 1);
            }
        }

        object->m_VertexBuffers[1] = batch->m_VisibleInstanceProgram ? 0 : dmGraphics::GetStorageBufferVertexView(graphics, batch->m_InstanceBuffer);
        if (batch->m_VisibleInstanceProgram)
        {
            object->m_VertexDeclarations[1] = 0;
        }

        DM_PROPERTY_ADD_U32(rmtp_GpuInstanceOutputCapacityBytes, dmGraphics::GetStorageBufferSize(graphics, batch->m_InstanceBuffer));
        object->m_VertexBufferOffsets[1] = 0;
        Result result = AddToRender(context, object);
        if (result == RESULT_OK)
        {
            // Only indirect draws need a batch. Leave gaps for preceding CPU draws.
            uint32_t render_index = context->m_RenderObjects.Size() - 1;
            if (gpu.m_RenderBatches.Capacity() <= render_index)
            {
                gpu.m_RenderBatches.SetCapacity(context->m_RenderObjects.Capacity());
            }

            while (gpu.m_RenderBatches.Size() < render_index)
            {
                gpu.m_RenderBatches.Push(0);
            }

            gpu.m_RenderBatches.Push(batch);
            ++gpu.m_BatchCursor;
        }

        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectDraws, 1);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectCandidates, count);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectVisible, batch->m_StatisticsVisible);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectCulled, batch->m_StatisticsCandidates - batch->m_StatisticsVisible);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectStatsReady, batch->m_StatisticsCandidates != 0);
        DM_PROPERTY_ADD_U32(rmtp_GpuIndirectStatsCandidates, batch->m_StatisticsCandidates);
        if (batch->m_StatisticsCandidates)
        {
            DM_PROPERTY_SET_U32(rmtp_GpuIndirectStatsAge, gpu.m_Frame - batch->m_StatisticsFrame);
        }

        return result;
    }

} // namespace dmRender
