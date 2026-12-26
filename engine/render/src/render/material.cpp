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

#include <algorithm>
#include <new>
#include <string.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/hashtable.h>
#include <dlib/log.h>
#include <dmsdk/dlib/math.h> // min
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/graphics/graphics.h>
#include "render.h"
#include "render_private.h"

namespace dmRender
{
    using namespace dmVMath;

    static inline dmGraphics::VertexAttribute::VectorType GetAttributeVectorType(dmGraphics::Type from_type)
    {
        switch(from_type)
        {
            case dmGraphics::TYPE_FLOAT:
            case dmGraphics::TYPE_BYTE:
            case dmGraphics::TYPE_UNSIGNED_BYTE:
            case dmGraphics::TYPE_SHORT:
            case dmGraphics::TYPE_UNSIGNED_SHORT:
            case dmGraphics::TYPE_INT:
            case dmGraphics::TYPE_UNSIGNED_INT: return dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR;
            case dmGraphics::TYPE_FLOAT_VEC2:   return dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2;
            case dmGraphics::TYPE_FLOAT_VEC3:   return dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3;
            case dmGraphics::TYPE_FLOAT_VEC4:   return dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
            case dmGraphics::TYPE_FLOAT_MAT2:   return dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2;
            case dmGraphics::TYPE_FLOAT_MAT3:   return dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3;
            case dmGraphics::TYPE_FLOAT_MAT4:   return dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
            default: assert(0 && "Type not supported");
        }

        return (dmGraphics::VertexAttribute::VectorType) -1;
    }

