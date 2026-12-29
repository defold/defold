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

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>

#include <dlib/align.h>
#include <dlib/memory.h>
#include <dlib/profile.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include "ddf.h"
#include "ddf_inputbuffer.h"
#include "ddf_load.h"
#include "ddf_save.h"
#include "ddf_util.h"
#include "config.h"

namespace dmDDF
{
    #define DDF_CHECK_RESULT(e) \
        if (e != RESULT_OK) \
            return e;

    Descriptor* g_FirstDescriptor = 0;
    dmHashTable64<const Descriptor*> g_Descriptors;

    void RegisterAllTypes()
    {
        const Descriptor* d = g_FirstDescriptor;
        g_Descriptors.Clear();
        while (d)
        {
            if (g_Descriptors.Full())
            {
                g_Descriptors.SetCapacity(587, g_Descriptors.Capacity() + 128);
            }

            dmhash_t name_hash = dmHashString64(d->m_Name);
            if (g_Descriptors.Get(name_hash) != 0)
            {
                // Logging is disabled. See case https://defold.fogbugz.com/default.asp?740
                //dmLogError("Name clash. Type %s already registered.", d->m_Name)
            }
            else
            {
                g_Descriptors.Put(name_hash, d);
            }

            d = (const Descriptor*) d->m_NextDescriptor;
        }
    }

    static void RegisterDescriptor(Descriptor* descriptor)
    {
        descriptor->m_NextDescriptor = g_FirstDescriptor;
        g_FirstDescriptor = descriptor;
    }

    InternalRegisterDescriptor::InternalRegisterDescriptor(Descriptor* descriptor)
    {
        RegisterDescriptor(descriptor);
    }

