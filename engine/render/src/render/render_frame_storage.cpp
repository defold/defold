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
#include <stdlib.h>
#include <string.h>

#include <dlib/align.h>
#include <dlib/log.h>
#include <dlib/memory.h>

#include "render_frame_storage.h"

namespace dmRender
{
    // Storage validity, separate from the queue's scheduling/ownership states. Normal
    // capture goes Free -> Building -> Sealed -> Resetting -> Free. Cancellation or
    // failed capture goes Building -> Resetting -> Free without exposing a reader view.
    enum RenderFrameStorageState
    {
        RENDER_FRAME_STORAGE_FREE,      // Empty reusable storage, before BeginRenderFrame.
        RENDER_FRAME_STORAGE_BUILDING,  // Game-owner capture; errors stay sticky until reset.
        RENDER_FRAME_STORAGE_SEALED,    // Immutable reader view; reset only after CPU readers finish.
        RENDER_FRAME_STORAGE_RESETTING, // Releasing adopted references; prevents callback reentry.
    };

    // One adopted resource reference. The producer is responsible for retaining before insertion.
    struct RenderFrameReference
    {
        FRenderFrameRelease m_Release;
        void*               m_Resource;
        void*               m_Context;
    };

    // Append-only backing storage preserves existing table pointers when a later table needs growth.
    struct RenderFrameDynamicBlock
    {
        uint8_t*                 m_Payload;
        RenderFrameDynamicBlock* m_Next;
        uint32_t                 m_Capacity;
        uint32_t                 m_Used;
    };

    // Fixed storage and retained dynamic blocks are reused without clearing payload bytes.
    // Only the producer mutates storage; publication makes the sealed view immutable
    // until the queue returns retirement to that producer.
    struct RenderFrameStorage
    {
        RenderFrameView          m_View;
        RenderFrameLimits        m_Limits;
        uint8_t*                 m_Payload;
        RenderFrameTable*        m_Tables;
        RenderFrameReference*    m_References;
        RenderFrameDynamicBlock* m_DynamicBlocks;
        RenderFrameDynamicBlock* m_CurrentDynamicBlock;
        RenderFrameStorageState  m_State;
        RenderFrameResult        m_Error;
        uint8_t                  m_AllowGrowth : 1;
    };

    uint64_t GetRenderFrameStorageSize(const RenderFrameLimits& limits)
    {
        return sizeof(RenderFrameStorage) + (uint64_t)limits.m_PayloadBytes
               + (uint64_t)limits.m_MaxTables * sizeof(RenderFrameTable)
               + (uint64_t)limits.m_MaxReferences * sizeof(RenderFrameReference);
    }

    HRenderFrameStorage NewRenderFrame(const RenderFrameLimits& limits, bool allow_growth)
    {
        const uint64_t table_bytes = (uint64_t)limits.m_MaxTables * sizeof(RenderFrameTable);
        const uint64_t reference_bytes = (uint64_t)limits.m_MaxReferences * sizeof(RenderFrameReference);
        // All individual allocations fit the unsigned size accepted by dmMemory,
        // including on 32-bit targets. Never truncate an oversized capacity.
        if (table_bytes > UINT32_MAX || reference_bytes > UINT32_MAX)
        {
            return 0;
        }

        RenderFrameStorage* frame = (RenderFrameStorage*)calloc(1, sizeof(RenderFrameStorage));
        if (!frame)
        {
            return 0;
        }
        frame->m_Limits = limits;
        frame->m_AllowGrowth = allow_growth;
        frame->m_State = RENDER_FRAME_STORAGE_FREE;
        frame->m_Error = RENDER_FRAME_OK;

        if (limits.m_PayloadBytes)
        {
            // Mixed payload arena: support every alignment accepted by the table allocator.
            dmMemory::Result allocation_result = dmMemory::AlignedMalloc((void**)&frame->m_Payload, 16, limits.m_PayloadBytes);
            if (allocation_result != dmMemory::RESULT_OK)
            {
                DeleteRenderFrame(frame);
                return 0;
            }
        }

        frame->m_Tables = (RenderFrameTable*) malloc((size_t) table_bytes);
        frame->m_References = (RenderFrameReference*) malloc((size_t) reference_bytes);
        if ((table_bytes && !frame->m_Tables) || (reference_bytes && !frame->m_References))
        {
            DeleteRenderFrame(frame);
            return 0;
        }
        frame->m_View.m_Payload = frame->m_Payload;
        return frame;
    }

