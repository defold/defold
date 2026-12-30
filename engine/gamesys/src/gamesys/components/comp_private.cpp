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

#include "comp_private.h"
#include "resources/res_textureset.h"
#include <new>
#include <dlib/log.h>
#include <dmsdk/dlib/vmath.h>
#include <render/render.h>
#include <dmsdk/resource/resource.h>

HComponentProperties GameSystemRegisterComponentProperties(uint32_t count, const ComponentPropertyDesc* descs)
{
    // Each vector has four additional names. For vector3, the last one is .xy.
    uint32_t element_count = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (descs[i].m_Count > 1)
        {
            element_count += 4;
        }
    }

    HComponentProperties properties = new (std::nothrow) ComponentProperties;
    if (!properties)
    {
        return 0;
    }

    // The table borrows pointers into m_Elements, so reserve all ids up front.
    uint32_t capacity = count + element_count;
    if (capacity)
    {
        properties->m_Table.SetCapacity(2 * capacity, capacity);
    }

    properties->m_Elements.SetCapacity(element_count);
    if (properties->m_Table.Capacity() != capacity || properties->m_Elements.Capacity() != element_count)
    {
        delete properties;
        return 0;
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        const ComponentPropertyDesc& desc = descs[i];
        const dmhash_t* elements = desc.m_Count == 1 ? 0 : properties->m_Elements.End();
        properties->m_Table.Put(dmHashString64(desc.m_Name), { elements, desc.m_Offset, desc.m_Flags, desc.m_Count });
        if (!elements)
        {
            continue;
        }

        static const char* const suffixes[] = { ".x", ".y", ".z", ".w" };
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(suffixes); ++j)
        {
            bool xy = j == 3 && desc.m_Count == 3;
            const char* suffix = xy ? ".xy" : suffixes[j];
            HashState64 state;
            dmHashInit64(&state, true);
            dmHashUpdateBuffer64(&state, desc.m_Name, strlen(desc.m_Name));
            dmHashUpdateBuffer64(&state, suffix, strlen(suffix));
            dmhash_t id = dmHashFinal64(&state);
            properties->m_Elements.Push(id);
            uint16_t offset = desc.m_Offset + (xy ? 0 : j * sizeof(float));
            uint8_t width = xy ? 2 : 1;
            properties->m_Table.Put(id, { xy ? elements : 0, offset, desc.m_Flags, width });
        }
    }

    return properties;
}

void GameSystemUnregisterComponentProperties(HComponentProperties properties)
{
    delete properties;
}

const ComponentProperty* GameSystemFindComponentProperty(HComponentProperties properties, dmhash_t id)
{
    return dmGameSystem::FindComponentProperty(properties, id);
}