    InternalRegisterDescriptor::InternalRegisterDescriptor(Descriptor** descriptors, uint32_t count)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            RegisterDescriptor(descriptors[i]);
        }
    }


    const Descriptor* GetDescriptorFromHash(dmhash_t hash)
    {
        const Descriptor** d = g_Descriptors.Get(hash);
        if (d)
            return *d;
        else
            return 0;
    }

    const Descriptor* GetDescriptor(const char* name)
    {
        return GetDescriptorFromHash(dmHashString64(name));
    }

    static bool HasFixedLayout(const Descriptor* desc)
    {
        if (desc->m_ContainsDynamicFields)
            return false;

        for (uint32_t i = 0; i < desc->m_FieldCount; ++i)
        {
            const FieldDescriptor* field = &desc->m_Fields[i];
            if (field->m_Label == LABEL_REPEATED || field->m_Type == TYPE_STRING || field->m_Type == TYPE_BYTES)
                return false;
            if (field->m_Type == TYPE_MESSAGE && !HasFixedLayout(field->m_MessageDescriptor))
                return false;
        }
        return true;
    }

    static Result CalculateRepeated(LoadContext* load_context, InputBuffer* ib, const Descriptor* desc)
    {
        assert(desc);

        // Count each array before the dry run allocates its contiguous storage.
        uint32_t start = ib->Tell();
        uint32_t pending_field_number = 0;
        uint32_t pending_count = 0;
        while (!ib->Eof())
        {
            uint32_t tag;
            if (ib->ReadVarInt32(&tag))
            {
                uint32_t key = tag >> 3;
                uint32_t type = tag & 0x7;

                if (key == 0)
                    return RESULT_WIRE_FORMAT_ERROR;

                const FieldDescriptor* field = FindField(desc, key, 0);

                if (field == 0)
                {
                    Result e = SkipField(ib, type);
                    if (e != RESULT_OK)
                        return e;
                }
                else
                {
                    if (field->m_Label == LABEL_REPEATED)
                    {
                        // Encoders normally emit a repeated field as one contiguous run.
                        // Accumulate that run locally instead of hashing every element.
                        if (pending_field_number != field->m_Number)
                        {
                            if (pending_count != 0)
                                load_context->AddArrayCount(start, pending_field_number, pending_count);
                            pending_field_number = field->m_Number;
                            pending_count = 0;
                        }
                        ++pending_count;
                    }

                    if (field->m_Type != TYPE_MESSAGE)
                    {
                        Result e = SkipField(ib, type);
                        if (e != RESULT_OK)
                            return e;
                    }
                    else
                    {
                        assert(field->m_MessageDescriptor);
                        uint32_t length;
                        if (!ib->ReadVarInt32(&length))
                            return RESULT_WIRE_FORMAT_ERROR;

                        InputBuffer sub_ib;
                        if (!ib->SubBuffer(length, &sub_ib))
                        {
                            return RESULT_WIRE_FORMAT_ERROR;
                        }

                        Result e = CalculateRepeated(load_context, &sub_ib, field->m_MessageDescriptor);
                        if (e != RESULT_OK)
                        {
                            return e;
                        }
                    }
                }
            }
            else
            {
                return RESULT_WIRE_FORMAT_ERROR;
            }
        }

        if (pending_count != 0)
            load_context->AddArrayCount(start, pending_field_number, pending_count);

        return RESULT_OK;
    }

    Result LoadMessage(const void* buffer, uint32_t buffer_size, const Descriptor* desc, void** out_message)
    {
        return LoadMessage(buffer, buffer_size, desc, out_message, 0, 0);
    }

    Result LoadMessage(const void* buffer, uint32_t buffer_size, const Descriptor* desc, void** out_message, uint32_t options, uint32_t* size)
    {
        DM_PROFILE("DdfLoadMessage");
        assert(buffer);
        assert(desc);
        assert(out_message);

        *out_message = 0;
        if (size)
            *size = 0;

        if (desc->m_MajorVersion != DDF_MAJOR_VERSION)
            return RESULT_VERSION_MISMATCH;

        InputBuffer input_buffer((const char*) buffer, buffer_size);

        if (HasFixedLayout(desc))
        {
            uint32_t allocation_size = desc->m_Size > 0 ? desc->m_Size : 1;
            char* message_buffer = (char*)AlignedAlloc(16, allocation_size);
            if (!message_buffer)
            {
                return RESULT_INTERNAL_ERROR;
            }

            LoadContext load_context(message_buffer, allocation_size, false, options);
            Message message = load_context.AllocMessage(desc);
            Result e = DoLoadMessage(&load_context, &input_buffer, desc, &message);
            if (e != RESULT_OK)
            {
                AlignedFree(message_buffer);
                *out_message = 0;
                return e;
            }

            if (size)
                *size = desc->m_Size;
            *out_message = message_buffer;
            return RESULT_OK;
        }

        LoadContext load_context(0, 0, true, options);

        Result e = CalculateRepeated(&load_context, &input_buffer, desc);
        DDF_CHECK_RESULT(e);

        // Both passes allocate pointer-backed children in a separate region. Inline children
        // already have storage in their parent, and repeated elements share their array.
        Message dry_message = load_context.AllocMessage(desc);
        input_buffer.Seek(0);
        e = DoLoadMessage(&load_context, &input_buffer, desc, &dry_message);
        DDF_CHECK_RESULT(e);

        int aligned_base_memory = DM_ALIGN(load_context.GetMemoryUsage(), 16);
        int message_buffer_size = aligned_base_memory + load_context.GetDynamicTypeMemorySize();
        char* message_buffer = (char*)AlignedAlloc(16, message_buffer_size);
        if (!message_buffer)
        {
            return RESULT_INTERNAL_ERROR;
        }

        load_context.SetMemoryBuffer(message_buffer, message_buffer_size, false, aligned_base_memory);

        Message message = load_context.AllocMessage(desc);
        input_buffer.Seek(0);
        e = DoLoadMessage(&load_context, &input_buffer, desc, &message);

        if ( e == RESULT_OK )
        {
            if (size)
            {
                *size = message_buffer_size;
            }
            *out_message = (void*) message_buffer;
        }
        else
        {
            AlignedFree(message_buffer);
            *out_message = 0;
        }
        return e;
    }

    Result LoadMessageFromFile(const char* file_name, const Descriptor* desc, void** message)
    {
        FILE* f = fopen(file_name, "rb");
        if (f)
        {
            if (fseek(f, 0, SEEK_END) != 0)
            {
                fclose(f);
                return RESULT_IO_ERROR;
            }

            long size = ftell(f);

            if (fseek(f, 0, SEEK_SET) != 0)
            {
                fclose(f);
                return RESULT_IO_ERROR;
            }

            void* buffer = AlignedAlloc(16, size);
            if (!buffer)
            {
                fclose(f);
                return RESULT_INTERNAL_ERROR;
            }

            if ( fread(buffer, 1, size, f) != (size_t) size )
            {
                AlignedFree(buffer);
                fclose(f);
                return RESULT_IO_ERROR;
            }

            Result e = LoadMessage(buffer, (uint32_t) size, desc, message);
            fclose(f);
            AlignedFree(buffer);
            return e;
        }
        else
        {
            return RESULT_IO_ERROR;
        }
    }

    bool IsOneOfFieldSelected(const Descriptor* desc, const FieldDescriptor* field, const void* message)
    {
        assert(field->m_OneOfIndex > 0 && field->m_OneOfIndex <= desc->m_OneOfDataOffsetsCount);
        uint32_t offset = desc->m_OneOfDataOffsets[field->m_OneOfIndex - 1];
        return *(const uint32_t*)((const char*)message + offset) == field->m_Number;
    }

    Result ResolvePointers(const Descriptor* desc, void* message)
    {
        char* root = (char*)message;
        return DoResolvePointers(desc, root, root, desc->m_Size);
    }

    Result SaveMessage(const void* message, const Descriptor* desc, void* context, SaveFunction save_function)
    {
        return DoSaveMessage(message, desc, context, save_function);
    }

    static bool DDFFileSaveFunction(void* context, const void* buffer, uint32_t buffer_size)
    {
        size_t nwritten = fwrite(buffer, 1, buffer_size, (FILE*) context);
        return nwritten == buffer_size;
    }

    Result SaveMessageToFile(const void* message, const Descriptor* desc, const char* file_name)
    {
        FILE* file = fopen(file_name, "wb");
        if (!file)
            return RESULT_IO_ERROR;
        Result ret = SaveMessage(message, desc, file, &DDFFileSaveFunction);
        fclose(file);
        return ret;
    }

    Result SaveMessageSize(const void* message, const Descriptor* desc, uint32_t* size)
    {
        Result e = CalculateMessageSize(message, desc, size);
        if (e != RESULT_OK)
            *size = 0;
        return e;
    }

    static bool SaveArrayFunction(void* context, const void* buffer, uint32_t buffer_size)
    {
        dmArray<uint8_t>* array = (dmArray<uint8_t>*) context;
        if (array->Remaining() < buffer_size)
        {
            uint64_t required = (uint64_t) array->Size() + buffer_size;
            if (required > UINT32_MAX)
                return false;

            uint32_t capacity = array->Capacity();
            uint32_t new_capacity = capacity < 1024 ? 1024 : capacity + capacity / 2;
            if (new_capacity < required || new_capacity < capacity)
                new_capacity = (uint32_t) required;
            array->SetCapacity(new_capacity);
        }

        array->PushArray((uint8_t*) buffer, buffer_size);
        return true;
    }

    Result SaveMessageToArray(const void* message, const Descriptor* desc, dmArray<uint8_t>& array)
    {
        array.SetSize(0);
        Result ret = SaveMessage(message, desc, &array, &SaveArrayFunction);
        return ret;
    }

    Result CopyMessage(const void* message, const dmDDF::Descriptor* desc, void** out)
    {
        if (!message)
            return RESULT_INTERNAL_ERROR;

        dmArray<uint8_t> buffer;
        dmDDF::Result ddf_result = dmDDF::SaveMessageToArray(message, desc, buffer);
        if (dmDDF::RESULT_OK != ddf_result)
        {
            return ddf_result;
        }

        ddf_result = dmDDF::LoadMessage((void*)&buffer[0], buffer.Size(), desc, out);
        if (dmDDF::RESULT_OK != ddf_result)
        {
            return ddf_result;
        }

        return RESULT_OK;
    }

    int32_t GetEnumValue(const EnumDescriptor* desc, const char* name)
    {
        assert(desc);
        assert(name);

        uint32_t n = desc->m_EnumValueCount;
        for (uint32_t i = 0; i < n; ++i)
        {
            if (strcmp(name, desc->m_EnumValues[i].m_Name) == 0)
            {
                return desc->m_EnumValues[i].m_Value;
            }
        }

        assert(false);
        return INT32_MIN;
    }

    const char* GetEnumName(const EnumDescriptor* desc, int32_t value)
    {
        uint32_t n = desc->m_EnumValueCount;
        for (uint32_t i = 0; i < n; ++i)
        {
            if (desc->m_EnumValues[i].m_Value == value)
            {
                return desc->m_EnumValues[i].m_Name;
            }
        }

        return 0;
    }

    void FreeMessage(void* message)
    {
        assert(message);
        AlignedFree(message);
    }

    #undef DDF_CHECK_RESULT
}