    void BeginRenderFrame(HRenderFrameStorage frame, RenderFrameId frame_id)
    {
        assert(frame->m_State == RENDER_FRAME_STORAGE_FREE);
        assert(frame->m_Error == RENDER_FRAME_OK);
        frame->m_View.m_FrameId = frame_id;
        frame->m_State = RENDER_FRAME_STORAGE_BUILDING;
    }

    static inline RenderFrameResult FailCapture(HRenderFrameStorage frame, RenderFrameResult error)
    {
        frame->m_Error = error;
        return error;
    }

    static inline RenderFrameResult FailCapacity(HRenderFrameStorage frame, const char* budget, uint64_t required, uint32_t limit)
    {
        dmLogError("Render frame %s budget exceeded (required %llu, limit %u).", budget, (unsigned long long)required, limit);
        return FailCapture(frame, RENDER_FRAME_CAPACITY_EXCEEDED);
    }

    static RenderFrameResult CheckCapture(HRenderFrameStorage frame)
    {
        if (frame->m_Error != RENDER_FRAME_OK)
        {
            return frame->m_Error;
        }
        else if (frame->m_State != RENDER_FRAME_STORAGE_BUILDING)
        {
            return FailCapture(frame, RENDER_FRAME_INVALID_STATE);
        }
        return RENDER_FRAME_OK;
    }

    RenderFrameResult FailRenderFrame(HRenderFrameStorage frame, RenderFrameResult error)
    {
        assert(error != RENDER_FRAME_OK);
        RenderFrameResult result = CheckCapture(frame);
        return result != RENDER_FRAME_OK ? result : FailCapture(frame, error);
    }

    // During capture, callers keep table indices and pointers to separately stored
    // payloads. Both stay valid if realloc moves the table or reference array.
    // SealRenderFrame gives readers a direct pointer to the table array, so it
    // must stay at the same address until the frame is reset.
    template <typename T>
    static RenderFrameResult GrowMetadata(HRenderFrameStorage frame, T*& entries, uint32_t& capacity, const char* budget)
    {
        const uint32_t max_count = UINT32_MAX / sizeof(T);
        if (!frame->m_AllowGrowth || capacity == max_count)
        {
            return FailCapacity(frame, budget, (uint64_t)capacity + 1, capacity);
        }

        uint32_t next = capacity ? capacity * 2 : 16;
        if (next > max_count)
        {
            next = max_count;
        }

        T* grown = (T*)realloc(entries, next * sizeof(T));
        if (!grown)
        {
            dmLogError("Unable to grow render frame %s to %u.", budget, next);
            return FailCapture(frame, RENDER_FRAME_OUT_OF_MEMORY);
        }

        entries = grown;
        capacity = next;
        ++frame->m_View.m_Usage.m_DynamicAllocationCount;
        return RENDER_FRAME_OK;
    }