namespace dmGameSystem
{

dmGameObject::PropertyResult GetComponentProperty(const void* component, const ComponentProperty* property, dmGameObject::PropertyDesc& out)
{
    // Object pools move components. Animations must resolve the property again on each write.
    const char* field = (const char*)component + property->m_Offset;
    out.m_ReadOnly = false;
    out.m_ValuePtr = 0;
    if (property->m_Count == 1)
    {
        float value;
        memcpy(&value, field, sizeof(value));
        out.m_Variant.m_Type = dmGameObject::PROPERTY_TYPE_NUMBER;
        out.m_Variant.m_Number = value;
    }
    else
    {
        bool vector4 = property->m_Count == 4;
        out.m_Variant.m_Type = vector4 ? dmGameObject::PROPERTY_TYPE_VECTOR4 : dmGameObject::PROPERTY_TYPE_VECTOR3;
        memcpy(out.m_Variant.m_V4, field, vector4 ? 4 * sizeof(float) : 3 * sizeof(float));
        memcpy(out.m_ElementIds, property->m_Elements, sizeof(dmhash_t) * property->m_Count);
        if (property->m_Count == 2)
        {
            out.m_ElementIds[2] = 1; // Preserve the existing .xy descriptor.
        }
    }

    return dmGameObject::PROPERTY_RESULT_OK;
}

dmGameObject::PropertyResult SetComponentProperty(void* component, const ComponentProperty* property, const dmGameObject::PropertyVar& value)
{
    char* field = (char*)component + property->m_Offset;
    uint32_t count = property->m_Count;
    if (value.m_Type == dmGameObject::PROPERTY_TYPE_NUMBER && count <= 2)
    {
        float number = value.m_Number;
        memcpy(field, &number, sizeof(number));
        if (count == 2)
        {
            memcpy(field + sizeof(float), &number, sizeof(number));
        }
    }
    else if (value.m_Type == dmGameObject::PROPERTY_TYPE_VECTOR3 && (count == 2 || count == 3))
    {
        memcpy(field, value.m_V4, count * sizeof(float));
    }
    else if (value.m_Type == dmGameObject::PROPERTY_TYPE_VECTOR4 && count == 4)
    {
        memcpy(field, value.m_V4, sizeof(value.m_V4));
    }
    else
    {
        return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;
    }

    return dmGameObject::PROPERTY_RESULT_OK;
}

dmGameObject::PropertyResult GetResourceProperty(dmResource::HFactory factory, void* resource, dmGameObject::PropertyDesc& out_value)
{
    dmhash_t path;
    dmResource::Result res = dmResource::GetPath(factory, resource, &path);
    if (res == dmResource::RESULT_OK)
    {
        out_value.m_Variant = path;
        return dmGameObject::PROPERTY_RESULT_OK;
    }
    return dmGameObject::PROPERTY_RESULT_RESOURCE_NOT_FOUND;
}

dmGameObject::PropertyResult SetResourceProperty(dmResource::HFactory factory, const dmGameObject::PropertyVar& value, dmhash_t* exts, uint32_t ext_count, void** out_resource)
{
    if (value.m_Type != dmGameObject::PROPERTY_TYPE_HASH) {
        return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;
    }
    HResourceDescriptor rd;
    dmResource::Result res = dmResource::GetDescriptorWithExt(factory, value.m_Hash, exts, ext_count, &rd);
    if (res == dmResource::RESULT_OK)
    {
        void* resource = dmResource::GetResource(rd);
        if (*out_resource != resource) {
            dmResource::IncRef(factory, rd);
            if (*out_resource) {
                dmResource::Release(factory, *out_resource);
            }
            *out_resource = resource;
        }
        return dmGameObject::PROPERTY_RESULT_OK;
    }
    switch (res)
    {
    case dmResource::RESULT_INVALID_FILE_EXTENSION:
        return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
    default:
        return dmGameObject::PROPERTY_RESULT_RESOURCE_NOT_FOUND;
    }
}

dmGameObject::PropertyResult SetResourceProperty(dmResource::HFactory factory, const dmGameObject::PropertyVar& value, dmhash_t ext, void** out_resource)
{
    return SetResourceProperty(factory, value, &ext, 1, out_resource);
}

// ********************************************************************************************************************************************

struct CompRenderConstants
{
    CompRenderConstants();
    dmArray<dmRender::HConstant>    m_RenderConstants;
    dmHashTable64<dmhash_t>         m_ConstantChecksums; // Maps name_hash to data hash
    dmRender::HNamedConstantBuffer  m_ConstantBuffer;
    bool                            m_Updated; // true if the hashes of the values has changed
};

CompRenderConstants::CompRenderConstants()
{
    // We need to make sure these arrays aren't reallocated, since we might hand pointers off to comp_anim.cpp
    m_RenderConstants.SetCapacity(4);
    m_ConstantChecksums.SetCapacity(5, 8);
    m_ConstantBuffer = dmRender::NewNamedConstantBuffer();
    m_Updated = false;
}

HComponentRenderConstants CreateRenderConstants()
{
    return new CompRenderConstants;
}

void DestroyRenderConstants(HComponentRenderConstants constants)
{
    uint32_t num_constants = constants->m_RenderConstants.Size();
    for (uint32_t i = 0; i < num_constants; ++i)
    {
        if (constants->m_RenderConstants[i])
        {
            dmRender::DeleteConstant(constants->m_RenderConstants[i]);
        }
    }

    dmRender::DeleteNamedConstantBuffer(constants->m_ConstantBuffer);
    delete constants;
}

uint32_t GetRenderConstantCount(HComponentRenderConstants constants)
{
    return constants->m_RenderConstants.Size();
}

dmRender::HConstant GetRenderConstant(HComponentRenderConstants constants, uint32_t index)
{
    return constants->m_RenderConstants[index];
}

static int FindRenderConstant(HComponentRenderConstants constants, dmhash_t name_hash)
{
    int count = (int)constants->m_RenderConstants.Size();
    for (int i = 0; i < count; ++i)
    {
        dmhash_t constant_name_hash = GetConstantName(constants->m_RenderConstants[i]);
        if (constant_name_hash == name_hash)
        {
            return i;
        }
    }
    return -1;
}

bool GetRenderConstant(HComponentRenderConstants constants, dmhash_t name_hash, dmRender::HConstant* out_constant)
{
    int index = FindRenderConstant(constants, name_hash);
    if (index < 0)
        return false;
    *out_constant = constants->m_RenderConstants[index];
    return true;
}

static inline dmhash_t HashConstant(dmhash_t name_hash, const dmVMath::Vector4* values, uint32_t num_values)
{
    HashState32 state;
    dmHashInit32(&state, false);
    dmHashUpdateBuffer32(&state, &name_hash, sizeof(name_hash));
    dmHashUpdateBuffer32(&state, values, sizeof(values[0]) * num_values);
    return dmHashFinal32(&state);
}

// TODO: Is a hash really necessary? Isn't enough to compare the bits before/after?
//       Previously we did "if (lengthSqr(value - prev_value) > 0)"
static void UpdateChecksums(HComponentRenderConstants constants, dmhash_t name_hash, dmVMath::Vector4* values, uint32_t num_values)
{
    // Update hash
    dmhash_t new_hash = HashConstant(name_hash, values, num_values);
    dmhash_t* old_hash = constants->m_ConstantChecksums.Get(name_hash);

    if (old_hash == 0 || *old_hash != new_hash)
    {
        constants->m_Updated = true;
    }

    if (constants->m_ConstantChecksums.Full())
    {
        uint32_t capacity = constants->m_ConstantChecksums.Capacity() + 8;
        constants->m_ConstantChecksums.SetCapacity(capacity, capacity*2);
    }

    constants->m_ConstantChecksums.Put(name_hash, new_hash);
}

static dmRender::HConstant FindOrCreateConstant(HComponentRenderConstants constants, dmhash_t name_hash, dmRender::HMaterial material)
{
    int index = FindRenderConstant(constants, name_hash);
    if (index >= 0)
    {
        return constants->m_RenderConstants[index];
    }
    // it didn't exist, so we'll add it
    dmRender::HConstant constant = dmRender::NewConstant(name_hash);
    if (constants->m_RenderConstants.Full())
    {
        constants->m_RenderConstants.OffsetCapacity(4);
    }
    constants->m_RenderConstants.Push(constant);

    dmRender::HConstant material_constant;
    if (!dmRender::GetMaterialProgramConstant(material, name_hash, material_constant))
    {
        return 0;
    }

    uint32_t num_values;
    dmVMath::Vector4* values = dmRender::GetConstantValues(material_constant, &num_values);
    dmRenderDDF::MaterialDesc::ConstantType constant_type = dmRender::GetConstantType(material_constant);

    if (values)
    {
        dmRender::SetConstantValues(constant, values, num_values);
        dmRender::SetConstantType(constant, constant_type);
    } else {
        if (constant_type == dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4)
        {
            dmVMath::Matrix4 zero(0.0f);
            dmRender::SetConstantValues(constant, (dmVMath::Vector4*) &zero, 4);
        }
        else
        {
            dmVMath::Vector4 zero(0,0,0,0);
            dmRender::SetConstantValues(constant, &zero, 1);
        }
    }

    return constant;
}

static dmRender::HConstant FindOrCreateConstant(HComponentRenderConstants constants, dmhash_t name_hash)
{
    int index = FindRenderConstant(constants, name_hash);
    if (index >= 0)
    {
        return constants->m_RenderConstants[index];
    }
    // it didn't exist, so we'll add it
    dmRender::HConstant constant = dmRender::NewConstant(name_hash);
    if (constants->m_RenderConstants.Full())
    {
        constants->m_RenderConstants.OffsetCapacity(4);
    }
    constants->m_RenderConstants.Push(constant);
    return constant;
}

void SetRenderConstant(HComponentRenderConstants constants, dmRender::HMaterial material, dmhash_t name_hash, int32_t value_index, uint32_t* element_index, const dmGameObject::PropertyVar& var)
{
    dmRender::HConstant constant = FindOrCreateConstant(constants, name_hash, material);

    uint32_t num_values = 0;
    dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &num_values);
    bool is_matrix4_type = dmRender::GetConstantType(constant) == dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4;