    static void SetVertexAttributeInfoDefaultSettings(dmGraphics::VertexAttributeInfo* info, dmhash_t name_hash, dmGraphics::Type graphics_type, uint32_t element_count, bool instancing_supported)
    {
        info->m_NameHash        = name_hash;
        info->m_DataType        = dmGraphics::VertexAttribute::TYPE_FLOAT;
        info->m_VectorType      = GetAttributeVectorType(graphics_type);
        info->m_ElementCount    = element_count;
        info->m_Normalize       = false;
        info->m_StepFunction    = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
        info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_WORLD;
        info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE;
        info->m_ValuePtr        = 0;
        info->m_ValueVectorType = info->m_VectorType;

        if (name_hash == VERTEX_STREAM_POSITION)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_DEFAULT;
        }
        else if (name_hash == VERTEX_STREAM_TEXCOORD0 || name_hash == VERTEX_STREAM_TEXCOORD1)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_LOCAL;
        }
        else if (name_hash == VERTEX_STREAM_COLOR)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_LOCAL;
        }
        else if (name_hash == VERTEX_STREAM_PAGE_INDEX)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_PAGE_INDEX;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_LOCAL;
        }
        else if (name_hash == VERTEX_STREAM_NORMAL)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_DEFAULT;
        }
        else if (name_hash == VERTEX_STREAM_TANGENT)
        {
            info->m_SemanticType    = dmGraphics::VertexAttribute::SEMANTIC_TYPE_TANGENT;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_DEFAULT;
        }
        else if (name_hash == VERTEX_STREAM_BONE_WEIGHTS)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_WEIGHTS;
        }
        else if (name_hash == VERTEX_STREAM_BONE_INDICES)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_INDICES;
        }
        // Instancing attributes
        else if (name_hash == VERTEX_STREAM_WORLD_MATRIX)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
            if (instancing_supported)
            {
                info->m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            }
        }
        else if (name_hash == VERTEX_STREAM_NORMAL_MATRIX)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX;
            if (instancing_supported)
            {
                info->m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            }
        }
        else if (name_hash == VERTEX_STREAM_ANIMATION_DATA)
        {
            // Internal attribute used for instancing, does not have a semantic type.
            if (instancing_supported)
            {
                info->m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            }
        }
        else if (name_hash == VERTEX_STREAM_TEXTURE_TRANSFORM_2D)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXTURE_TRANSFORM_2D;
            info->m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_LOCAL;
        }
        else if (name_hash == VERTEX_STREAM_MORPH_TARGET_WEIGHTS)
        {
            info->m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_MORPH_TARGET_WEIGHTS;
            if (instancing_supported)
            {
                info->m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            }
        }
    }

    static void CreateVertexDeclarations(dmGraphics::HContext graphics_context, Material* m)
    {
        // Material storage can be reconstructed in place or reused by the allocator.
        // Allocate versions outside that storage, including for worker-created materials.
        m->m_VertexLayoutVersion = (uint32_t)dmAtomicIncrement32(&m->m_RenderContext->m_NextVertexLayoutVersion);
        if (m->m_VertexDeclarationShared != 0)
        {
            dmGraphics::DeleteVertexDeclaration(m->m_VertexDeclarationShared);
            m->m_VertexDeclarationShared = 0;
        }
        if (m->m_VertexDeclarationPerVertex != 0)
        {
            dmGraphics::DeleteVertexDeclaration(m->m_VertexDeclarationPerVertex);
            m->m_VertexDeclarationPerVertex = 0;
        }
        if (m->m_VertexDeclarationPerInstance != 0)
        {
            dmGraphics::DeleteVertexDeclaration(m->m_VertexDeclarationPerInstance);
            m->m_VertexDeclarationPerInstance = 0;
        }

        uint32_t num_material_attributes = m->m_MaterialAttributes.Size();
        bool use_secondary_vertex_declarations = false;
        bool has_skin_attributes = false;
        bool has_morph_target_weights_attribute = false;

        // 1. Find out if we need to use secondary vertex and instance declarations
        for (int i = 0; i < num_material_attributes; ++i)
        {
            const dmGraphics::VertexAttributeInfo& graphics_attribute = m->m_VertexAttributeInfos[i];
            use_secondary_vertex_declarations |= graphics_attribute.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            has_skin_attributes               |= graphics_attribute.m_NameHash == VERTEX_STREAM_BONE_WEIGHTS || graphics_attribute.m_NameHash == VERTEX_STREAM_BONE_INDICES;
            has_morph_target_weights_attribute |= graphics_attribute.m_NameHash == VERTEX_STREAM_MORPH_TARGET_WEIGHTS &&
                                                  graphics_attribute.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
        }

        dmGraphics::HVertexStreamDeclaration sd_shared   = dmGraphics::NewVertexStreamDeclaration(graphics_context);
        dmGraphics::HVertexStreamDeclaration sd_vertex   = 0;
        dmGraphics::HVertexStreamDeclaration sd_instance = 0;

        if (use_secondary_vertex_declarations)
        {
            sd_vertex = dmGraphics::NewVertexStreamDeclaration(graphics_context, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
            sd_instance = dmGraphics::NewVertexStreamDeclaration(graphics_context, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        }

        m->m_VertexAttributeInfoMetadata = {};

        // 2. Construct all vertex declarations
        for (int i = 0; i < num_material_attributes; ++i)
        {
            const dmGraphics::VertexAttributeInfo& graphics_attribute = m->m_VertexAttributeInfos[i];

            dmGraphics::VertexAttributeInfoMetadataMember(m->m_VertexAttributeInfoMetadata, graphics_attribute.m_SemanticType, graphics_attribute.m_CoordinateSpace, graphics_attribute.m_StepFunction);

            #define ADD_VERTEX_STREAM(sd, graphics_attribute) \
                dmGraphics::AddVertexStream(sd, \
                    graphics_attribute.m_NameHash, \
                    graphics_attribute.m_ElementCount, \
                    dmGraphics::GetGraphicsType(graphics_attribute.m_DataType), \
                    graphics_attribute.m_Normalize);

            ADD_VERTEX_STREAM(sd_shared, graphics_attribute);
            if (use_secondary_vertex_declarations)
            {
                ADD_VERTEX_STREAM(graphics_attribute.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE ?
                        sd_instance : sd_vertex, graphics_attribute);
            }

            #undef ADD_VERTEX_STREAM
        }

        m->m_VertexDeclarationShared = dmGraphics::NewVertexDeclaration(graphics_context, sd_shared);
        m->m_HasSkinnedAttributes    = has_skin_attributes;
        m->m_HasMorphTargetWeightsAttribute = has_morph_target_weights_attribute;
        dmGraphics::DeleteVertexStreamDeclaration(sd_shared);

        if (use_secondary_vertex_declarations)
        {
            m->m_VertexDeclarationPerVertex = dmGraphics::NewVertexDeclaration(graphics_context, sd_vertex);
            dmGraphics::DeleteVertexStreamDeclaration(sd_vertex);
            m->m_VertexDeclarationPerInstance = dmGraphics::NewVertexDeclaration(graphics_context, sd_instance);
            dmGraphics::DeleteVertexStreamDeclaration(sd_instance);
        }
    }

    static void SetVertexAttributeInfoFromDDF(dmGraphics::VertexAttributeInfo& info, Material* m, const dmGraphics::VertexAttribute& ddf_attribute, const MaterialAttribute& material_attribute)
    {
        info.m_NameHash         = ddf_attribute.m_NameHash;
        info.m_SemanticType     = ddf_attribute.m_SemanticType;
        info.m_DataType         = ddf_attribute.m_DataType;
        info.m_CoordinateSpace  = ddf_attribute.m_CoordinateSpace;
        info.m_VectorType       = ddf_attribute.m_VectorType;
        info.m_Normalize        = ddf_attribute.m_Normalize;
        info.m_StepFunction     = m->m_InstancingSupported ? ddf_attribute.m_StepFunction : dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
        info.m_ValueVectorType  = ddf_attribute.m_VectorType;
        info.m_ElementCount     = dmGraphics::VectorTypeToElementCount(ddf_attribute.m_VectorType);
        info.m_ValuePtr         = &m->m_MaterialAttributeValues[material_attribute.m_ValueIndex];
    }

    static void UpdateVertexAttributeValuePointers(Material* m)
    {
        for (uint32_t i = 0; i < m->m_VertexAttributeInfos.Size(); ++i)
        {
            m->m_VertexAttributeInfos[i].m_ValuePtr = &m->m_MaterialAttributeValues[m->m_MaterialAttributes[i].m_ValueIndex];
        }
    }

    static void CreateAttributes(dmGraphics::HContext graphics_context, Material* m)
    {
        uint32_t num_program_attributes  = dmGraphics::GetAttributeCount(m->m_Program);
        uint32_t num_attribute_byte_size = 0;

        m->m_MaterialAttributes.SetCapacity(num_program_attributes);
        m->m_MaterialAttributes.SetSize(num_program_attributes);
        if (num_program_attributes)
            memset(m->m_MaterialAttributes.Begin(), 0, sizeof(MaterialAttribute) * num_program_attributes);
        m->m_VertexAttributeInfos.SetCapacity(num_program_attributes);
        m->m_VertexAttributeInfos.SetSize(num_program_attributes);

        bool instancing_supported = m->m_InstancingSupported;

        for (int i = 0; i < num_program_attributes; ++i)
        {
            dmhash_t name_hash     = 0;
            dmGraphics::Type type  = (dmGraphics::Type) -1;
            uint32_t num_values    = 0;
            uint32_t element_count = 0;
            int32_t location       = -1;

            dmGraphics::GetAttribute(m->m_Program, i, &name_hash, &type, &element_count, &num_values, &location);

            MaterialAttribute& material_attribute = m->m_MaterialAttributes[i];
            material_attribute.m_Location         = location;
            material_attribute.m_ValueIndex       = num_attribute_byte_size;
            material_attribute.m_ValueCount       = num_values;

            SetVertexAttributeInfoDefaultSettings(&m->m_VertexAttributeInfos[i], name_hash, type, element_count, instancing_supported);

            dmGraphics::Type base_type = dmGraphics::GetGraphicsType(m->m_VertexAttributeInfos[i].m_DataType);
            num_attribute_byte_size += dmGraphics::GetTypeSize(base_type) * element_count;
        }

        m->m_MaterialAttributeValues.SetCapacity(num_attribute_byte_size);
        m->m_MaterialAttributeValues.SetSize(num_attribute_byte_size);
        if (num_attribute_byte_size)
            memset(m->m_MaterialAttributeValues.Begin(), 0, num_attribute_byte_size);

        // Set value pointers now that the buffer is allocated
        UpdateVertexAttributeValuePointers(m);
    }

    void CreateConstants(dmGraphics::HContext graphics_context, HMaterial material)
    {
        uint32_t total_constants_count = dmGraphics::GetUniformCount(material->m_Program);

        uint32_t constants_count = 0;
        uint32_t samplers_count   = 0;
        GetProgramUniformCount(material->m_Program, total_constants_count, &constants_count, &samplers_count);

        if ((constants_count + samplers_count) > 0)
        {
            material->m_NameHashToLocation.SetCapacity((constants_count + samplers_count), (constants_count + samplers_count) * 2);
            material->m_Constants.SetCapacity(constants_count);
        }

        if (samplers_count > 0)
        {
            material->m_Samplers.SetCapacity(samplers_count);
            for (uint32_t i = 0; i < samplers_count; ++i)
            {
                material->m_Samplers.Push(Sampler());
            }
        }

        SetProgramConstantValues(graphics_context, material->m_Program, total_constants_count, material->m_NameHashToLocation, material->m_Constants, material->m_Samplers);

        material->m_HasSkinnedMatrixCache = material->m_NameHashToLocation.Get(SAMPLER_POSE_MATRIX_CACHE) != 0x0;
        material->m_HasMorphTargetsSampler = material->m_NameHashToLocation.Get(SAMPLER_MORPH_TARGETS) != 0x0;
        material->m_UniformLocationProgramVersion = dmGraphics::GetProgramVersion(material->m_Program);
    }

    // Also gives the program's LightBuffer binding the layout of the engine light buffer
    static void SetupMaterialLightBuffer(HMaterial material)
    {
        bool has_light_buffer;
        uint16_t light_buffer_set      = 0;
        uint16_t light_buffer_binding  = 0;
        uint16_t light_buffer_capacity = 0;
        GetProgramLightBufferBinding(material->m_RenderContext, material->m_Program, &has_light_buffer, &light_buffer_set, &light_buffer_binding, &light_buffer_capacity);
        material->m_HasLightBuffer      = has_light_buffer;
        material->m_LightBufferSet      = light_buffer_set;
        material->m_LightBufferBinding  = light_buffer_binding;
        material->m_LightBufferCapacity = light_buffer_capacity;
    }

    // A reloaded program (hot reload, or a restored graphics context) can place its uniforms at new locations,
    // and builds its uniform buffer layouts again from the shader reflection
    static void UpdateMaterialUniformLocations(HMaterial material)
    {
        uint64_t version = dmGraphics::GetProgramVersion(material->m_Program);
        if (material->m_UniformLocationProgramVersion == version)
        {
            return;
        }
        UpdateProgramUniformLocations(material->m_Program, material->m_NameHashToLocation, material->m_Constants, material->m_Samplers);
        material->m_HasSkinnedMatrixCache = material->m_NameHashToLocation.Get(SAMPLER_POSE_MATRIX_CACHE) != 0x0;
        material->m_HasMorphTargetsSampler = material->m_NameHashToLocation.Get(SAMPLER_MORPH_TARGETS) != 0x0;
        SetupMaterialLightBuffer(material);
        material->m_UniformLocationProgramVersion = version;
    }

    static const dmGraphics::VertexAttributeInfo* GetInstanceWorldAttribute(HMaterial material)
    {
        const dmArray<dmGraphics::VertexAttributeInfo>& attributes = material->m_VertexAttributeInfos;
        for (uint32_t i = 0; i < attributes.Size(); ++i)
        {
            const dmGraphics::VertexAttributeInfo& attribute = attributes[i];
            if (attribute.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE &&
                attribute.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX)
            {
                return &attribute;
            }
        }

        return 0;
    }

    static void LoadMaterialVisibleInstanceProgram(HMaterial material)
    {
        if (!IsGpuIndirectSupported(material->m_RenderContext))
        {
            return;
        }

        const dmGraphics::VertexAttributeInfo* attribute = GetInstanceWorldAttribute(material);
        if (attribute)
        {
            dmGraphics::LoadVisibleInstanceProgram(GetGraphicsContext(material->m_RenderContext), material->m_Program, attribute->m_NameHash);
        }
    }

    dmGraphics::HProgram GetMaterialVisibleInstanceProgram(HMaterial material)
    {
        if (!IsGpuIndirectSupported(material->m_RenderContext))
        {
            return 0;
        }

        const dmGraphics::VertexAttributeInfo* attribute = GetInstanceWorldAttribute(material);
        return attribute ? dmGraphics::GetVisibleInstanceProgram(material->m_Program, attribute->m_NameHash) : 0;
    }

    static void InitializeMaterial(Material* m, HRenderContext render_context, dmGraphics::HProgram program)
    {
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
        m->m_RenderContext                = render_context;
        m->m_Program                      = program;
        m->m_VertexDeclarationShared      = 0;
        m->m_VertexDeclarationPerVertex   = 0;
        m->m_VertexDeclarationPerInstance = 0;
        m->m_InstancingSupported          = dmGraphics::IsContextFeatureSupported(graphics_context, dmGraphics::CONTEXT_FEATURE_INSTANCING);

        CreateAttributes(graphics_context, m);
        CreateVertexDeclarations(graphics_context, m);
        CreateConstants(graphics_context, m);
        LoadMaterialVisibleInstanceProgram(m);
        SetupMaterialLightBuffer(m);
    }

    HMaterial NewMaterial(HRenderContext render_context, dmGraphics::HProgram program)
    {
        if (!program)
        {
            return 0;
        }

        Material* material = new Material;
        InitializeMaterial(material, render_context, program);
        return material;
    }

    static void DestroyMaterialData(HMaterial material)
    {
        dmGraphics::DeleteVertexDeclaration(material->m_VertexDeclarationShared);

        dmGraphics::DeleteVertexDeclaration(material->m_VertexDeclarationPerVertex);

        if (material->m_VertexDeclarationPerInstance)
            dmGraphics::DeleteVertexDeclaration(material->m_VertexDeclarationPerInstance);

        for (uint32_t i = 0; i < material->m_Constants.Size(); ++i)
        {
            dmRender::DeleteConstant(material->m_Constants[i].m_Constant);
        }
    }

    bool ReloadMaterial(HMaterial material, dmGraphics::HProgram program)
    {
        if (!program)
        {
            return false;
        }

        HRenderContext context = material->m_RenderContext;
        DestroyMaterialData(material);
        // Reconstruct in the same storage so recorded commands and components keep
        // a valid material handle. Placement new requires the <new> header.
        material->~Material();
        new (material) Material;
        InitializeMaterial(material, context, program);
        return true;
    }

    void DeleteMaterial(HRenderContext render_context, HMaterial material)
    {
        DestroyMaterialData(material);
        delete material;
    }

    static void CacheUniformBufferMembers(HMaterial material, dmhash_t block_name_hash, const dmGraphics::UniformBufferBindingInfo& binding,
                                          uint32_t type_index, dmArray<char>& name, uint32_t prefix_length)
    {
        const dmGraphics::ShaderResourceTypeInfo& type = binding.m_Types[type_index];
        for (uint32_t i = 0; i < type.m_MemberCount; ++i)
        {
            const dmGraphics::ShaderResourceMember& member = type.m_Members[i];
            uint32_t member_length = (uint32_t) strlen(member.m_Name);
            uint32_t length = prefix_length + (prefix_length ? 1 : 0) + member_length;
            name.EnsureSize(length + 1);
            // Build the name used by named constants, e.g. "material.pbr.color".
            // Keep the parent prefix and reuse the rest of the buffer for each member.
            uint32_t offset = prefix_length;
            if (offset)
            {
                name[offset++] = '.';
            }
            memcpy(name.Begin() + offset, member.m_Name, member_length + 1);
            if (member.m_Type.m_UseTypeIndex)
            {
                // Structs contain more members; only their leaf fields are constants.
                CacheUniformBufferMembers(material, block_name_hash, binding, member.m_Type.m_TypeIndex, name, length);
            }
            else
            {
                if (material->m_ConstantUniformBuffers.Full())
                {
                    uint32_t capacity = material->m_ConstantUniformBuffers.Capacity() + 16;
                    material->m_ConstantUniformBuffers.SetCapacity(capacity, capacity * 2);
                }
                // Remember which uniform block supplies this constant. At draw time,
                // this lookup lets us skip named writes to explicitly bound buffers
                // without walking the shader's nested structs again.
                material->m_ConstantUniformBuffers.Put(dmHashString64(name.Begin()), block_name_hash);
            }
        }
    }

    static const MaterialUniformBufferBinding* GetMaterialUniformBufferBinding(HMaterial material, dmhash_t name_hash)
    {
        uint64_t version = dmGraphics::GetProgramVersion(material->m_Program);
        if (material->m_UniformBufferProgramVersion != version)
        {
            material->m_UniformBufferBindings.Clear();
            material->m_ConstantUniformBuffers.Clear();
            material->m_UniformBufferProgramVersion = version;
        }
        MaterialUniformBufferBinding* cached = material->m_UniformBufferBindings.Get(name_hash);
        if (cached)
        {
            return cached;
        }

        MaterialUniformBufferBinding entry = {};
        dmGraphics::UniformBufferBindingInfo binding;
        if (dmGraphics::GetUniformBufferBinding(material->m_Program, name_hash, &binding))
        {
            entry.m_Layout = binding.m_Layout;
            entry.m_Size = binding.m_Size;
            entry.m_Set = binding.m_Set;
            entry.m_Binding = binding.m_Binding;
            entry.m_Valid = true;
            dmArray<char> name;
            uint32_t prefix_length = binding.m_InstanceName ? (uint32_t) strlen(binding.m_InstanceName) : 0;
            if (prefix_length)
            {
                name.SetCapacity(prefix_length + 1);
                name.SetSize(prefix_length + 1);
                memcpy(name.Begin(), binding.m_InstanceName, prefix_length + 1);
            }
            CacheUniformBufferMembers(material, name_hash, binding, binding.m_RootTypeIndex, name, prefix_length);
        }
        if (material->m_UniformBufferBindings.Full())
        {
            uint32_t capacity = material->m_UniformBufferBindings.Capacity() + 4;
            material->m_UniformBufferBindings.SetCapacity(capacity, capacity * 2);
        }
        material->m_UniformBufferBindings.Put(name_hash, entry);
        return material->m_UniformBufferBindings.Get(name_hash);
    }

    bool ValidateRenderObjectUniformBuffers(HMaterial material, const RenderObject* render_object)
    {
        for (uint32_t i = 0; i < RenderObject::MAX_UNIFORM_BUFFER_COUNT; ++i)
        {
            if (!render_object->m_UniformBuffers[i])
            {
                continue;
            }
            if (!dmGraphics::IsContextFeatureSupported(GetGraphicsContext(material->m_RenderContext), dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER))
            {
                dmLogError("Explicit uniform buffers are unsupported by the graphics context; skipping draw.");
                return false;
            }
            const UniformBufferBinding& buffer = *render_object->m_UniformBuffers[i];
            const MaterialUniformBufferBinding* binding = GetMaterialUniformBufferBinding(material, buffer.m_NameHash);
            if (!buffer.m_Buffer || !binding->m_Valid ||
                !dmGraphics::IsUniformBufferLayoutCompatible(buffer.m_Layout, buffer.m_Size, binding->m_Layout, binding->m_Size))
            {
                dmLogError("Uniform buffer '%s' is incompatible with the draw material; skipping draw.", dmHashReverseSafe64(buffer.m_NameHash));
                return false;
            }
        }
        return true;
    }

    bool IsRenderObjectUniformBufferConstant(HMaterial material, const RenderObject* render_object, dmhash_t name_hash)
    {
        if (!render_object)
        {
            return false;
        }
        const dmhash_t* block_name_hash = material->m_ConstantUniformBuffers.Get(name_hash);
        if (!block_name_hash)
        {
            return false;
        }
        for (uint32_t i = 0; i < RenderObject::MAX_UNIFORM_BUFFER_COUNT; ++i)
        {
            if (render_object->m_UniformBuffers[i] && render_object->m_UniformBuffers[i]->m_NameHash == *block_name_hash)
            {
                return true;
            }
        }
        return false;
    }

    void EnableRenderObjectUniformBuffers(HRenderContext render_context, HMaterial material, const RenderObject* render_object)
    {
        for (uint32_t i = 0; i < RenderObject::MAX_UNIFORM_BUFFER_COUNT; ++i)
        {
            if (!render_object->m_UniformBuffers[i])
            {
                continue;
            }
            const UniformBufferBinding& buffer = *render_object->m_UniformBuffers[i];
            const MaterialUniformBufferBinding* binding = material->m_UniformBufferBindings.Get(buffer.m_NameHash);
            dmGraphics::EnableUniformBuffer(render_context->m_GraphicsContext, buffer.m_Buffer, binding->m_Set, binding->m_Binding);
        }
    }

    void DisableRenderObjectUniformBuffers(HRenderContext render_context, const RenderObject* render_object)
    {
        for (uint32_t i = 0; i < RenderObject::MAX_UNIFORM_BUFFER_COUNT; ++i)
        {
            if (render_object->m_UniformBuffers[i])
            {
                dmGraphics::DisableUniformBuffer(render_context->m_GraphicsContext, render_object->m_UniformBuffers[i]->m_Buffer);
            }
        }
    }

    void ApplyMaterialConstants(dmRender::HRenderContext render_context, HMaterial material, const RenderObject* render_object)
    {
        UpdateMaterialUniformLocations(material);

        dmGraphics::HContext graphics_context    = dmRender::GetGraphicsContext(render_context);
        const dmArray<RenderConstant>& constants = material->m_Constants;

        uint32_t n = constants.Size();
        for (uint32_t i = 0; i < n; ++i)
        {
            const RenderConstant& material_constant      = constants[i];
            const HConstant constant                     = material_constant.m_Constant;
            if (IsRenderObjectUniformBufferConstant(material, render_object, GetConstantName(constant)))
            {
                continue;
            }
            dmGraphics::HUniformLocation location        = GetConstantLocation(constant);
            if (location == dmGraphics::INVALID_UNIFORM_LOCATION)
            {
                continue;
            }
            dmRenderDDF::MaterialDesc::ConstantType type = GetConstantType(constant);
            SetProgramConstant(render_context, graphics_context, render_object->m_WorldTransform, render_object->m_TextureTransform, type, location, constant);
        }
    }

    dmhash_t GetMaterialSamplerNameHash(HMaterial material, uint32_t unit)
    {
        if (unit < material->m_Samplers.Size())
        {
            return material->m_Samplers[unit].m_NameHash;
        }
        return 0;
    }

    uint32_t GetMaterialSamplerUnit(HMaterial material, dmhash_t name_hash)
    {
        return GetProgramSamplerUnit(material->m_Samplers, name_hash);
    }

    HSampler GetMaterialSampler(HMaterial material, uint32_t unit)
    {
        if (unit < material->m_Samplers.Size())
        {
            return &material->m_Samplers[unit];
        }
        return 0;
    }

    bool GetMaterialConstantNameHash(HMaterial material, uint32_t index, dmhash_t* out_name_hash)
    {
        if (index < material->m_Constants.Size())
        {
             *out_name_hash = GetConstantName(material->m_Constants[index].m_Constant);
            return true;
        }
        return false;
    }

    uint32_t GetMaterialVertexLayoutVersion(HMaterial material)
    {
        return material->m_VertexLayoutVersion;
    }

    dmGraphics::HProgram GetMaterialProgram(HMaterial material)
    {
        return material->m_Program;
    }

    void GetMaterialProgramAttributeMetadata(HMaterial material, dmGraphics::VertexAttributeInfoMetadata* metadata)
    {
        *metadata = material->m_VertexAttributeInfoMetadata;
    }

    uint8_t GetMaterialAttributeIndex(HMaterial material, dmhash_t name_hash)
    {
        dmArray<dmGraphics::VertexAttributeInfo>& infos = material->m_VertexAttributeInfos;
        for (int i = 0; i < infos.Size(); ++i)
        {
            if (infos[i].m_NameHash == name_hash)
            {
                return i;
            }
        }
        return INVALID_MATERIAL_ATTRIBUTE_INDEX;
    }

    uint32_t GetMaterialConstantCount(HMaterial material)
    {
        return material->m_Constants.Size();
    }

    // Resolve instance layouts once per batch, including tightly packed mat3
    // normals. Other attributes continue through the generic attribute writer.
    bool GetMaterialInstanceTransformLayout(HMaterial material, InstanceTransformLayout* layout, int32_t* animation_offset)
    {
        layout->m_WorldOffset = -1;
        layout->m_NormalOffset = -1;
        layout->m_NormalDimension = 0;
        layout->m_Stride = 0;
        *animation_offset = -1;
        for (uint32_t i = 0; i < material->m_VertexAttributeInfos.Size(); ++i)
        {
            const dmGraphics::VertexAttributeInfo& info = material->m_VertexAttributeInfos[i];
            if (info.m_StepFunction != dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE)
            {
                continue;
            }

            if (info.m_DataType != dmGraphics::VertexAttribute::TYPE_FLOAT)
            {
                return false;
            }

            if (info.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX &&
                info.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4 && layout->m_WorldOffset < 0)
            {
                layout->m_WorldOffset = layout->m_Stride;
            }
            else if (info.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX &&
                     (info.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3 ||
                      info.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4) &&
                     layout->m_NormalOffset < 0)
            {
                layout->m_NormalOffset = layout->m_Stride;
                layout->m_NormalDimension = info.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3 ? 3 : 4;
            }
            else if (info.m_NameHash == VERTEX_STREAM_ANIMATION_DATA &&
                     info.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4 && *animation_offset < 0)
            {
                *animation_offset = layout->m_Stride;
            }
            else
            {
                return false;
            }

            layout->m_Stride += dmGraphics::VectorTypeToElementCount(info.m_VectorType) * sizeof(float);
        }

        return layout->m_Stride != 0;
    }

    static bool GetMaterialHasWorldConstants(HMaterial material)
    {
        for (uint32_t i = 0; i < material->m_Constants.Size(); ++i)
        {
            switch (GetConstantType(material->m_Constants[i].m_Constant))
            {
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_NORMAL:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD_INVERSE:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW_INVERSE:
                case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE:
                {
                    return true;
                }
                default:
                {
                    break;
                }
            }
        }

        return false;
    }

    bool CanUseGpuInstanceMaterial(HMaterial material)
    {
        if (material->m_VertexSpace != dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL || !material->m_VertexDeclarationPerInstance)
        {
            return false;
        }

        // Per-draw world constants use the first visible model. GPU compaction
        // selects that model only after the render object has been built.
        InstanceTransformLayout layout;
        int32_t animation_offset;
        return GetMaterialInstanceTransformLayout(material, &layout, &animation_offset) &&
               animation_offset < 0 && !GetMaterialHasWorldConstants(material);
    }

    void SetMaterialProgramConstantType(HMaterial material, dmhash_t name_hash, dmRenderDDF::MaterialDesc::ConstantType type)
    {
        SetProgramConstantType(material->m_Constants, name_hash, type);
    }

    bool GetMaterialProgramConstant(HMaterial material, dmhash_t name_hash, HConstant& out_value)
    {
        return GetProgramConstant(material->m_Constants, name_hash, out_value);
    }

    bool GetMaterialProgramConstantInfo(HMaterial material, dmhash_t name_hash, dmhash_t* out_constant_id, dmhash_t* out_element_ids[4], uint32_t* out_element_index, uint16_t* out_array_size)
    {
        if (name_hash == 0)
            return false;

        dmArray<RenderConstant>& constants = material->m_Constants;
        uint32_t n = constants.Size();
        *out_element_index = ~0u;
        for (uint32_t i = 0; i < n; ++i)
        {
            RenderConstant& c = constants[i];
            dmhash_t constant_name_hash = GetConstantName(c.m_Constant);

            uint32_t num_values;
            dmVMath::Vector4* values = GetConstantValues(c.m_Constant, &num_values);
            (void)values;

            if (constant_name_hash == name_hash)
            {
                *out_element_ids = c.m_ElementIdsName;
                *out_constant_id = constant_name_hash;
                *out_array_size  = num_values;
                return true;
            }

            for (uint32_t elem_i = 0; elem_i < 4; ++elem_i)
            {
                if (c.m_ElementIdsName[elem_i] == name_hash)
                {
                    *out_constant_id   = constant_name_hash;
                    *out_element_index = elem_i;
                    *out_array_size    = num_values;
                    return true;
                }
            }
        }
        return false;
    }

    bool GetMaterialProgramAttributeInfo(HMaterial material, dmhash_t name_hash, MaterialProgramAttributeInfo& info)
    {
        dmArray<dmGraphics::VertexAttributeInfo>& infos = material->m_VertexAttributeInfos;
        for (int i = 0; i < infos.Size(); ++i)
        {
            MaterialAttribute& material_attribute = material->m_MaterialAttributes[i];

            bool found = false;
            uint32_t element_index = 0;

            if (infos[i].m_NameHash == name_hash)
            {
                found = true;
            }
            else
            {
                for (uint32_t elem_i = 0; elem_i < 4; ++elem_i)
                {
                    if (material_attribute.m_ElementIds[elem_i] == name_hash)
                    {
                        element_index = elem_i;
                        found         = true;
                        break;
                    }
                }
            }

            if (found)
            {
                info.m_AttributeNameHash = infos[i].m_NameHash;
                info.m_Attribute         = &infos[i];
                info.m_ValuePtr          = infos[i].m_ValuePtr;
                info.m_ElementIndex      = element_index;
                memcpy(info.m_ElementIds, material_attribute.m_ElementIds, sizeof(material_attribute.m_ElementIds));
                return true;
            }
        }

        return false;
    }

    void GetMaterialProgramAttributes(HMaterial material, const dmGraphics::VertexAttributeInfo** attributes, uint32_t* attribute_count)
    {
        *attributes      = material->m_VertexAttributeInfos.Begin();
        *attribute_count = material->m_VertexAttributeInfos.Size();
    }

    void GetMaterialProgramAttributeValues(HMaterial material, uint32_t index, const uint8_t** value_ptr, uint32_t* value_byte_size)
    {
        assert(index < material->m_MaterialAttributes.Size());
        dmGraphics::GetAttributeValues(material->m_VertexAttributeInfos[index], value_ptr, value_byte_size);
    }

    void SetMaterialProgramAttributes(HMaterial material, const dmGraphics::VertexAttribute* attributes, uint32_t attributes_count)
    {
        // Don't need to do all this work if we don't have any custom attributes coming in
        if (attributes == 0 || attributes_count == 0)
        {
            return;
        }

        bool update_attributes = false;
        dmArray<dmGraphics::VertexAttributeInfo> previous_infos;
        previous_infos.SetCapacity(material->m_VertexAttributeInfos.Size());
        previous_infos.PushArray(material->m_VertexAttributeInfos.Begin(), material->m_VertexAttributeInfos.Size());

        for (int i = 0; i < attributes_count; ++i)
        {
            const dmGraphics::VertexAttribute& graphics_attribute_in = attributes[i];
            uint8_t index = GetMaterialAttributeIndex(material, graphics_attribute_in.m_NameHash);
            if (index == INVALID_MATERIAL_ATTRIBUTE_INDEX)
            {
                continue;
            }

            dmGraphics::VertexAttributeInfo& info = material->m_VertexAttributeInfos[index];
            info.m_DataType         = graphics_attribute_in.m_DataType;
            info.m_Normalize        = graphics_attribute_in.m_Normalize;
            info.m_ElementCount     = dmGraphics::VectorTypeToElementCount(graphics_attribute_in.m_VectorType);
            info.m_VectorType       = graphics_attribute_in.m_VectorType;
            info.m_SemanticType     = graphics_attribute_in.m_SemanticType;
            info.m_CoordinateSpace  = graphics_attribute_in.m_CoordinateSpace;
            info.m_StepFunction     = material->m_InstancingSupported ? graphics_attribute_in.m_StepFunction : dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
            info.m_ValueVectorType  = graphics_attribute_in.m_VectorType;

            update_attributes = true;
        }

        // If the incoming attributes don't match any of the attributes from the shader, we don't need to do anything more
        if (!update_attributes)
        {
            return;
        }

        // Need to readjust value indices since the layout could have changed
        uint32_t value_byte_size = 0;
        for (int i = 0; i < material->m_VertexAttributeInfos.Size(); ++i)
        {
            dmRender::MaterialAttribute& material_attribute = material->m_MaterialAttributes[i];
            material_attribute.m_ValueIndex                 = value_byte_size;

            dmGraphics::Type graphics_type = dmGraphics::GetGraphicsType(material->m_VertexAttributeInfos[i].m_DataType);
            value_byte_size += dmGraphics::GetTypeSize(graphics_type) * material->m_VertexAttributeInfos[i].m_ElementCount;
        }

        // Relocate each old value to its new offset before applying overrides.
        // A partial update may grow or shrink an attribute before its neighbors.
        dmArray<uint8_t> values;
        values.EnsureSize(value_byte_size);
        memset(values.Begin(), 0, value_byte_size);
        for (uint32_t i = 0; i < previous_infos.Size(); ++i)
        {
            const dmGraphics::VertexAttributeInfo& previous = previous_infos[i];
            const dmGraphics::VertexAttributeInfo& current = material->m_VertexAttributeInfos[i];
            uint32_t element_count = dmMath::Min(previous.m_ElementCount, current.m_ElementCount);
            uint32_t previous_width = dmGraphics::DataTypeToByteWidth(previous.m_DataType);
            uint8_t* destination = values.Begin() + material->m_MaterialAttributes[i].m_ValueIndex;
            if (previous.m_DataType == current.m_DataType)
            {
                memcpy(destination, previous.m_ValuePtr, element_count * previous_width);
            }
            else
            {
                for (uint32_t j = 0; j < element_count; ++j)
                {
                    float value = dmGraphics::VertexAttributeDataTypeToFloat(previous.m_DataType, previous.m_ValuePtr + j * previous_width);
                    destination = dmGraphics::WriteVertexAttributeFromFloat(destination, value, current.m_DataType);
                }
            }
        }
        material->m_MaterialAttributeValues.Swap(values);
        UpdateVertexAttributeValuePointers(material);

        const uint32_t name_buffer_size = 128;
        char name_buffer[name_buffer_size];

        // And one more pass to set the new values from the incoming vertex declaration
        for (int i = 0; i < attributes_count; ++i)
        {
            const dmGraphics::VertexAttribute& graphics_attribute_in = attributes[i];
            uint8_t index = GetMaterialAttributeIndex(material, graphics_attribute_in.m_NameHash);
            if (index == INVALID_MATERIAL_ATTRIBUTE_INDEX)
            {
                continue;
            }

            MaterialAttribute& material_attribute = material->m_MaterialAttributes[index];

            const uint8_t* bytes;
            uint32_t byte_size;
            dmGraphics::GetAttributeValues(graphics_attribute_in, &bytes, &byte_size);

            dmGraphics::Type graphics_type = dmGraphics::GetGraphicsType(graphics_attribute_in.m_DataType);
            uint32_t attribute_byte_size   = dmGraphics::GetTypeSize(graphics_type) * dmGraphics::VectorTypeToElementCount(graphics_attribute_in.m_VectorType) * material_attribute.m_ValueCount;
            attribute_byte_size            = dmMath::Min(attribute_byte_size, byte_size);
            if (attribute_byte_size)
                memcpy(&material->m_MaterialAttributeValues[material_attribute.m_ValueIndex], bytes, attribute_byte_size);

            if (graphics_attribute_in.m_Name != 0x0)
            {
                FillElementIds(graphics_attribute_in.m_Name, name_buffer, name_buffer_size, material_attribute.m_ElementIds);
            }

            SetVertexAttributeInfoFromDDF(material->m_VertexAttributeInfos[index], material, graphics_attribute_in, material_attribute);
        }

        CreateVertexDeclarations(GetGraphicsContext(material->m_RenderContext), material);
        // Prepare eligible culling shaders while loading material resources,
        // before model instances start allocating their component data.
        LoadMaterialVisibleInstanceProgram(material);
    }

    void GetMaterialProgramVertexAttributeInfos(HMaterial material, const dmGraphics::VertexAttributeInfo** attribute_infos, uint32_t* num_attribute_infos)
    {
        *attribute_infos = material->m_VertexAttributeInfos.Begin();
        *num_attribute_infos = material->m_VertexAttributeInfos.Size();
    }

    void SetMaterialProgramConstant(HMaterial material, dmhash_t name_hash, Vector4* values, uint32_t count)
    {
        SetProgramRenderConstant(material->m_Constants, name_hash, values, count);
    }

    bool GetMaterialHasSkinnedAttributes(HMaterial material)
    {
        return material->m_HasSkinnedAttributes;
    }

    bool GetMaterialHasSkinnedMatrixCache(HMaterial material)
    {
        return material->m_HasSkinnedMatrixCache;
    }

    bool GetMaterialHasMorphTargetsSampler(HMaterial material)
    {
        return material->m_HasMorphTargetsSampler;
    }

    bool GetMaterialHasMorphTargetWeightsAttribute(HMaterial material)
    {
        return material->m_HasMorphTargetWeightsAttribute;
    }

    dmGraphics::HUniformLocation GetMaterialConstantLocation(HMaterial material, dmhash_t name_hash)
    {
        dmGraphics::HUniformLocation* location = material->m_NameHashToLocation.Get(name_hash);
        if (location)
        {
            return *location;
        }
        else
        {
            return dmGraphics::INVALID_UNIFORM_LOCATION;
        }
    }

    bool SetMaterialSampler(HMaterial material, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy)
    {
        return SetMaterialSampler(material, name_hash, unit, u_wrap, v_wrap, u_wrap, min_filter, mag_filter, max_anisotropy);
    }

    bool SetMaterialSampler(HMaterial material, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureWrap w_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy)
    {
        return SetProgramSampler(material->m_Samplers, material->m_NameHashToLocation, name_hash, unit, u_wrap, v_wrap, w_wrap, min_filter, mag_filter, max_anisotropy);
    }

    dmGraphics::HVertexDeclaration GetVertexDeclaration(HMaterial material)
    {
        return material->m_VertexDeclarationShared;
    }

    dmGraphics::HVertexDeclaration GetVertexDeclaration(HMaterial material, dmGraphics::VertexStepFunction step_function)
    {
        if (step_function == dmGraphics::VERTEX_STEP_FUNCTION_VERTEX)
        {
            if (material->m_InstancingSupported && material->m_VertexDeclarationPerVertex != 0)
            {
                return material->m_VertexDeclarationPerVertex;
            }
            return material->m_VertexDeclarationShared;
        }
        else if (step_function == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE)
        {
            return material->m_VertexDeclarationPerInstance;
        }
        // We might add another step function at some point (like every x vertex, which OpenGL has support for)
        assert(0 && "Step function not supported");
        return 0;
    }

    HRenderContext GetMaterialRenderContext(HMaterial material)
    {
        return material->m_RenderContext;
    }

    void SetMaterialVertexSpace(HMaterial material, dmRenderDDF::MaterialDesc::VertexSpace vertex_space)
    {
        material->m_VertexSpace = vertex_space;
    }

    dmRenderDDF::MaterialDesc::VertexSpace GetMaterialVertexSpace(HMaterial material)
    {
        return material->m_VertexSpace;
    }

    void SetMaterialPBRParameters(HMaterial material, const dmRenderDDF::MaterialDesc::PbrParameters* parameters)
    {
        material->m_PbrParameters = *parameters;
    }

    void GetMaterialPBRParameters(HMaterial material, dmRenderDDF::MaterialDesc::PbrParameters* parameters)
    {
        *parameters = material->m_PbrParameters;
    }

    uint32_t GetMaterialTagListKey(HMaterial material)
    {
        return material->m_TagListKey;
    }

    uint32_t RegisterMaterialTagList(HRenderContext context, uint32_t tag_count, const dmhash_t* tags)
    {
        uint32_t list_key = dmHashBuffer32(tags, sizeof(dmhash_t)*tag_count);
        MaterialTagList* value = context->m_MaterialTagLists.Get(list_key);
        if (value != 0)
            return list_key;

        assert(tag_count <= dmRender::MAX_MATERIAL_TAG_COUNT);
        MaterialTagList taglist;
        for (uint32_t i = 0; i < tag_count; ++i) {
            taglist.m_Tags[i] = tags[i];
        }
        taglist.m_Count = tag_count;

        if (context->m_MaterialTagLists.Full())
        {
            uint32_t capacity = context->m_MaterialTagLists.Capacity();
            capacity += 8;
            context->m_MaterialTagLists.SetCapacity(capacity * 2, capacity);
        }

        context->m_MaterialTagLists.Put(list_key, taglist);
        return list_key;
    }

    void GetMaterialTagList(HRenderContext context, uint32_t list_key, MaterialTagList* list)
    {
        MaterialTagList* value = context->m_MaterialTagLists.Get(list_key);
        if (!value) {
            dmLogError("Failed to get material tag list with hash 0x%08x", list_key)
            list->m_Count = 0;
            return;
        }
        *list = *value;
    }

    void SetMaterialTags(HMaterial material, uint32_t tag_count, const dmhash_t* tags)
    {
        material->m_TagListKey = RegisterMaterialTagList(material->m_RenderContext, tag_count, tags);
    }

    void ClearMaterialTags(HMaterial material)
    {
        material->m_TagListKey = 0;
    }

    bool MatchMaterialTags(uint32_t material_tag_count, const dmhash_t* material_tags, uint32_t tag_count, const dmhash_t* tags)
    {
        uint32_t last_hit = 0;
        for (uint32_t t = 0; t < tag_count; ++t)
        {
            // Both lists must be sorted in ascending order!
            bool hit = false;
            for (uint32_t mt = last_hit; mt < material_tag_count; ++mt)
            {
                if (tags[t] == material_tags[mt])
                {
                    hit = true;
                    last_hit = mt + 1; // since the list is sorted, we can start at this index next loop
                    break;
                }
            }
            if (!hit)
                return false;
        }
        return tag_count > 0; // don't render anything with no matches at all
    }

    bool GetCanBindTexture(dmGraphics::HContext context, dmGraphics::HTexture texture, HSampler sampler, uint32_t unit)
    {
        dmGraphics::TextureType texture_type = dmGraphics::GetTextureType(context, texture);
        Sampler* s = (Sampler*) sampler;

        if (s == 0x0)
        {
            dmLogError("Unable to bind texture with type %s to a null sampler (texture unit %d).",
                dmGraphics::GetTextureTypeLiteral(texture_type), unit);
            return false;
        }

        if (texture_type != s->m_Type)
        {
            dmLogError("Unable to bind texture with type %s to a sampler with type %s (texture unit %d).",
                dmGraphics::GetTextureTypeLiteral(texture_type),
                dmGraphics::GetTextureTypeLiteral(s->m_Type),
                unit);
            return false;
        }

        uint8_t num_sub_handles = dmGraphics::GetNumTextureHandles(context, texture);
        if (num_sub_handles > s->m_UnitValueCount)
        {
            dmLogError("Unable to bind array texture with %d handles to a sampler with %d bind slots",
                num_sub_handles, s->m_UnitValueCount);
            return false;
        }
        return true;
    }
}