    static RenderFrameResult CheckTableAllocation(HRenderFrameStorage frame, uint32_t count, uint32_t stride,
                                                  uint32_t alignment, uint32_t* table_index, void** data)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }
        if (!count || !stride || !alignment || alignment > 16 || (alignment & (alignment - 1)) || !table_index || !data)
        {
            return FailCapture(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }

        if (frame->m_View.m_Usage.m_TableCount == frame->m_Limits.m_MaxTables)
        {
            return GrowMetadata(frame, frame->m_Tables, frame->m_Limits.m_MaxTables, "table count");
        }

        return RENDER_FRAME_OK;
    }

    static void AppendTable(HRenderFrameStorage frame, uint32_t type, uint32_t count, uint32_t stride,
                            void* payload, uint32_t* table_index, void** data)
    {
        RenderFrameUsage& usage = frame->m_View.m_Usage;
        RenderFrameTable& table = frame->m_Tables[usage.m_TableCount];
        table.m_Data = payload;
        table.m_Type = type;
        table.m_Count = count;
        table.m_Stride = stride;
        *table_index = usage.m_TableCount++;
        *data = payload;
    }

    RenderFrameResult AllocateRenderFrameTable(HRenderFrameStorage frame, uint32_t type, uint32_t count,
                                               uint32_t stride, uint32_t alignment, uint32_t* table_index, void** data)
    {
        RenderFrameResult result = CheckTableAllocation(frame, count, stride, alignment, table_index, data);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        RenderFrameUsage& usage = frame->m_View.m_Usage;
        const uint64_t bytes = (uint64_t)count * stride;
        const uint64_t offset = DM_ALIGN64(usage.m_PayloadBytes, alignment);
        if (offset + bytes > frame->m_Limits.m_PayloadBytes)
        {
            if (frame->m_AllowGrowth)
            {
                return AllocateRenderFrameDynamicTable(frame, type, count, stride, alignment, table_index, data);
            }

            return FailCapacity(frame, "fixed payload bytes", offset + bytes, frame->m_Limits.m_PayloadBytes);
        }

        AppendTable(frame, type, count, stride, frame->m_Payload + offset, table_index, data);
        usage.m_PayloadBytes = (uint32_t)(offset + bytes);
        return RENDER_FRAME_OK;
    }

    // Return the first power of two greater than x, or zero on uint32_t overflow.
    static inline uint32_t NextPowerOfTwo(uint32_t x)
    {
        x |= x >> 1;
        x |= x >> 2;
        x |= x >> 4;
        x |= x >> 8;
        x |= x >> 16;
        return x + 1;
    }

    RenderFrameResult AllocateRenderFrameDynamicTable(HRenderFrameStorage frame, uint32_t type, uint32_t count,
                                                      uint32_t stride, uint32_t alignment, uint32_t* table_index, void** data)
    {
        RenderFrameResult result = CheckTableAllocation(frame, count, stride, alignment, table_index, data);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        const uint64_t bytes = (uint64_t)count * stride;
        if (bytes > UINT32_MAX)
        {
            return FailCapacity(frame, "dynamic table bytes", bytes, UINT32_MAX);
        }

        RenderFrameDynamicBlock* block = frame->m_CurrentDynamicBlock;
        RenderFrameDynamicBlock* previous = 0;
        uint64_t offset = 0;
        while (block)
        {
            offset = DM_ALIGN64(block->m_Used, alignment);
            if (offset + bytes <= block->m_Capacity)
            {
                break;
            }
            previous = block;
            block = block->m_Next;
        }

        RenderFrameUsage& usage = frame->m_View.m_Usage;
        if (!block)
        {
            // Size classes avoid retaining a new near-identical block whenever a
            // snapshot grows slightly between frames. Old table pointers stay valid.
            uint32_t capacity = NextPowerOfTwo((uint32_t)bytes - 1);
            if (capacity < 64u * 1024u)
            {
                capacity = 64u * 1024u;
            }
            // A valid uint32_t request above 2 GiB overflows power-of-two rounding.
            if (capacity < bytes)
            {
                capacity = UINT32_MAX;
            }

            if (usage.m_DynamicPayloadCapacity > UINT64_MAX - capacity)
            {
                dmLogError("Render frame dynamic payload capacity overflow (retained %llu bytes, requested %u bytes).",
                           (unsigned long long)usage.m_DynamicPayloadCapacity, capacity);
                return FailCapture(frame, RENDER_FRAME_CAPACITY_EXCEEDED);
            }

            block = (RenderFrameDynamicBlock*)malloc(sizeof(RenderFrameDynamicBlock));
            if (!block)
            {
                dmLogError("Unable to allocate render frame dynamic block descriptor.");
                return FailCapture(frame, RENDER_FRAME_OUT_OF_MEMORY);
            }
            block->m_Payload = 0;

            // Reused blocks can contain mixed payload types with alignments up to 16 bytes.
            dmMemory::Result allocation_result = dmMemory::AlignedMalloc((void**)&block->m_Payload, 16, capacity);
            if (allocation_result != dmMemory::RESULT_OK || !block->m_Payload)
            {
                dmMemory::AlignedFree(block->m_Payload);
                free(block);
                dmLogError("Unable to allocate render frame dynamic payload block (%u bytes).", capacity);
                return FailCapture(frame, RENDER_FRAME_OUT_OF_MEMORY);
            }

            block->m_Next = 0;
            block->m_Capacity = capacity;
            block->m_Used = 0;

            if (previous)
            {
                previous->m_Next = block;
            }
            else
            {
                frame->m_DynamicBlocks = block;
            }

            usage.m_DynamicPayloadCapacity += capacity;
            ++usage.m_DynamicAllocationCount;
            offset = 0;
        }

        // Advance through existing blocks monotonically; reset restores every cursor.
        // Identical captures reuse the same allocations and addresses without growth.
        frame->m_CurrentDynamicBlock = block;
        const uint32_t used = (uint32_t)(offset + bytes);
        usage.m_DynamicPayloadBytes += used - block->m_Used;
        block->m_Used = used;
        AppendTable(frame, type, count, stride, block->m_Payload + offset, table_index, data);
        return RENDER_FRAME_OK;
    }

    RenderFrameResult AppendRenderFrameDynamicBytes(HRenderFrameStorage frame, uint32_t type, uint32_t bytes, uint32_t* table_index, void** data)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        if (!bytes || !table_index || !data)
        {
            return FailCapture(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }

        // Fixed tables can be interleaved with these ranges. Only extend a table
        // that still ends at the dynamic cursor, without padding or relocation.
        RenderFrameUsage& usage = frame->m_View.m_Usage;
        RenderFrameDynamicBlock* block = frame->m_CurrentDynamicBlock;
        if (block && *table_index < usage.m_TableCount && !(block->m_Used & 15) && bytes <= block->m_Capacity - block->m_Used)
        {
            RenderFrameTable& table = frame->m_Tables[*table_index];
            uint8_t* next = block->m_Payload + block->m_Used;
            if (table.m_Type == type && table.m_Stride == 1 && (const uint8_t*)table.m_Data + table.m_Count == next)
            {
                *data = next;
                table.m_Count += bytes;
                block->m_Used += bytes;
                usage.m_DynamicPayloadBytes += bytes;
                return RENDER_FRAME_OK;
            }
        }

        return AllocateRenderFrameDynamicTable(frame, type, bytes, 1, 16, table_index, data);
    }

    RenderFrameResult CopyRenderFrameTable(HRenderFrameStorage frame, uint32_t type, uint32_t count,
                                           uint32_t stride, uint32_t alignment, const void* data, uint32_t* table_index, void** copied_data)
    {
        if (!data)
        {
            return FailRenderFrame(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }

        void* destination;
        RenderFrameResult result = AllocateRenderFrameTable(frame, type, count, stride, alignment, table_index, &destination);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        // Allocation validated the product against the uint32_t payload capacity.
        const uint32_t bytes = count * stride;
        CopyRenderFrameData(frame, destination, data, bytes);
        if (copied_data)
        {
            *copied_data = destination;
        }
        return RENDER_FRAME_OK;
    }

    RenderFrameResult CopyRenderFrameData(HRenderFrameStorage frame, void* destination, const void* source, uint32_t bytes)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }
        if (bytes)
        {
            memcpy(destination, source, bytes);
        }

        frame->m_View.m_Usage.m_CopiedBytes += bytes;
        return RENDER_FRAME_OK;
    }

    RenderFrameResult TrimRenderFrameTable(HRenderFrameStorage frame, uint32_t table_index, uint32_t count)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        if (table_index >= frame->m_View.m_Usage.m_TableCount || count > frame->m_Tables[table_index].m_Count)
        {
            return FailCapture(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }
        frame->m_Tables[table_index].m_Count = count;
        return RENDER_FRAME_OK;
    }

    RenderFrameResult AddRenderFrameReference(HRenderFrameStorage frame, void* resource, FRenderFrameRelease release, void* context)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }
        else if (!resource || !release)
        {
            return FailCapture(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }

        RenderFrameUsage& usage = frame->m_View.m_Usage;
        if (usage.m_ReferenceCount == frame->m_Limits.m_MaxReferences)
        {
            result = GrowMetadata(frame, frame->m_References, frame->m_Limits.m_MaxReferences, "reference count");
            if (result != RENDER_FRAME_OK)
            {
                return result;
            }
        }

        RenderFrameReference& reference = frame->m_References[usage.m_ReferenceCount++];
        reference.m_Resource = resource;
        reference.m_Release = release;
        reference.m_Context = context;
        return RENDER_FRAME_OK;
    }

    RenderFrameResult SealRenderFrame(HRenderFrameStorage frame)
    {
        RenderFrameResult result = CheckCapture(frame);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        frame->m_View.m_Tables = frame->m_Tables;
        frame->m_State = RENDER_FRAME_STORAGE_SEALED;
        return RENDER_FRAME_OK;
    }

    const RenderFrameView* GetRenderFrameView(HRenderFrameStorage frame)
    {
        return frame->m_State == RENDER_FRAME_STORAGE_SEALED ? &frame->m_View : 0;
    }

    const void* GetRenderFrameTableData(const RenderFrameView& frame, uint32_t table_index)
    {
        assert(table_index < frame.m_Usage.m_TableCount);
        return frame.m_Tables[table_index].m_Data;
    }

    RenderFrameUsage GetRenderFrameUsage(HRenderFrameStorage frame)
    {
        return frame->m_View.m_Usage;
    }

    void ResetRenderFrame(HRenderFrameStorage frame)
    {
        assert(frame->m_State != RENDER_FRAME_STORAGE_RESETTING);
        frame->m_State = RENDER_FRAME_STORAGE_RESETTING;
        while (frame->m_View.m_Usage.m_ReferenceCount)
        {
            const RenderFrameReference& reference = frame->m_References[--frame->m_View.m_Usage.m_ReferenceCount];
            reference.m_Release(reference.m_Context, reference.m_Resource);
        }
        for (RenderFrameDynamicBlock* block = frame->m_DynamicBlocks; block; block = block->m_Next)
        {
            block->m_Used = 0;
        }
        frame->m_CurrentDynamicBlock = frame->m_DynamicBlocks;
        const uint64_t dynamic_capacity = frame->m_View.m_Usage.m_DynamicPayloadCapacity;
        memset(&frame->m_View.m_Usage, 0, sizeof(frame->m_View.m_Usage));
        frame->m_View.m_Usage.m_DynamicPayloadCapacity = dynamic_capacity;
        frame->m_View.m_FrameId = 0;
        frame->m_Error = RENDER_FRAME_OK;
        frame->m_State = RENDER_FRAME_STORAGE_FREE;
    }

    void DeleteRenderFrame(HRenderFrameStorage frame)
    {
        if (!frame)
        {
            return;
        }
        ResetRenderFrame(frame);
        while (frame->m_DynamicBlocks)
        {
            RenderFrameDynamicBlock* block = frame->m_DynamicBlocks;
            frame->m_DynamicBlocks = block->m_Next;
            dmMemory::AlignedFree(block->m_Payload);
            free(block);
        }
        dmMemory::AlignedFree(frame->m_Payload);
        free(frame->m_Tables);
        free(frame->m_References);
        free(frame);
    }
}