    if (is_matrix4_type)
    {
        value_index *= 4;
    }

    if (value_index >= num_values)
    {
        dmLogError("Tried to set index outside of bounds for property %s[%u]: %u", dmHashReverseSafe64(name_hash), num_values, value_index);
        return; // We should really handle
    }
    dmVMath::Vector4* v = &values[value_index];

    if (is_matrix4_type)
    {
        if (element_index != 0x0)
        {
            dmLogError("Setting a specific element in a matrix constant for the property %s[%u] is not supported.", dmHashReverseSafe64(name_hash), value_index);
            return;
        }
        memcpy(v, var.m_M4, sizeof(var.m_M4));
    }
    else
    {
        if (element_index == 0x0)
        {
            *v = dmVMath::Vector4(var.m_V4[0], var.m_V4[1], var.m_V4[2], var.m_V4[3]);
        }
        else
        {
            v->setElem(*element_index, (float)var.m_Number);
        }
    }

    UpdateChecksums(constants, name_hash, values, num_values);
}

void SetRenderConstant(HComponentRenderConstants constants, dmhash_t name_hash, dmVMath::Vector4* values, uint32_t num_values)
{
    dmRender::HConstant constant = FindOrCreateConstant(constants, name_hash);
    dmRender::SetConstantValues(constant, values, num_values);
    UpdateChecksums(constants, name_hash, values, num_values);
}

int ClearRenderConstant(HComponentRenderConstants constants, dmhash_t name_hash)
{
    int index = FindRenderConstant(constants, name_hash);
    if (index >= 0)
    {
        constants->m_RenderConstants.EraseSwap(index);
    }

    dmhash_t* checksum = constants->m_ConstantChecksums.Get(name_hash);
    if (checksum)
    {
        constants->m_ConstantChecksums.Erase(name_hash);
        constants->m_Updated |= checksum != 0; // did it exist?
    }
    return checksum != 0 ? 1 : 0;
}

void HashRenderConstants(HComponentRenderConstants constants, HashState32* state)
{
    // Padding in the SetConstant-struct forces us to hash the individual fields

    uint32_t size = constants->m_RenderConstants.Size();
    for (uint32_t i = 0; i < size; ++i)
    {
        dmRender::HConstant constant = constants->m_RenderConstants[i];
        uint32_t num_values;
        dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &num_values);
        dmhash_t name_hash = dmRender::GetConstantName(constant);
        dmHashUpdateBuffer32(state, &name_hash, sizeof(name_hash));
        dmHashUpdateBuffer32(state, values, sizeof(values[0]) * num_values);
    }

    constants->m_Updated = false;
}

int AreRenderConstantsUpdated(HComponentRenderConstants constants)
{
    return constants->m_Updated ? 1 : 0;
}

// TODO: Can this be improved? The "SetRenderConstant" call feels extremely expensive.
void CopyRenderConstants(HComponentRenderConstants dst, HComponentRenderConstants src)
{
    if (!src || !dst)
        return;

    uint32_t size_src = src->m_RenderConstants.Size();
    for (int i = 0; i < size_src; ++i)
    {
        dmRender::HConstant src_constant = src->m_RenderConstants[i];
        uint32_t src_num_values;
        dmVMath::Vector4* src_values = dmRender::GetConstantValues(src_constant, &src_num_values);
        dmhash_t src_name_hash = dmRender::GetConstantName(src_constant);
        SetRenderConstant(dst, src_name_hash, src_values, src_num_values);
    }

    dst->m_Updated = true;
}

void EnableRenderObjectConstants(dmRender::RenderObject* ro, HComponentRenderConstants constants)
{
    ro->m_ConstantBuffer = UpdateRenderConstantsNamedBuffer(constants);
}

dmRender::HNamedConstantBuffer UpdateRenderConstantsNamedBuffer(HComponentRenderConstants constants)
{
    dmRender::ClearNamedConstantBuffer(constants->m_ConstantBuffer);
    dmRender::SetNamedConstants(constants->m_ConstantBuffer, constants->m_RenderConstants.Begin(), constants->m_RenderConstants.Size());
    return constants->m_ConstantBuffer;
}

dmRender::HNamedConstantBuffer GetRenderConstantsNamedBuffer(HComponentRenderConstants constants)
{
    return constants->m_ConstantBuffer;
}


}
