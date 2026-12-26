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

#include "test_gamesys_private.h"
#include "../resources/res_model_buffers.h"
#include "../resources/res_meshset.h"
#include "../resources/res_mesh.h"
#include <dmsdk/gamesys/resources/res_texture.h>
#include "../resources/res_rig_scene.h"
#include "../resources/res_skeleton.h"
#include <gamesys/model_ddf.h>

#if defined(DM_SANITIZE_ADDRESS) && !defined(_MSC_VER)
#include <sanitizer/allocator_interface.h>
#endif

using namespace dmVMath;

class MeshInstancingTest : public GamesysTest<const char*>
{
public:
    MeshInstancingTest() : m_MaterialCount(0)
    {
        SetContentFolder("mesh");
    }

    void TearDown() override
    {
        dmRender::TestSetMaterial(m_RenderContext, 0);
        for (uint32_t i = 0; i < m_MaterialCount; ++i)
        {
            dmRender::DeleteMaterial(m_RenderContext, m_Materials[i]);
            dmGraphics::DeleteProgram(m_GraphicsContext, m_Programs[i]);
        }
        GamesysTest<const char*>::TearDown();
    }

    dmRender::HMaterial CreateInstanceMaterial(bool extended = true, bool instancing_supported = true)
    {
        typedef dmGraphics::VertexAttribute Attribute;
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        shader.AddInput("instance_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        if (extended)
        {
            shader.AddInput("instance_normal", 5, dmGraphics::ShaderDesc::SHADER_TYPE_MAT3);
            shader.AddInput("instance_color", 8, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        }
        Matrix4 identity = Matrix4::identity();
        Matrix3 normal_identity = Matrix3::identity();
        Vector4 color(0.25f, 0.5f, 0.75f, 1.0f);
        const char* names[] = { "instance_world", "instance_normal", "instance_color" };
        const Attribute::SemanticType semantics[] = { Attribute::SEMANTIC_TYPE_WORLD_MATRIX, Attribute::SEMANTIC_TYPE_NORMAL_MATRIX, Attribute::SEMANTIC_TYPE_NONE };
        const Attribute::VectorType shapes[] = { Attribute::VECTOR_TYPE_MAT4, Attribute::VECTOR_TYPE_MAT3, Attribute::VECTOR_TYPE_VEC4 };
        const void* values[] = { &identity, &normal_identity, &color };
        Attribute attributes[3] = {};
        uint32_t count = extended ? 3 : 1;
        for (uint32_t i = 0; i < count; ++i)
        {
            attributes[i].m_NameHash = dmHashString64(names[i]);
            attributes[i].m_SemanticType = semantics[i];
            attributes[i].m_VectorType = shapes[i];
            attributes[i].m_DataType = Attribute::TYPE_FLOAT;
            attributes[i].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            attributes[i].m_Values.m_BinaryValues.m_Data = (uint8_t*)values[i];
            attributes[i].m_Values.m_BinaryValues.m_Count = dmGraphics::VectorTypeToElementCount(shapes[i]) * sizeof(float);
        }
        uint32_t features = dmGraphics::TestGetContextFeatures(m_GraphicsContext);
        if (!instancing_supported)
            dmGraphics::TestSetContextFeatures(m_GraphicsContext, features & ~(1u << dmGraphics::CONTEXT_FEATURE_INSTANCING));
        uint32_t index = m_MaterialCount++;
        assert(index < DM_ARRAY_SIZE(m_Materials));
        m_Programs[index] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        m_Materials[index] = dmRender::NewMaterial(m_RenderContext, m_Programs[index]);
        dmRender::SetMaterialVertexSpace(m_Materials[index], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRender::SetMaterialProgramAttributes(m_Materials[index], attributes, count);
        dmhash_t tag = dmHashString64("model");
        dmRender::SetMaterialTags(m_Materials[index], 1, &tag);
        dmGraphics::TestSetContextFeatures(m_GraphicsContext, features);
        return m_Materials[index];
    }

    void SpawnPair(dmGameObject::HInstance* instances, bool component_offset = true)
    {
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        instances[0] = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("/a"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4));
        instances[1] = Spawn(m_Factory, m_Collection, component_offset ? "/mesh/instancing_offset.goc" : "/mesh/profile_counts.goc", dmHashString64("/b"), 0, Point3(5, -2, 4), Quat::rotationX(0.7f), Vector3(3, 4, 2));
        ASSERT_NE((dmGameObject::HInstance)0, instances[0]);
        ASSERT_NE((dmGameObject::HInstance)0, instances[1]);
    }

    void Submit()
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::RenderListBegin(m_RenderContext);
        ASSERT_TRUE(dmGameObject::Render(m_Collection));
        dmRender::RenderListEnd(m_RenderContext);
    }

    void Draw(dmRender::HMaterial material, const dmRender::FrustumOptions* frustum = 0)
    {
        dmRender::TestSetMaterial(m_RenderContext, material);
        dmRender::ClearRenderObjects(m_RenderContext);
        dmGraphics::ResetDrawCount();
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, frustum, dmRender::SORT_FRONT_TO_BACK));
    }

    static int FindAttributeSlot(const dmRender::RenderObject& ro, const char* name)
    {
        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_VERTEX_BUFFER_COUNT; ++i)
        {
            if (ro.m_VertexDeclarations[i] && dmGraphics::GetVertexStreamOffset(ro.m_VertexDeclarations[i], dmHashString64(name)) != dmGraphics::INVALID_STREAM_OFFSET)
                return (int)i;
        }
        return -1;
    }

    static const uint8_t* GetAttributeData(const dmRender::RenderObject& ro, const char* name, uint32_t record)
    {
        int slot = FindAttributeSlot(ro, name);
        if (slot < 0 || !ro.m_VertexBuffers[slot])
            return 0;
        uint32_t offset = ro.m_VertexBufferOffsets[slot] + dmGraphics::GetVertexStreamOffset(ro.m_VertexDeclarations[slot], dmHashString64(name));
        offset += record * dmGraphics::GetVertexDeclarationStride(ro.m_VertexDeclarations[slot]);
        return (const uint8_t*)dmGraphics::TestGetVertexBufferData(ro.m_VertexBuffers[slot]) + offset;
    }

    static bool MatchesWorld(const dmRender::RenderObject& ro, uint32_t record, const Matrix4& world)
    {
        const uint8_t* data = GetAttributeData(ro, "instance_world", record);
        if (!data)
            return false;
        for (uint32_t i = 0; i < 16; ++i)
            if (dmMath::Abs(ReadUnalignedFloat(data + i * sizeof(float)) - ((const float*)&world)[i]) > EPSILON)
                return false;
        return true;
    }

    void CheckValues(const dmRender::RenderObject& ro, uint32_t record, const Matrix4& world, bool extended = true)
    {
        ASSERT_TRUE(MatchesWorld(ro, record, world));
        if (extended)
        {
            const uint8_t* data = GetAttributeData(ro, "instance_normal", record);
            ASSERT_NE((const uint8_t*)0, data);
            Matrix4 normal = dmRender::GetNormalMatrix(m_RenderContext, world);
            for (uint32_t column = 0; column < 3; ++column)
                for (uint32_t row = 0; row < 3; ++row)
                    ASSERT_NEAR(((const float*)&normal)[column * 4 + row], ReadUnalignedFloat(data + (column * 3 + row) * sizeof(float)), EPSILON);
            data = GetAttributeData(ro, "instance_color", record);
            ASSERT_NE((const uint8_t*)0, data);
            for (uint32_t i = 0; i < 4; ++i)
                ASSERT_NEAR(0.25f * (i + 1), ReadUnalignedFloat(data + i * sizeof(float)), EPSILON);
        }
    }

    void CheckPair(const dmRender::RenderObject& ro, dmGameObject::HInstance* instances, bool extended = true)
    {
        Matrix4 worlds[] = { dmGameObject::GetWorldMatrix(instances[0]), dmGameObject::GetWorldMatrix(instances[1]) * Matrix4::translation(Vector3(1, 2, 3)) };
        bool matched[2] = {};
        for (uint32_t record = 0; record < 2; ++record)
        {
            uint32_t index = MatchesWorld(ro, record, worlds[0]) ? 0 : 1;
            ASSERT_FALSE(matched[index]);
            matched[index] = true;
            CheckValues(ro, record, worlds[index], extended);
        }
        ASSERT_TRUE(matched[0]);
        ASSERT_TRUE(matched[1]);
    }

    dmGraphics::HProgram m_Programs[2];
    dmRender::HMaterial m_Materials[2];
    uint32_t m_MaterialCount;
};

// Shared mesh geometry must draw once while each instance receives its full component transform,
// view-dependent normal matrix and material defaults, including after a retained transform changes.
TEST_F(MeshInstancingTest, SharedGeometryAndInstanceAttributes)
{
    dmRender::HMaterial material = CreateInstanceMaterial();
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        dmGameObject::SetPosition(instances[0], Point3(-3.0f + frame, 2, 1));
        dmRender::SetViewMatrix(m_RenderContext, Matrix4::rotationY(0.4f + frame));
        Submit();
        Draw(material);
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(2u, ro.m_InstanceCount);
        ASSERT_EQ(3u, ro.m_VertexCount);
        int geometry_slot = FindAttributeSlot(ro, "position");
        ASSERT_GE(geometry_slot, 0);
        ASSERT_EQ(3u * 3u * sizeof(float), dmGraphics::GetVertexBufferSize(ro.m_VertexBuffers[geometry_slot]));
        CheckPair(ro, instances);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Instance counts must follow individual mesh culling and disable/enable events, including
// returning into an unchanged frustum, rather than including every retained component in a batch.
TEST_F(MeshInstancingTest, VisibilityAndEnablementControlInstanceCount)
{
    dmRender::HMaterial material = CreateInstanceMaterial(false);
    dmGameObject::HInstance instances[2];
    SpawnPair(instances, false);
    dmGameSystem::BufferResource* buffer;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.bufferc", (void**)&buffer));
    float bounds[] = { 0, 0, 0, 1, 1, 0 };
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::SetMetaData(buffer->m_Buffer, dmHashString64("AABB"), bounds, DM_ARRAY_SIZE(bounds), dmBuffer::VALUE_TYPE_FLOAT32));
    dmRender::FrustumOptions frustum;
    frustum.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    frustum.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t frame = 0; frame < 5; ++frame)
    {
        dmGameObject::SetPosition(instances[1], Point3(frame == 1 ? 10000 : 0, 0, 0));
        if (frame == 3 || frame == 4)
        {
            dmMessage::URL receiver;
            receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
            receiver.m_Path = dmHashString64("/b");
            receiver.m_Fragment = dmHashString64("mesh");
            const dmDDF::Descriptor* descriptor = frame == 3 ? dmGameObjectDDF::Disable::m_DDFDescriptor : dmGameObjectDDF::Enable::m_DDFDescriptor;
            ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, descriptor->m_NameHash, 0, (uintptr_t)descriptor, 0, 0, 0));
        }
        Submit();
        Draw(material, &frustum);
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(frame == 1 || frame == 3 ? 1u : 2u, ro.m_InstanceCount);
        bool found_first = false;
        for (uint32_t instance = 0; instance < ro.m_InstanceCount; ++instance)
            found_first |= MatchesWorld(ro, instance, dmGameObject::GetWorldMatrix(instances[0]));
        ASSERT_TRUE(found_first);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, buffer);
}

// Equal layouts with different geometry resources and different uniform overrides must split
// instance batches; restoring equal state must allow the retained items to batch together again.
TEST_F(MeshInstancingTest, GeometryAndUniformOverridesSplitBatches)
{
    dmRender::HMaterial material = CreateInstanceMaterial(false);
    dmGameObject::HInstance instances[2];
    SpawnPair(instances, false);
    dmGameSystem::BufferResource* other_buffer;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/instancing_other.bufferc", (void**)&other_buffer));
    dmGameObject::PropertyOptions options;
    for (uint32_t pass = 0; pass < 5; ++pass)
    {
        if (pass == 1 || pass == 2)
        {
            dmGameObject::PropertyVar vertices(dmHashString64(pass == 1 ? "/mesh/instancing_other.bufferc" : "/mesh/triangle.bufferc"));
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[1], dmHashString64("mesh"), dmHashString64("vertices"), options, vertices));
        }
        if (pass == 3 || pass == 4)
        {
            dmGameObject::PropertyVar tint(Vector4(0.25f, 0.5f, 0.75f, 1.0f));
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[pass - 3], dmHashString64("mesh"), dmHashString64("tint"), options, tint));
        }
        Submit();
        Draw(material);
        uint32_t expected_draws = pass == 1 || pass == 3 ? 2 : 1;
        ASSERT_EQ(expected_draws, dmGraphics::GetDrawCount());
        ASSERT_EQ(expected_draws, dmRender::TestGetRenderObjectCount(m_RenderContext));
        for (uint32_t i = 0; i < expected_draws; ++i)
            ASSERT_EQ(2u / expected_draws, dmRender::TestGetRenderObject(m_RenderContext, i)->m_InstanceCount);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, other_buffer);
}

// Without instancing support, the same material must draw each mesh and repeat generated
// attributes for every vertex instead of losing transforms when material steps become VERTEX.
TEST_F(MeshInstancingTest, UnsupportedInstancingRepeatsAttributes)
{
    dmRender::HMaterial material = CreateInstanceMaterial(true, false);
    ASSERT_EQ((dmGraphics::HVertexDeclaration)0, dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE));
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    dmRender::SetViewMatrix(m_RenderContext, Matrix4::rotationY(0.4f));
    Submit();
    Draw(material);
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetRenderObjectCount(m_RenderContext));
    Matrix4 worlds[] = { dmGameObject::GetWorldMatrix(instances[0]), dmGameObject::GetWorldMatrix(instances[1]) * Matrix4::translation(Vector3(1, 2, 3)) };
    bool matched[2] = {};
    for (uint32_t i = 0; i < 2; ++i)
    {
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, i);
        ASSERT_LE(ro.m_InstanceCount, 1u);
        ASSERT_EQ(3u, ro.m_VertexCount);
        int slot = FindAttributeSlot(ro, "instance_world");
        ASSERT_GE(slot, 0);
        ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, ro.m_VertexDeclarations[slot]->m_StepFunction);
        uint32_t index = MatchesWorld(ro, 0, worlds[0]) ? 0 : 1;
        ASSERT_FALSE(matched[index]);
        matched[index] = true;
        for (uint32_t vertex = 0; vertex < ro.m_VertexCount; ++vertex)
            CheckValues(ro, vertex, worlds[index]);
    }
    ASSERT_TRUE(matched[0]);
    ASSERT_TRUE(matched[1]);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Removing a colliding instance stream from the geometry declaration must preserve packed
// offsets, stride and source bytes; a content-version change must still refresh shared geometry.
TEST_F(MeshInstancingTest, PackedGeometryCollisionAndContentUpdate)
{
    dmRender::HMaterial material = CreateInstanceMaterial();
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    dmGameSystem::BufferResource* buffer;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/instancing_packed.bufferc", (void**)&buffer));
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar vertices(dmHashString64("/mesh/instancing_packed.bufferc"));
    for (uint32_t i = 0; i < 2; ++i)
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("mesh"), dmHashString64("vertices"), options, vertices));
    void* source;
    uint32_t source_size;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(buffer->m_Buffer, &source, &source_size));
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        if (frame == 1)
        {
            float changed_position = 7.0f;
            memcpy((uint8_t*)source + 16, &changed_position, sizeof(changed_position));
            ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::UpdateContentVersion(buffer->m_Buffer));
        }
        Submit();
        Draw(material);
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(2u, ro.m_InstanceCount);
        int geometry_slot = FindAttributeSlot(ro, "position");
        int instance_slot = FindAttributeSlot(ro, "instance_color");
        ASSERT_GE(geometry_slot, 0);
        ASSERT_GE(instance_slot, 0);
        ASSERT_NE(geometry_slot, instance_slot);
        dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[geometry_slot];
        ASSERT_EQ(16u, dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("position")));
        ASSERT_EQ(buffer->m_Stride, dmGraphics::GetVertexDeclarationStride(declaration));
        ASSERT_EQ(dmGraphics::INVALID_STREAM_OFFSET, dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("instance_color")));
        ASSERT_EQ(source_size, dmGraphics::GetVertexBufferSize(ro.m_VertexBuffers[geometry_slot]));
        ASSERT_EQ(0, memcmp(source, dmGraphics::TestGetVertexBufferData(ro.m_VertexBuffers[geometry_slot]), source_size));
        CheckPair(ro, instances);
    }
    dmRender::HMaterial fallback = CreateInstanceMaterial(true, false);
    Draw(fallback);
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetRenderObjectCount(m_RenderContext));
    for (uint32_t i = 0; i < 2; ++i)
    {
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, i);
        int geometry_slot = FindAttributeSlot(ro, "position");
        int generated_slot = FindAttributeSlot(ro, "instance_color");
        ASSERT_GE(geometry_slot, 0);
        ASSERT_GE(generated_slot, 0);
        ASSERT_NE(geometry_slot, generated_slot);
        ASSERT_EQ(dmGraphics::INVALID_STREAM_OFFSET, dmGraphics::GetVertexStreamOffset(ro.m_VertexDeclarations[geometry_slot], dmHashString64("instance_color")));
        for (uint32_t vertex = 0; vertex < ro.m_VertexCount; ++vertex)
        {
            const uint8_t* color = GetAttributeData(ro, "instance_color", vertex);
            ASSERT_NE((const uint8_t*)0, color);
            for (uint32_t element = 0; element < 4; ++element)
                ASSERT_NEAR(0.25f * (element + 1), ReadUnalignedFloat(color + element * sizeof(float)), EPSILON);
        }
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, buffer);
}

// Repeated render-script draws with different material layouts and views must preserve earlier
// instance uploads on backends that require distinct buffer storage for each dispatch.
TEST_F(MeshInstancingTest, MultipleDispatchesPreserveInstanceBuffers)
{
    dmRender::HMaterial materials[] = { CreateInstanceMaterial(), CreateInstanceMaterial(false) };
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    bool multi_buffering = dmRender::TestGetMultiBufferingRequired(m_RenderContext);
    dmRender::TestSetMultiBufferingRequired(m_RenderContext, true);
    Submit();
    dmGraphics::HVertexBuffer buffers[3] = {};
    dmArray<uint8_t> snapshots[3];
    for (uint32_t pass = 0; pass < 3; ++pass)
    {
        bool extended = pass != 1;
        dmRender::SetViewMatrix(m_RenderContext, Matrix4::rotationY(0.4f + pass));
        Draw(materials[extended ? 0 : 1]);
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(2u, ro.m_InstanceCount);
        CheckPair(ro, instances, extended);
        int slot = FindAttributeSlot(ro, "instance_world");
        ASSERT_GE(slot, 0);
        buffers[pass] = ro.m_VertexBuffers[slot];
        uint32_t size = dmGraphics::GetVertexBufferSize(buffers[pass]);
        snapshots[pass].SetCapacity(size);
        snapshots[pass].SetSize(size);
        memcpy(snapshots[pass].Begin(), dmGraphics::TestGetVertexBufferData(buffers[pass]), size);
        for (uint32_t earlier = 0; earlier < pass; ++earlier)
        {
            ASSERT_NE(buffers[earlier], buffers[pass]);
            ASSERT_EQ(snapshots[earlier].Size(), dmGraphics::GetVertexBufferSize(buffers[earlier]));
            ASSERT_EQ(0, memcmp(snapshots[earlier].Begin(), dmGraphics::TestGetVertexBufferData(buffers[earlier]), snapshots[earlier].Size()));
        }
    }
    dmRender::TestSetMultiBufferingRequired(m_RenderContext, multi_buffering);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Generated instance declarations must align byte-sized records and following float matrices
// for GPU backends, while consecutive records still agree with the declared offsets and stride.
TEST_F(MeshInstancingTest, PackedInstanceStrides)
{
    typedef dmGraphics::VertexAttribute Attribute;
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    Submit();
    for (uint32_t layout = 0; layout < 2; ++layout)
    {
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        shader.AddInput("instance_bytes", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        if (layout == 1)
            shader.AddInput("instance_world", 2, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        const uint8_t bytes[] = { 17, 31, 47 };
        Matrix4 identity = Matrix4::identity();
        Attribute attributes[2] = {};
        attributes[0].m_NameHash = dmHashString64("instance_bytes");
        attributes[0].m_SemanticType = Attribute::SEMANTIC_TYPE_NONE;
        attributes[0].m_VectorType = Attribute::VECTOR_TYPE_VEC3;
        attributes[0].m_DataType = Attribute::TYPE_BYTE;
        attributes[0].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
        attributes[0].m_Values.m_BinaryValues.m_Data = (uint8_t*)bytes;
        attributes[0].m_Values.m_BinaryValues.m_Count = sizeof(bytes);
        attributes[1].m_NameHash = dmHashString64("instance_world");
        attributes[1].m_SemanticType = Attribute::SEMANTIC_TYPE_WORLD_MATRIX;
        attributes[1].m_VectorType = Attribute::VECTOR_TYPE_MAT4;
        attributes[1].m_DataType = Attribute::TYPE_FLOAT;
        attributes[1].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
        attributes[1].m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
        attributes[1].m_Values.m_BinaryValues.m_Count = sizeof(identity);
        m_Programs[layout] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        m_Materials[layout] = dmRender::NewMaterial(m_RenderContext, m_Programs[layout]);
        ++m_MaterialCount;
        dmRender::SetMaterialVertexSpace(m_Materials[layout], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRender::SetMaterialProgramAttributes(m_Materials[layout], attributes, layout + 1);
        dmhash_t tag = dmHashString64("model");
        dmRender::SetMaterialTags(m_Materials[layout], 1, &tag);
        Draw(m_Materials[layout]);
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(2u, ro.m_InstanceCount);
        int slot = FindAttributeSlot(ro, "instance_bytes");
        ASSERT_GE(slot, 0);
        ASSERT_EQ(4u + layout * sizeof(Matrix4), dmGraphics::GetVertexDeclarationStride(ro.m_VertexDeclarations[slot]));
        const uint8_t* first = GetAttributeData(ro, "instance_bytes", 0);
        const uint8_t* second = GetAttributeData(ro, "instance_bytes", 1);
        ASSERT_NE((const uint8_t*)0, first);
        ASSERT_NE((const uint8_t*)0, second);
        ASSERT_EQ(0, memcmp(bytes, first, sizeof(bytes)));
        ASSERT_EQ(0, memcmp(bytes, second, sizeof(bytes)));
        if (layout == 1)
        {
            ASSERT_EQ(4u, dmGraphics::GetVertexStreamOffset(ro.m_VertexDeclarations[slot], dmHashString64("instance_world")));
            CheckPair(ro, instances, false);
        }
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// An empty mesh buffer must issue no draw and must not prevent retained components from
// rendering again after their geometry property is restored to a non-empty resource.
TEST_F(MeshInstancingTest, EmptyGeometryCanResumeRendering)
{
    dmRender::HMaterial material = CreateInstanceMaterial(false);
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    dmGameSystem::BufferResource* empty_buffer;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/no_data.bufferc", (void**)&empty_buffer));
    dmGameObject::PropertyOptions options;
    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        dmGameObject::PropertyVar vertices(dmHashString64(frame == 1 ? "/mesh/no_data.bufferc" : "/mesh/triangle.bufferc"));
        for (uint32_t i = 0; i < 2; ++i)
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("mesh"), dmHashString64("vertices"), options, vertices));
        Submit();
        Draw(material);
        ASSERT_EQ(frame == 1 ? 0u : 1u, dmGraphics::GetDrawCount());
        if (frame != 1)
        {
            ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
            const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
            ASSERT_EQ(2u, ro.m_InstanceCount);
            ASSERT_EQ(3u, ro.m_VertexCount);
            CheckPair(ro, instances, false);
        }
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, empty_buffer);
}

// The active render material must select local versus world-space mesh rendering on each
// dispatch, without retaining generated attributes or world-space vertices from the prior pass.
TEST_F(MeshInstancingTest, MaterialOverridesSwitchVertexSpace)
{
    dmRender::HMaterial instanced = CreateInstanceMaterial(false);
    TestShaderDesc shader("void main() {}");
    shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
    m_Programs[1] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    m_Materials[1] = dmRender::NewMaterial(m_RenderContext, m_Programs[1]);
    ++m_MaterialCount;
    dmRender::SetMaterialVertexSpace(m_Materials[1], dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
    dmhash_t tag = dmHashString64("model");
    dmRender::SetMaterialTags(m_Materials[1], 1, &tag);
    dmGameSystem::MeshResource* mesh_resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.meshc", (void**)&mesh_resource));
    dmhash_t saved_position_stream = mesh_resource->m_PositionStreamId;
    dmBufferDDF::ValueType saved_position_type = mesh_resource->m_PositionStreamType;
    mesh_resource->m_PositionStreamId = dmHashString64("position");
    mesh_resource->m_PositionStreamType = dmBufferDDF::VALUE_TYPE_FLOAT32;
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    Submit();
    for (uint32_t pass = 0; pass < 4; ++pass)
    {
        Draw(pass == 1 ? m_Materials[1] : pass == 3 ? 0 : instanced);
        ASSERT_EQ(pass == 3 ? 2u : 1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(pass == 3 ? 2u : 1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
        ASSERT_EQ(pass == 1 ? 6u : 3u, ro.m_VertexCount);
        if (pass == 0 || pass == 2)
        {
            ASSERT_EQ(2u, ro.m_InstanceCount);
            CheckPair(ro, instances, false);
        }
        else
        {
            ASSERT_LE(ro.m_InstanceCount, 1u);
            ASSERT_EQ(-1, FindAttributeSlot(ro, "instance_world"));
        }
        if (pass == 1)
        {
            Matrix4 worlds[] = { dmGameObject::GetWorldMatrix(instances[0]), dmGameObject::GetWorldMatrix(instances[1]) * Matrix4::translation(Vector3(1, 2, 3)) };
            bool matched[2] = {};
            for (uint32_t mesh = 0; mesh < 2; ++mesh)
            {
                const uint8_t* data = GetAttributeData(ro, "position", mesh * 3);
                ASSERT_NE((const uint8_t*)0, data);
                for (uint32_t i = 0; i < 2; ++i)
                {
                    Vector4 expected = worlds[i].getCol3();
                    if (dmMath::Abs(expected.getX() - ReadUnalignedFloat(data)) < EPSILON &&
                        dmMath::Abs(expected.getY() - ReadUnalignedFloat(data + sizeof(float))) < EPSILON &&
                        dmMath::Abs(expected.getZ() - ReadUnalignedFloat(data + 2 * sizeof(float))) < EPSILON)
                        matched[i] = true;
                }
            }
            ASSERT_TRUE(matched[0]);
            ASSERT_TRUE(matched[1]);
        }
    }
    mesh_resource->m_PositionStreamId = saved_position_stream;
    mesh_resource->m_PositionStreamType = saved_position_type;
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, mesh_resource);
}

// Material texture overrides used by the batch key must also reach the draw: meshes sharing
// that effective texture must instance together and must not bind the mesh resource's texture.
TEST_F(MeshInstancingTest, MaterialTextureOverrideMatchesBatchState)
{
    dmRender::HMaterial material = CreateInstanceMaterial(false);
    dmGameSystem::MeshResource* mesh;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.meshc", (void**)&mesh));
    dmGraphics::TextureCreationParams params;
    params.m_Width = params.m_Height = 1;
    dmGameSystem::TextureResource mesh_texture;
    dmGameSystem::TextureResource material_texture;
    mesh_texture.m_Texture = dmGraphics::NewTexture(m_GraphicsContext, params);
    material_texture.m_Texture = dmGraphics::NewTexture(m_GraphicsContext, params);
    const uint8_t pixel[] = { 255, 255, 255, 255 };
    dmGraphics::TextureParams texture_params;
    texture_params.m_Width = texture_params.m_Height = 1;
    texture_params.m_Data = pixel;
    texture_params.m_DataSize = sizeof(pixel);
    dmGraphics::SetTexture(m_GraphicsContext, mesh_texture.m_Texture, texture_params);
    dmGraphics::SetTexture(m_GraphicsContext, material_texture.m_Texture, texture_params);
    dmGameSystem::TextureResource* saved_mesh_texture = mesh->m_Textures[0];
    dmGameSystem::TextureResource* saved_material_texture = mesh->m_Material->m_Textures[0];
    mesh->m_Textures[0] = &mesh_texture;
    mesh->m_Material->m_Textures[0] = &material_texture;
    dmGameObject::HInstance instances[2];
    SpawnPair(instances);
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar material_property(dmHashString64("/mesh/mesh.materialc"));
    dmGameObject::PropertyResult results[2];
    for (uint32_t i = 0; i < 2; ++i)
        results[i] = dmGameObject::SetProperty(instances[i], dmHashString64("mesh"), dmHashString64("material"), options, material_property);
    Submit();
    Draw(material);
    // Restore borrowed pointers before assertions or resource teardown can release them.
    mesh->m_Textures[0] = saved_mesh_texture;
    mesh->m_Material->m_Textures[0] = saved_material_texture;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, results[0]);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, results[1]);
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
    const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(m_RenderContext, 0);
    ASSERT_EQ(2u, ro.m_InstanceCount);
    ASSERT_EQ(material_texture.m_Texture, ro.m_Textures[0]);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, mesh);
    dmGraphics::DeleteTexture(m_GraphicsContext, mesh_texture.m_Texture);
    dmGraphics::DeleteTexture(m_GraphicsContext, material_texture.m_Texture);
}

struct ModelInstanceLayoutTestCase
{
    uint32_t                                  m_Count;
    dmGraphics::VertexAttribute::SemanticType m_Semantics[2];
    dmGraphics::VertexAttribute::VectorType   m_Shapes[2];
};


static void ComputeTextureTransformFromTexCoords(const float* tc, float* out_tt)
{
    const bool uv_rotated = (tc[0] != tc[2]) && (tc[3] != tc[5]);
    if (uv_rotated)
    {
        out_tt[0] = tc[4] - tc[6];
        out_tt[1] = tc[5] - tc[7];
        out_tt[2] = 0.0f;
        out_tt[3] = tc[0] - tc[6];
        out_tt[4] = tc[1] - tc[7];
        out_tt[5] = 0.0f;
        out_tt[6] = tc[6];
        out_tt[7] = tc[7];
        out_tt[8] = 1.0f;
    }
    else
    {
        out_tt[0] = tc[6] - tc[0];
        out_tt[1] = tc[7] - tc[1];
        out_tt[2] = 0.0f;
        out_tt[3] = tc[2] - tc[0];
        out_tt[4] = tc[3] - tc[1];
        out_tt[5] = 0.0f;
        out_tt[6] = tc[0];
        out_tt[7] = tc[1];
        out_tt[8] = 1.0f;
    }
}

static void ComputeTextureTransformFromTextureSet(dmResource::HFactory factory,
                                                  const char* textureset_path,
                                                  uint32_t frame_index,
                                                  float* out_tt)
{
    dmGameSystem::TextureSetResource* ts_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK,
              dmResource::Get(factory, textureset_path, (void**)&ts_res));
    ASSERT_NE((void*)0, ts_res);

    const dmGameSystemDDF::TextureSet* ts_ddf = ts_res->m_TextureSet;
    ASSERT_TRUE(ts_ddf->m_TexCoords.m_Count >= (frame_index + 1u) * 8u * sizeof(float));

    const float* tc = (const float*) ts_ddf->m_TexCoords.m_Data;
    tc += frame_index * 8u;

    ComputeTextureTransformFromTexCoords(tc, out_tt);

    dmResource::Release(factory, ts_res);
}

TEST_F(RenderConstantsTest, CreateDestroy)
{
    dmGameSystem::HComponentRenderConstants constants = dmGameSystem::CreateRenderConstants();
    dmGameSystem::DestroyRenderConstants(constants);
}

#if !defined(DM_PLATFORM_VENDOR) // we need to fix our test material/shader compiler to work with the constants

TEST_F(RenderConstantsTest, SetGetConstant)
{
    dmhash_t name_hash1 = dmHashString64("user_var1");
    dmhash_t name_hash2 = dmHashString64("user_var2");

    dmGameSystem::MaterialResource* material = 0;
    {
        const char path_material[] = "/material/valid.materialc";
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_material, (void**)&material));
        ASSERT_NE((void*)0, material);

        dmRender::HConstant rconstant;
        ASSERT_TRUE(dmRender::GetMaterialProgramConstant(material->m_Material, name_hash1, rconstant));
        ASSERT_TRUE(dmRender::GetMaterialProgramConstant(material->m_Material, name_hash2, rconstant));
    }

    dmGameSystem::HComponentRenderConstants constants = dmGameSystem::CreateRenderConstants();

    dmRender::HConstant constant = 0;
    bool result = dmGameSystem::GetRenderConstant(constants, name_hash1, &constant);
    ASSERT_FALSE(result);
    ASSERT_EQ(0, constant);

    // Setting property value
    dmGameObject::PropertyVar var1(dmVMath::Vector4(1,2,3,4));
    dmGameSystem::SetRenderConstant(constants, material->m_Material, name_hash1, 0, 0, var1); // stores the previous value

    result = dmGameSystem::GetRenderConstant(constants, name_hash1, &constant);
    ASSERT_TRUE(result);
    ASSERT_NE((void*)0, constant);
    ASSERT_EQ(name_hash1, constant->m_NameHash);

    // Issue in 1.2.183: We reallocated the array, thus invalidating the previous pointer
    dmGameObject::PropertyVar var2(dmVMath::Vector4(5,6,7,8));
    dmGameSystem::SetRenderConstant(constants, material->m_Material, name_hash2, 0, 0, var2);
    // Make sure it's still valid and doesn't trigger an ASAN issue
    ASSERT_EQ(name_hash1, constant->m_NameHash);

    dmRender::HConstant constant2 = 0;
    dmGameSystem::GetRenderConstant(constants, name_hash2, &constant2);

    ASSERT_NE(0, dmGameSystem::ClearRenderConstant(constants, name_hash1)); // removed
    ASSERT_EQ(0, dmGameSystem::ClearRenderConstant(constants, name_hash1)); // not removed
    ASSERT_NE(0, dmGameSystem::ClearRenderConstant(constants, name_hash2));
    ASSERT_EQ(0, dmGameSystem::ClearRenderConstant(constants, name_hash2));

    dmRender::DeleteConstant(constant);
    dmRender::DeleteConstant(constant2);

    // Setting raw value
    dmVMath::Vector4 value(1,2,3,4);
    dmGameSystem::SetRenderConstant(constants, name_hash1, &value, 1);

    result = dmGameSystem::GetRenderConstant(constants, name_hash1, &constant);
    ASSERT_TRUE(result);

    uint32_t num_values;
    dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &num_values);
    ASSERT_EQ(1U, num_values);
    ASSERT_TRUE(values != 0);
    ASSERT_ARRAY_EQ_LEN(&value, values, num_values);

    dmGameSystem::DestroyRenderConstants(constants);

    dmResource::Release(m_Factory, material);
}
#endif

TEST_F(RenderConstantsTest, SetGetManyConstants)
{
    dmGameSystem::HComponentRenderConstants constants = dmGameSystem::CreateRenderConstants();

    for (int i = 0; i < 64; ++i)
    {
        char name[64];
        dmSnPrintf(name, sizeof(name), "var%03d", i);
        dmhash_t name_hash = dmHashString64(name);

        dmVMath::Vector4 v(i, i*3+1,0,0);
        dmGameSystem::SetRenderConstant(constants, name_hash, &v, 1);
    }

    for (int i = 0; i < 64; ++i)
    {
        char name[64];
        dmSnPrintf(name, sizeof(name), "var%03d", i);
        dmhash_t name_hash = dmHashString64(name);

        dmVMath::Vector4 v(i, i*3+1,0,0);

        dmRender::HConstant constant = 0;
        bool result = dmGameSystem::GetRenderConstant(constants, name_hash, &constant);
        ASSERT_TRUE(result);
        ASSERT_NE((dmRender::HConstant)0, constant);

        uint32_t num_values;
        dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &num_values);
        ASSERT_EQ(1U, num_values);
        ASSERT_TRUE(values != 0);
        ASSERT_EQ((float)i, values[0].getX());
        ASSERT_EQ((float)(i*3+1), values[0].getY());
    }

    dmGameSystem::DestroyRenderConstants(constants);
}


TEST_F(RenderConstantsTest, HashRenderConstants)
{
    dmGameSystem::HComponentRenderConstants constants = dmGameSystem::CreateRenderConstants();
    bool result;

    result = dmGameSystem::AreRenderConstantsUpdated(constants);
    ASSERT_FALSE(result);

    dmhash_t name_hash1 = dmHashString64("user_var1");
    dmVMath::Vector4 value(1,2,3,4);
    dmGameSystem::SetRenderConstant(constants, name_hash1, &value, 1);

    result = dmGameSystem::AreRenderConstantsUpdated(constants);
    ASSERT_TRUE(result);

    ////////////////////////////////////////////////////////////////////////
    // Update frame
    HashState32 state;
    dmHashInit32(&state, false);
    dmGameSystem::HashRenderConstants(constants, &state);
    // No need to finalize, since we're not actually looking at the outcome

    result = dmGameSystem::AreRenderConstantsUpdated(constants);
    ASSERT_FALSE(result);

    ////////////////////////////////////////////////////////////////////////
    // Set the same value again, and the "updated" flag should still be set to false
    dmGameSystem::SetRenderConstant(constants, name_hash1, &value, 1);

    result = dmGameSystem::AreRenderConstantsUpdated(constants);
    ASSERT_FALSE(result);

    dmGameSystem::DestroyRenderConstants(constants);
}

#if !defined(DM_PLATFORM_VENDOR) // we need to fix our test material/shader compiler to work with the constants

TEST_F(MaterialTest, CustomInstanceAttributes)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_instancing_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;
    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
    ASSERT_EQ(5, attribute_count);
    ASSERT_EQ(dmHashString64("position"),   attributes[0].m_NameHash);
    ASSERT_EQ(dmHashString64("normal"),     attributes[1].m_NameHash);
    ASSERT_EQ(dmHashString64("texcoord0"),  attributes[2].m_NameHash);
    ASSERT_EQ(dmHashString64("mtx_normal"), attributes[3].m_NameHash);
    ASSERT_EQ(dmHashString64("mtx_world"),  attributes[4].m_NameHash);

    ASSERT_EQ(2,  attributes[0].m_ElementCount); // Position has been overridden!
    ASSERT_EQ(3,  attributes[1].m_ElementCount);
    ASSERT_EQ(2,  attributes[2].m_ElementCount);
    ASSERT_EQ(9,  attributes[3].m_ElementCount);
    ASSERT_EQ(16, attributes[4].m_ElementCount);

    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, attributes[0].m_SemanticType);
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,     attributes[1].m_SemanticType); // No normal semantic type (yet)
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD, attributes[2].m_SemanticType);

    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX, attributes[3].m_SemanticType);
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX,  attributes[4].m_SemanticType);

    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[0].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_BYTE,  attributes[1].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_SHORT, attributes[2].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[3].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[4].m_DataType);

    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attributes[0].m_StepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX,   attributes[1].m_StepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attributes[2].m_StepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attributes[3].m_StepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attributes[4].m_StepFunction);

    dmGraphics::VertexAttributeInfos infos;
    dmGameSystem::FillMaterialAttributeInfos(material, dmRender::GetVertexDeclaration(material), &infos);
    ASSERT_EQ((uint32_t)dmGraphics::SEMANTIC_FLAG_NONE, infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX]);
    ASSERT_EQ((uint32_t)(dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_TEXCOORD | dmGraphics::SEMANTIC_FLAG_NORMAL_MATRIX | dmGraphics::SEMANTIC_FLAG_WORLD_MATRIX), infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE]);

    dmGraphics::VertexAttributeInfos* copied_infos = dmGameSystem::GetScratchVertexAttributeInfos(infos.m_NumInfos);
    dmGameSystem::CopyAttributeInfos(copied_infos, &infos, dmGraphics::COORDINATE_SPACE_LOCAL);
    ASSERT_EQ(infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX], copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX]);
    ASSERT_EQ(infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE], copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE]);

    copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX] = 0;
    copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE] = 0;
    dmGameSystem::FillAttributeInfos(0, dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX, 0, 0, &infos, copied_infos, dmGraphics::COORDINATE_SPACE_LOCAL);
    ASSERT_EQ(infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX], copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX]);
    ASSERT_EQ(infos.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE], copied_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE]);

    dmResource::Release(m_Factory, material_res);
}

// Reacquiring shared scratch infos preserves source semantic masks when attributes are filled in place.
TEST_F(MaterialTest, ScratchAttributeSemanticFlags)
{
    dmGameSystem::MaterialResource* material_res;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/attributes_instancing_valid.materialc", (void**)&material_res));

    dmGraphics::HVertexDeclaration declaration = dmRender::GetVertexDeclaration(material_res->m_Material);
    dmGraphics::VertexAttributeInfos* source = dmGameSystem::GetScratchVertexAttributeInfos(dmGraphics::GetVertexDeclarationStreamCount(declaration));
    dmGameSystem::FillMaterialAttributeInfos(material_res->m_Material, declaration, source);
    const uint32_t vertex_flags = source->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX];
    const uint32_t instance_flags = source->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE];
    ASSERT_NE(0u, vertex_flags);
    ASSERT_NE(0u, instance_flags);

    dmGraphics::VertexAttributeInfos* destination = dmGameSystem::GetScratchVertexAttributeInfos(source->m_NumInfos);
    ASSERT_EQ(source, destination);
    dmGameSystem::FillAttributeInfos(0, dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX, 0, 0, source, destination, dmGraphics::COORDINATE_SPACE_WORLD);
    ASSERT_EQ(vertex_flags, destination->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX]);
    ASSERT_EQ(instance_flags, destination->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE]);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, CustomVertexAttributes)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;

    // Attributes specified in the shader:
    //      attribute vec4 position;
    //      attribute vec3 normal;
    //      attribute vec2 texcoord0;
    //      attribute vec4 color;

    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
    ASSERT_EQ(4, attribute_count);
    ASSERT_EQ(dmHashString64("position"),  attributes[0].m_NameHash);
    ASSERT_EQ(dmHashString64("normal"),    attributes[1].m_NameHash);
    ASSERT_EQ(dmHashString64("texcoord0"), attributes[2].m_NameHash);
    ASSERT_EQ(dmHashString64("color"),     attributes[3].m_NameHash);

    ASSERT_EQ(2, attributes[0].m_ElementCount); // Position has been overridden!
    ASSERT_EQ(3, attributes[1].m_ElementCount);
    ASSERT_EQ(2, attributes[2].m_ElementCount);
    ASSERT_EQ(3, attributes[3].m_ElementCount);

    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, attributes[0].m_SemanticType);
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,     attributes[1].m_SemanticType); // No normal semantic type (yet)
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD, attributes[2].m_SemanticType);
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR,    attributes[3].m_SemanticType);

    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[0].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_BYTE,  attributes[1].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_SHORT, attributes[2].m_DataType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[3].m_DataType);

    const uint8_t* value_ptr;
    uint32_t num_values;

    // Test position values
    {
        dmRender::GetMaterialProgramAttributeValues(material, 0, &value_ptr, &num_values);
        ASSERT_NE((void*) 0x0, value_ptr);
        ASSERT_EQ(2 * sizeof(float), num_values);

        // Note: The attribute has been declared as a vec2.
        float position_expected[] = { 0.0f, 0.0f };
        for (int i = 0; i < 2; ++i)
        {
            ASSERT_NEAR(position_expected[i], ReadUnalignedFloat(value_ptr + i * sizeof(float)), EPSILON);
        }
    }

    // Test normal values
    {
        dmRender::GetMaterialProgramAttributeValues(material, 1, &value_ptr, &num_values);
        ASSERT_NE((void*) 0x0, value_ptr);
        ASSERT_EQ(3, num_values);

        int8_t normal_expected[] = { 64, 32, 16 };
        for (int i = 0; i < 3; ++i)
        {
            ASSERT_EQ(normal_expected[i], value_ptr[i]);
        }
    }

    // Test texcoord values
    {
        dmRender::GetMaterialProgramAttributeValues(material, 2, &value_ptr, &num_values);
        ASSERT_NE((void*) 0x0, value_ptr);
        ASSERT_EQ(2 * sizeof(int16_t), num_values);

        int16_t texcoord0_expected[] = { -16000, 16000 };
        for (int i = 0; i < 2; ++i)
        {
            ASSERT_EQ(texcoord0_expected[i], ReadUnalignedInt16(value_ptr + i * sizeof(int16_t)));
        }
    }

    // Test color values
    {
        dmRender::GetMaterialProgramAttributeValues(material, 3, &value_ptr, &num_values);
        ASSERT_NE((void*) 0x0, value_ptr);
        ASSERT_EQ(3 * sizeof(float), num_values);

        // Note: The attribute specifies more values in the attribute, but in the engine we clamp the values to the element count
        float color_expected[] = { 1.0f, 2.0f, 3.0f };
        for (int i = 0; i < 3; ++i)
        {
            ASSERT_NEAR(color_expected[i], ReadUnalignedFloat(value_ptr + i * sizeof(float)), EPSILON);
        }
    }

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, TextureTransform2DAttribute)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_texture_transform_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;
    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);

    ASSERT_EQ(5u, attribute_count);

    const dmGraphics::VertexAttributeInfo* tt_attr = 0;
    for (uint32_t i = 0; i < attribute_count; ++i)
    {
        if (attributes[i].m_NameHash == dmHashString64("texture_transform_2d"))
        {
            tt_attr = &attributes[i];
            break;
        }
    }
    ASSERT_NE((void*)0, tt_attr);
    ASSERT_EQ(dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXTURE_TRANSFORM_2D, tt_attr->m_SemanticType);
    ASSERT_EQ(9u, tt_attr->m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3, tt_attr->m_VectorType);

    // No value test here, the engine provides data for this semantic type.

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialComponentTest, TextureTransformVertexBuffer)
{
    // Shared material and vertex layout for texture_transform_2d
    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/attributes_texture_transform_valid.materialc", (void**)&material_res));
    ASSERT_NE((void*)0, material_res);

    dmGraphics::HVertexDeclaration vx_decl = dmRender::GetVertexDeclaration(material_res->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, vx_decl);

    uint32_t vertex_stride = dmGraphics::GetVertexDeclarationStride(vx_decl);
    uint32_t tt_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("texture_transform_2d"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, tt_offset);

    float expected_sprite_tt[9];
    ComputeTextureTransformFromTextureSet(m_Factory, "/tile/valid.t.texturesetc", 0u, expected_sprite_tt);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance sprite_go = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/sprite"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, sprite_go);

    dmGameObject::HInstance model_go = Spawn(m_Factory, m_Collection, "/model/texture_transform_model.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, model_go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    /////////////////////////////////////////////////////////////////////////////////////
    // Sprite: vertex buffer should contain transform derived from texture set tex coords
    /////////////////////////////////////////////////////////////////////////////////////
    {
        void* sprite_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("spritec")));
        ASSERT_NE((void*)0, sprite_world);

        dmRender::HBufferedRenderBuffer sprite_vx_buffer = 0;
        dmRender::HBufferedRenderBuffer ix_buffer = 0;
        dmGameSystem::GetSpriteWorldRenderBuffers(sprite_world, &sprite_vx_buffer, &ix_buffer);
        ASSERT_NE((void*)0, sprite_vx_buffer);
        ASSERT_TRUE(dmRender::TestGetBufferedBufferCount(sprite_vx_buffer) > 0);

        const uint32_t sprite_vertex_count = 4;
        dmGraphics::HVertexBuffer sprite_vx_buffer_handle = dmRender::TestGetBufferedBuffer(sprite_vx_buffer, 0);
        ASSERT_EQ(sprite_vertex_count * vertex_stride, dmGraphics::GetVertexBufferSize(sprite_vx_buffer_handle));

        const char* sprite_vb_base = dmGraphics::TestGetVertexBufferData(sprite_vx_buffer_handle);
        for (int i = 0; i < 9; ++i)
        {
            ASSERT_NEAR(expected_sprite_tt[i], ReadUnalignedFloat(sprite_vb_base + tt_offset + i * sizeof(float)), EPSILON);
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Model: no mesh data for texture_transform_2d, so runtime uses material default (identity mat3) per vertex.
    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    {
        uint32_t component_type;
        dmGameObject::HComponent model_component;
        dmGameObject::HComponentWorld model_world;
        dmGameObject::Result res = dmGameObject::GetComponent(model_go, dmHashString64("model"), &component_type, &model_component, &model_world);
        ASSERT_EQ(dmGameObject::RESULT_OK, res);

        uint32_t vx_buffers_count;
        dmRender::HBufferedRenderBuffer* vx_buffers;
        dmGameSystem::GetModelWorldRenderBuffers(model_world, &vx_buffers, &vx_buffers_count);
        ASSERT_TRUE(vx_buffers_count > 0);

        dmGraphics::HVertexBuffer model_vx_buffer = dmRender::TestGetBufferedBuffer(vx_buffers[0], 0);

        uint32_t model_vx_buffer_size = dmGraphics::GetVertexBufferSize(model_vx_buffer);
        uint32_t model_vertex_count = model_vx_buffer_size / vertex_stride;
        ASSERT_GT(model_vertex_count, 0u);

        const float identity_mat3[9] = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f };

        const char* model_vb_base = (const char*) dmGraphics::MapVertexBuffer(m_GraphicsContext, model_vx_buffer, dmGraphics::BUFFER_ACCESS_READ_ONLY);
        for (uint32_t v = 0; v < model_vertex_count; ++v)
        {
            for (int i = 0; i < 9; ++i)
            {
                ASSERT_NEAR(identity_mat3[i], ReadUnalignedFloat(model_vb_base + v * vertex_stride + tt_offset + i * sizeof(float)), EPSILON);
            }
        }
        dmGraphics::UnmapVertexBuffer(m_GraphicsContext, model_vx_buffer);
    }

    dmResource::Release(m_Factory, material_res);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MaterialComponentTest, SpriteTextureTransformMultiAtlasVertexBuffer)
{
    float expected_tt0[9];
    float expected_tt1[9];
    ComputeTextureTransformFromTextureSet(m_Factory, "/tile/valid.t.texturesetc", 0u, expected_tt0);
    ComputeTextureTransformFromTextureSet(m_Factory, "/tile/valid2.t.texturesetc", 0u, expected_tt1);

    // Load material to get vertex declaration (stride and offsets for both transforms).
    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK,
              dmResource::Get(m_Factory, "/material/attributes_texture_transform_multi.materialc", (void**)&material_res));
    ASSERT_NE((void*)0, material_res);

    dmGraphics::HVertexDeclaration vx_decl = dmRender::GetVertexDeclaration(material_res->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, vx_decl);

    uint32_t vertex_stride = dmGraphics::GetVertexDeclarationStride(vx_decl);
    uint32_t tt0_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("texture_transform_2d_0"));
    uint32_t tt1_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("texture_transform_2d_1"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, tt0_offset);
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, tt1_offset);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_multi.goc", dmHashString64("/sprite"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    void* sprite_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("spritec")));
    ASSERT_NE((void*)0, sprite_world);

    dmRender::HBufferedRenderBuffer vx_buffer = 0;
    dmRender::HBufferedRenderBuffer ix_buffer = 0;
    dmGameSystem::GetSpriteWorldRenderBuffers(sprite_world, &vx_buffer, &ix_buffer);
    ASSERT_NE((void*)0, vx_buffer);
    ASSERT_TRUE(dmRender::TestGetBufferedBufferCount(vx_buffer) > 0);

    const uint32_t vertex_count = 4;
    dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(vx_buffer, 0);
    ASSERT_EQ(vertex_count * vertex_stride, dmGraphics::GetVertexBufferSize(vx_buffer_handle));

    const char* vb_base = dmGraphics::TestGetVertexBufferData(vx_buffer_handle);
    for (int i = 0; i < 9; ++i)
    {
        ASSERT_NEAR(expected_tt0[i], ReadUnalignedFloat(vb_base + tt0_offset + i * sizeof(float)), EPSILON);
        ASSERT_NEAR(expected_tt1[i], ReadUnalignedFloat(vb_base + tt1_offset + i * sizeof(float)), EPSILON);
    }

    dmResource::Release(m_Factory, material_res);
    dmGameObject::Final(m_Collection);
}

TEST_F(MaterialTest, ManyVertexStreamsLoad)
{
    // Material with vertex shader that has more than 8 attribute streams (10 total)
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_many_streams_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;
    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);

    ASSERT_EQ(10u, attribute_count);
    ASSERT_EQ(dmHashString64("position"), attributes[0].m_NameHash);
    for (uint32_t i = 0; i < 9; ++i)
    {
        char name[16];
        dmSnPrintf(name, sizeof(name), "stream%u", i);
        ASSERT_EQ(dmHashString64(name), attributes[1 + i].m_NameHash);
    }

    ASSERT_EQ(2u, attributes[0].m_ElementCount);
    for (uint32_t i = 1; i < 10; ++i)
        ASSERT_EQ(1u, attributes[i].m_ElementCount);

    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[0].m_DataType);
    for (uint32_t i = 1; i < 10; ++i)
        ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[i].m_DataType);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, ManyVertexStreamsAttributeValues)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_many_streams_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;
    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
    ASSERT_EQ(10u, attribute_count);

    const uint8_t* value_ptr;
    uint32_t num_values;

    for (uint32_t i = 0; i < 9; ++i)
    {
        dmRender::GetMaterialProgramAttributeValues(material, 1 + i, &value_ptr, &num_values);
        ASSERT_NE((void*)0x0, value_ptr);
        ASSERT_EQ(sizeof(float), num_values);
        float value = *((const float*)value_ptr);
        ASSERT_NEAR((float)i, value, EPSILON);
    }

    dmResource::Release(m_Factory, material_res);
}

struct DynamicVertexAttributesContext
{
    dmArray<dmGraphics::VertexAttribute> m_Attributes;
    bool m_Result;
};

bool Test_GetMaterialAttributeCallback(void* user_data, dmhash_t name_hash, const dmGraphics::VertexAttribute** attribute)
{
    DynamicVertexAttributesContext* ctx = (DynamicVertexAttributesContext*) user_data;

    bool found = false;

    for (int i = 0; i < ctx->m_Attributes.Size(); ++i)
    {
        if (ctx->m_Attributes[i].m_NameHash == name_hash)
        {
            *attribute = &ctx->m_Attributes[i];
            found = true;
            break;
        }
    }

    ctx->m_Result = found;
    return found;
}

template<typename T>
static uint32_t CountOccurences(dmArray<T>& lst, T entry)
{
    uint32_t count = 0;
    for (int i = 0; i < lst.Size(); ++i)
    {
        if (lst[i] == entry)
        {
            count++;
        }
    }
    return count;
}

template<typename T>
static void ValidateVertexAttributeTypeConversion(dmGameSystem::DynamicAttributeInfo& info, uint16_t info_index, dmGraphics::VertexAttribute::DataType data_type, T* expected_values, uint32_t num_values)
{
    uint8_t value_buffer[sizeof(float) * 4 + 1];
    uint8_t* values = value_buffer + 1;

    dmGraphics::VertexAttributeInfo attr = {};
    attr.m_ElementCount = num_values;
    attr.m_DataType = data_type;

    dmGameSystem::ConvertMaterialAttributeValuesToDataType(info, info_index, &attr, values);

    for (int i = 0; i < num_values; ++i)
    {
        T value;
        memcpy(&value, values + sizeof(T) * i, sizeof(T));
        ASSERT_EQ(expected_values[i], value);
    }
}

TEST_F(MaterialTest, DynamicVertexAttributes)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/attributes_valid.materialc", (void**)&material_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    const uint32_t INITIAL_SIZE = 4;

    DynamicVertexAttributesContext ctx;
    ctx.m_Attributes.SetCapacity(INITIAL_SIZE);

    dmGameSystem::DynamicAttributePool dynamic_attribute_pool;
    InitializeMaterialAttributeInfos(dynamic_attribute_pool, INITIAL_SIZE);

    // Attribute not found
    {
        uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmGameObject::PropertyDesc desc = {};
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_NOT_FOUND, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("attribute_does_not_exist"), desc, Test_GetMaterialAttributeCallback, &ctx));
    }

    // Attribute(s) found
    {
        uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmGameObject::PropertyDesc desc = {};
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("position"), desc, Test_GetMaterialAttributeCallback, &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("normal"), desc, Test_GetMaterialAttributeCallback, &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("texcoord0"), desc, Test_GetMaterialAttributeCallback, &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("color"), desc, Test_GetMaterialAttributeCallback, &ctx));

        // No slots has been taken
        ASSERT_EQ(0, dynamic_attribute_pool.Size());
    }

    // Callback
    {
        uint32_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmGameObject::PropertyDesc desc = {};

        float data_buffer[4] = { 13.0f, 14.0f, 15.0f, 16.0f };

        // Create override data
        dmGraphics::VertexAttribute attr;
        attr.m_NameHash                      = dmHashString64("position");
        attr.m_Values.m_BinaryValues.m_Count = sizeof(data_buffer);
        attr.m_Values.m_BinaryValues.m_Data  = (uint8_t*) data_buffer;

        ctx.m_Attributes.Push(attr);

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("position"), desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
        ASSERT_TRUE(ctx.m_Result);

        // note: the material position attribute is only two elements, so we put in a vector3 instead since there are no v2 property values
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_VECTOR3, desc.m_Variant.m_Type);

        ASSERT_NEAR(data_buffer[0], desc.m_Variant.m_V4[0], EPSILON);
        ASSERT_NEAR(data_buffer[1], desc.m_Variant.m_V4[1], EPSILON);
        ASSERT_NEAR(0.0f,           desc.m_Variant.m_V4[2], EPSILON);

        ctx.m_Attributes.SetSize(0);
    }

    // Set a dynamic attribute by vector
    {
        uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmhash_t attr_name_hash = dmHashString64("position");

        dmGameObject::PropertyVar var = {};
        dmGameObject::PropertyDesc desc = {};

        var.m_Type  = dmGameObject::PROPERTY_TYPE_VECTOR4;
        var.m_V4[0] = 99.0f;
        var.m_V4[1] = 98.0f;
        var.m_V4[2] = 97.0f;
        var.m_V4[3] = 96.0f;

        ASSERT_EQ(0, dynamic_attribute_pool.Size());

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &index, material, attr_name_hash, var, Test_GetMaterialAttributeCallback, (void*) &ctx, 0));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, attr_name_hash, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_VECTOR3, desc.m_Variant.m_Type);

        ASSERT_EQ(1,           dynamic_attribute_pool.Get(0).m_NumInfos);
        ASSERT_NE((void*) 0x0, dynamic_attribute_pool.Get(0).m_Infos);

        // Again, "position" only has two elements, which in turn ends up as a vector three, so we know we will only care about these three values
        ASSERT_NEAR(var.m_V4[0], desc.m_Variant.m_V4[0], EPSILON);
        ASSERT_NEAR(var.m_V4[1], desc.m_Variant.m_V4[1], EPSILON);
        ASSERT_NEAR(0.0f,        desc.m_Variant.m_V4[2], EPSILON);

        // Clear the dynamic proeprty
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, ClearMaterialAttribute(dynamic_attribute_pool, index, attr_name_hash));
        ASSERT_EQ(0, dynamic_attribute_pool.Size());
    }

    // Set a dynamic attribute by value(s)
    {
        uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmhash_t attr_name_hash_x    = dmHashString64("position.x");
        dmhash_t attr_name_hash_y    = dmHashString64("position.y");
        dmhash_t attr_name_hash_full = dmHashString64("position");

        dmGameObject::PropertyVar var_x = {};
        dmGameObject::PropertyVar var_y = {};
        dmGameObject::PropertyDesc desc = {};

        var_x.m_Type   = dmGameObject::PROPERTY_TYPE_NUMBER;
        var_x.m_Number = 1337.0f;

        var_y.m_Type   = dmGameObject::PROPERTY_TYPE_NUMBER;
        var_y.m_Number = 666.0f;

        ASSERT_EQ(0, dynamic_attribute_pool.Size());

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &index, material, attr_name_hash_y, var_y, Test_GetMaterialAttributeCallback, (void*) &ctx, 0));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, attr_name_hash_full, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_VECTOR3, desc.m_Variant.m_Type);

        ASSERT_EQ(1,           dynamic_attribute_pool.Get(0).m_NumInfos);
        ASSERT_NE((void*) 0x0, dynamic_attribute_pool.Get(0).m_Infos);

        // Should be 0.0f, 666.0f, 0.0f
        ASSERT_NEAR(0.0f,           desc.m_Variant.m_V4[0], EPSILON);
        ASSERT_NEAR(var_y.m_Number, desc.m_Variant.m_V4[1], EPSILON);
        ASSERT_NEAR(0.0f,           desc.m_Variant.m_V4[2], EPSILON);

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &index, material, attr_name_hash_x, var_x, Test_GetMaterialAttributeCallback, (void*) &ctx, 0));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, attr_name_hash_full, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_VECTOR3, desc.m_Variant.m_Type);

        // Should be 1337.0f, 666.0f, 0.0f
        ASSERT_NEAR(var_x.m_Number, desc.m_Variant.m_V4[0], EPSILON);
        ASSERT_NEAR(var_y.m_Number, desc.m_Variant.m_V4[1], EPSILON);
        ASSERT_NEAR(0.0f,           desc.m_Variant.m_V4[2], EPSILON);

        // Clear the dynamic proeprty
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, ClearMaterialAttribute(dynamic_attribute_pool, index, attr_name_hash_full));
        ASSERT_EQ(0, dynamic_attribute_pool.Size());
    }

    // Set multiple dynamic attributes (more than original capacity)
    {
        dmArray<uint16_t> allocated_indices;
        allocated_indices.SetCapacity( dmGameSystem::DYNAMIC_ATTRIBUTE_INCREASE_COUNT * 2 + INITIAL_SIZE + 1); // Should equate to three resizes

        dmhash_t attr_name_hash = dmHashString64("position");
        dmGameObject::PropertyVar var = {};
        dmGameObject::PropertyDesc desc = {};

        for (int i = 0; i < allocated_indices.Capacity(); ++i)
        {
            var.m_Number = (float) i;

            uint16_t new_index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &new_index, material, attr_name_hash, var, Test_GetMaterialAttributeCallback, (void*) &ctx, 0));
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, new_index, material, attr_name_hash, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));

            ASSERT_NEAR(var.m_Number, desc.m_Variant.m_V4[0], EPSILON);
            ASSERT_NEAR(0.0f,         desc.m_Variant.m_V4[1], EPSILON);

            allocated_indices.Push(new_index);
        }

        ASSERT_EQ(INITIAL_SIZE + dmGameSystem::DYNAMIC_ATTRIBUTE_INCREASE_COUNT * 3, dynamic_attribute_pool.Capacity());
        ASSERT_EQ(allocated_indices.Size(), dynamic_attribute_pool.Size());

        for (int i = 0; i < allocated_indices.Capacity(); ++i)
        {
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, allocated_indices[i], material, attr_name_hash, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
            ASSERT_NEAR((float) i, desc.m_Variant.m_V4[0], EPSILON);

            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, ClearMaterialAttribute(dynamic_attribute_pool, allocated_indices[i], attr_name_hash));
        }

        ASSERT_EQ(0, dynamic_attribute_pool.Size());
    }

    {
        dmGameSystem::DynamicAttributePool tmp_pool;
        tmp_pool.SetCapacity(dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX - 1);

        for (int i = 0; i < tmp_pool.Capacity(); ++i)
        {
            tmp_pool.Alloc();
        }

        dmhash_t attr_name_hash = dmHashString64("position");
        dmGameObject::PropertyVar var = {};
        dmGameObject::PropertyDesc desc = {};

        uint16_t new_index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE, SetMaterialAttribute(tmp_pool, &new_index, material, attr_name_hash, var, Test_GetMaterialAttributeCallback, (void*) &ctx, 0));
    }

    // Data conversion for attribute values
    {
        dmGameSystem::DynamicAttributeInfo::Info info_members[3];

        info_members[0].m_NameHash  = dmHashString64("dynamic_attribute_pos");
        info_members[0].m_Values[0] = 128.0f;
        info_members[0].m_Values[1] = 256.0f;
        info_members[0].m_Values[2] = 32768.0f;
        info_members[0].m_Values[3] = 65536.0f;

        info_members[1].m_NameHash  = dmHashString64("dynamic_attribute_neg");
        info_members[1].m_Values[0] = -128.0f;
        info_members[1].m_Values[1] = -256.0f;
        info_members[1].m_Values[2] = -32768.0f;
        info_members[1].m_Values[3] = -65536.0f;

        dmGameSystem::DynamicAttributeInfo info;
        info.m_Infos    = info_members;
        info.m_NumInfos = DM_ARRAY_SIZE(info_members);

        // TYPE_BYTE
        {
            int8_t expected_values_pos[] = { 127, 127, 127, 127 };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_BYTE, expected_values_pos, 4);

            int8_t expected_values_neg[] = { -128, -128, -128, -128 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_BYTE, expected_values_neg, 4);
        }

        // TYPE_UNSIGNED_BYTE
        {
            uint8_t expected_values_pos[] = { 128, 255, 255, 255 };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE, expected_values_pos, 4);

            uint8_t expected_values_neg[] = { 0, 0, 0, 0 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE, expected_values_neg, 4);
        }

        // TYPE_SHORT
        {
            int16_t expected_values_pos[] = { 128, 256, 32767, 32767 };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_SHORT, expected_values_pos, 4);

            int16_t expected_values_neg[] = { -128, -256, -32768, -32768 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_SHORT, expected_values_neg, 4);
        }

        // TYPE_UNSIGNED_SHORT
        {
            uint16_t expected_values_pos[] = { 128, 256, 32768, 65535};
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT, expected_values_pos, 4);

            uint16_t expected_values_neg[] = { 0, 0, 0, 0 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT, expected_values_neg, 4);
        }

        // TYPE_INT
        {
            int32_t expected_values_pos[] = { 128, 256, 32768, 65536 };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_INT, expected_values_pos, 4);

            int32_t expected_values_neg[] = { -128, -256, -32768, -65536 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_INT, expected_values_neg, 4);
        }

        // TYPE_UNSIGNED_INT
        {
            uint32_t expected_values_pos[] = { 128, 256, 32768, 65536 };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT, expected_values_pos, 4);

            uint32_t expected_values_neg[] = { 0, 0, 0, 0 };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT, expected_values_neg, 4);
        }

        // TYPE_FLOAT
        {
            float expected_values_pos[] = { 128.0f, 256.0f, 32768.0f, 65536.0f };
            ValidateVertexAttributeTypeConversion(info, 0, dmGraphics::VertexAttribute::TYPE_FLOAT, expected_values_pos, 4);

            float expected_values_neg[] = { -128.0f, -256.0f, -32768.0f, -65536.0f };
            ValidateVertexAttributeTypeConversion(info, 1, dmGraphics::VertexAttribute::TYPE_FLOAT, expected_values_neg, 4);
        }
    }

    // Data conversion for dynamic attributes
    {
        uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        dmhash_t attr_name_hash = dmHashString64("normal");

        dmGameObject::PropertyVar var = {};
        dmGameObject::PropertyDesc desc = {};

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, attr_name_hash, desc, Test_GetMaterialAttributeCallback, (void*) &ctx));
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_VECTOR3, desc.m_Variant.m_Type);

        // Values are from the material
        ASSERT_NEAR(64.0f, desc.m_Variant.m_V4[0], EPSILON);
        ASSERT_NEAR(32.0f, desc.m_Variant.m_V4[1], EPSILON);
        ASSERT_NEAR(16.0f, desc.m_Variant.m_V4[2], EPSILON);

        // Dynamic attribute not set, so can't clear it!
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_NOT_FOUND, ClearMaterialAttribute(dynamic_attribute_pool, index, attr_name_hash));
    }

    dmGameSystem::DestroyMaterialAttributeInfos(dynamic_attribute_pool);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, DynamicMatrixVertexAttributes)
{
    dmGameSystem::MaterialResource* material_res;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/matrix_attributes.materialc", (void**)&material_res));
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    DynamicVertexAttributesContext ctx;
    ctx.m_Attributes.SetCapacity(1);

    dmGameSystem::DynamicAttributePool dynamic_attribute_pool;
    InitializeMaterialAttributeInfos(dynamic_attribute_pool, 1);
    uint16_t index = dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX;
    dmGameObject::PropertyDesc desc = {};

    const float expected_default_mat3[16] = {
        1.0f, 2.0f, 3.0f, 0.0f,
        4.0f, 5.0f, 6.0f, 0.0f,
        7.0f, 8.0f, 9.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("custom_mat3"), desc, Test_GetMaterialAttributeCallback, &ctx));
    ASSERT_EQ(dmGameObject::PROPERTY_TYPE_MATRIX4, desc.m_Variant.m_Type);
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_default_mat3[i], desc.m_Variant.m_M4[i], EPSILON);
    }

    const float expected_default_mat2[16] = {
        10.0f, 11.0f, 0.0f, 0.0f,
        12.0f, 13.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("custom_mat2"), desc, Test_GetMaterialAttributeCallback, &ctx));
    ASSERT_EQ(dmGameObject::PROPERTY_TYPE_MATRIX4, desc.m_Variant.m_Type);
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_default_mat2[i], desc.m_Variant.m_M4[i], EPSILON);
    }

    // Compiled component attributes derive their value count from the vector type
    // and leave the deprecated element count at zero. Also verify that a smaller
    // component matrix is expanded to the material's matrix type.
    float component_mat2[4] = { 21.0f, 22.0f, 23.0f, 24.0f };
    dmGraphics::VertexAttribute component_attribute = {};
    component_attribute.m_NameHash                      = dmHashString64("custom_mat3");
    component_attribute.m_DataType                      = dmGraphics::VertexAttribute::TYPE_FLOAT;
    component_attribute.m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2;
    component_attribute.m_Values.m_BinaryValues.m_Data  = (uint8_t*) component_mat2;
    component_attribute.m_Values.m_BinaryValues.m_Count = sizeof(component_mat2);
    ASSERT_EQ(0u, component_attribute.m_ElementCount);
    ctx.m_Attributes.Push(component_attribute);

    const float expected_component_mat3[16] = {
        21.0f, 22.0f, 0.0f, 0.0f,
        23.0f, 24.0f, 0.0f, 0.0f,
        0.0f,  0.0f,  1.0f, 0.0f,
        0.0f,  0.0f,  0.0f, 1.0f
    };
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("custom_mat3"), desc, Test_GetMaterialAttributeCallback, &ctx));
    ASSERT_EQ(dmGameObject::PROPERTY_TYPE_MATRIX4, desc.m_Variant.m_Type);
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_component_mat3[i], desc.m_Variant.m_M4[i], EPSILON);
    }
    ctx.m_Attributes.SetSize(0);

    dmGameObject::PropertyVar vector_value(dmVMath::Vector4(1.0f, 2.0f, 3.0f, 4.0f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_TYPE, SetMaterialAttribute(dynamic_attribute_pool, &index, material, dmHashString64("custom_mat2"), vector_value, Test_GetMaterialAttributeCallback, &ctx, 0));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_TYPE, SetMaterialAttribute(dynamic_attribute_pool, &index, material, dmHashString64("custom_mat3"), vector_value, Test_GetMaterialAttributeCallback, &ctx, 0));
    ASSERT_EQ(dmGameSystem::INVALID_DYNAMIC_ATTRIBUTE_INDEX, index);

    dmVMath::Matrix4 matrix_value(
        dmVMath::Vector4(1.0f, 2.0f, 3.0f, 4.0f),
        dmVMath::Vector4(5.0f, 6.0f, 7.0f, 8.0f),
        dmVMath::Vector4(9.0f, 10.0f, 11.0f, 12.0f),
        dmVMath::Vector4(13.0f, 14.0f, 15.0f, 16.0f));
    dmGameObject::PropertyVar matrix_property(matrix_value);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &index, material, dmHashString64("custom_mat3"), matrix_property, Test_GetMaterialAttributeCallback, &ctx, 0));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("custom_mat3"), desc, Test_GetMaterialAttributeCallback, &ctx));
    const float expected_mat3[16] = {
        1.0f, 2.0f, 3.0f, 0.0f,
        5.0f, 6.0f, 7.0f, 0.0f,
        9.0f, 10.0f, 11.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_mat3[i], desc.m_Variant.m_M4[i], EPSILON);
    }

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetMaterialAttribute(dynamic_attribute_pool, &index, material, dmHashString64("custom_mat2"), matrix_property, Test_GetMaterialAttributeCallback, &ctx, 0));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, GetMaterialAttribute(dynamic_attribute_pool, index, material, dmHashString64("custom_mat2"), desc, Test_GetMaterialAttributeCallback, &ctx));
    const float expected_mat2[16] = {
        1.0f, 2.0f, 0.0f, 0.0f,
        5.0f, 6.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_mat2[i], desc.m_Variant.m_M4[i], EPSILON);
    }

    DestroyMaterialAttributeInfos(dynamic_attribute_pool);
    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, DynamicVertexAttributesWithGoAnimate)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/material/attributes_dynamic_go_animate.goc", dmHashString64("/attributes_go_animate"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    for (int i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

#if defined(DM_SANITIZE_ADDRESS) && !defined(_MSC_VER)
// Tests #13108 through the complete script-to-sprite property path: an omitted
// shader attribute must not use a stale element id to shadow a declared vector4.
// Poisoning the fresh MaterialAttribute allocation with the "tint" hash makes the
// go.set() followed by go.animate() failure deterministic under ASan.
TEST_F(MaterialTest, DynamicVertexAttributesWithUninitializedElementIds)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmRender::TestPoisonNextMaterialAttributeAllocation(dmHashString64("tint"), 7));

    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/attributes_uninitialized_element_ids.materialc", (void**) &material_res));
    ASSERT_TRUE(dmRender::TestWasMaterialAttributeAllocationPoisoned());

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/material/attributes_uninitialized_element_ids.goc", dmHashString64("/attributes_uninitialized_element_ids"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));

    bool finalized = dmGameObject::Final(m_Collection);
    dmResource::Release(m_Factory, material_res);

    ASSERT_NE(0, go);
    ASSERT_TRUE(finalized);
}
#endif

TEST_F(MaterialTest, DynamicVertexAttributesGoSetGetSparse)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/material/attributes_dynamic_go_set_get_sparse.goc", dmHashString64("/attributes_dynamic_go_set_get_sparse"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MaterialTest, DynamicVertexAttributesCount)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const uint32_t NUM_INSTANCES = 32;

    dmArray<dmGameObject::HInstance> instances;
    instances.SetCapacity(NUM_INSTANCES);
    instances.SetSize(NUM_INSTANCES);

    void* sprite_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("spritec")));
    ASSERT_NE((void*) 0, sprite_world);

    dmGameSystem::DynamicAttributePool* dynamic_attribute_pool = 0;
    GetSpriteWorldDynamicAttributePool(sprite_world, &dynamic_attribute_pool);

    char name_buffer[128] = {};
    for (int i = 0; i < NUM_INSTANCES; ++i)
    {
        dmSnPrintf(name_buffer, sizeof(name_buffer), "/dynamic_attribute_instance_%d", i);

        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/material/attributes_dynamic_count.goc", dmHashString64(name_buffer), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
        ASSERT_NE(0, go);
        instances[i] = go;

        ASSERT_EQ((i+1), dynamic_attribute_pool->Size());
    }

    for (int i = 0; i < NUM_INSTANCES; ++i)
    {
        dmGameObject::Delete(m_Collection, instances[i], false);
        // PostUpdate deletes the instance, Delete just flags it for deletion
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        ASSERT_EQ(NUM_INSTANCES - i - 1, dynamic_attribute_pool->Size());
    }

    ASSERT_EQ(0, dynamic_attribute_pool->Size());

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Test setting material constants via go.set and go.get
// for both single constants and array constants.
// The test also tests for setting nested structs.
TEST_F(MaterialTest, GoGetSetConstants)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/material/material.goc", dmHashString64("/material"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MiscTests, MaterialModule)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/misc/material_compute_modules/material_module.goc", dmHashString64("/material_module"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

#if defined(DM_HAVE_PLATFORM_COMPUTE_SUPPORT)
// Verify the Lua compute module on targets that compile and register that API.
TEST_F(MiscTests, ComputeModule)
{
    dmGameSystem::ComputeResource* compute_program_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/misc/material_compute_modules/compute_module.computec", (void**) &compute_program_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((dmGameSystem::ComputeResource*) 0, compute_program_res);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/misc/material_compute_modules/compute_module.goc", dmHashString64("/compute_module"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmResource::Release(m_Factory, compute_program_res);
}
#endif

TEST_F(MaterialTest, TestUniformBuffersLayout)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/uniform_buffers.materialc", (void**)&material_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    dmGraphics::ShaderResourceMember color_intensity_members[2];

    // color : vec3
    color_intensity_members[0].m_Name                 = (char*)"color";
    color_intensity_members[0].m_NameHash             = dmHashString64("color");
    color_intensity_members[0].m_Type.m_ShaderType    = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
    color_intensity_members[0].m_Type.m_UseTypeIndex  = 0;
    color_intensity_members[0].m_ElementCount         = 1;
    color_intensity_members[0].m_Offset               = 0;

    // intensity : float
    color_intensity_members[1].m_Name                 = (char*)"intensity";
    color_intensity_members[1].m_NameHash             = dmHashString64("intensity");
    color_intensity_members[1].m_Type.m_ShaderType    = dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT;
    color_intensity_members[1].m_Type.m_UseTypeIndex  = 0;
    color_intensity_members[1].m_ElementCount         = 1;
    color_intensity_members[1].m_Offset               = 0;

    dmGraphics::ShaderResourceMember light_members[2];

    // position : vec3
    light_members[0].m_Name                 = (char*)"position";
    light_members[0].m_NameHash             = dmHashString64("position");
    light_members[0].m_Type.m_ShaderType    = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
    light_members[0].m_Type.m_UseTypeIndex  = 0;
    light_members[0].m_ElementCount         = 1;
    light_members[0].m_Offset               = 0;

    // color_intensity : ColorIntensity (matches uniform_buffers.fp struct name)
    light_members[1].m_Name                 = (char*)"color_intensity";
    light_members[1].m_NameHash             = dmHashString64("color_intensity");
    light_members[1].m_Type.m_TypeIndex     = 2;   // index into ShaderResourceTypeInfo[]
    light_members[1].m_Type.m_UseTypeIndex  = 1;
    light_members[1].m_ElementCount         = 1;
    light_members[1].m_Offset               = 0;


    dmGraphics::ShaderResourceMember light_data_members[2];

    // lights : Light[4]
    light_data_members[0].m_Name                 = (char*)"lights";
    light_data_members[0].m_NameHash             = dmHashString64("lights");
    light_data_members[0].m_Type.m_TypeIndex     = 1;   // Light
    light_data_members[0].m_Type.m_UseTypeIndex  = 1;
    light_data_members[0].m_ElementCount         = 4;
    light_data_members[0].m_Offset               = 0;

    // light_count : float
    light_data_members[1].m_Name                 = (char*)"light_count";
    light_data_members[1].m_NameHash             = dmHashString64("light_count");
    light_data_members[1].m_Type.m_ShaderType    = dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT;
    light_data_members[1].m_Type.m_UseTypeIndex  = 0;
    light_data_members[1].m_ElementCount         = 1;
    light_data_members[1].m_Offset               = 0;


    dmGraphics::ShaderResourceTypeInfo types[3];

    // LightData (index 0)
    types[0].m_Name        = (char*)"LightData";
    types[0].m_NameHash    = dmHashString64("LightData");
    types[0].m_Members     = light_data_members;
    types[0].m_MemberCount = 2;

    // Light (index 1)
    types[1].m_Name        = (char*)"Light";
    types[1].m_NameHash    = dmHashString64("Light");
    types[1].m_Members     = light_members;
    types[1].m_MemberCount = 2;

    // ColorIntensity (index 2) - must match struct name in uniform_buffers.fp
    types[2].m_Name        = (char*)"ColorIntensity";
    types[2].m_NameHash    = dmHashString64("ColorIntensity");
    types[2].m_Members     = color_intensity_members;
    types[2].m_MemberCount = 2;

    dmGraphics::UpdateShaderTypesOffsets(types, DM_ARRAY_SIZE(types));

    dmGraphics::UniformBufferLayout layout = dmGraphics::GetUniformBufferLayout(0, types, DM_ARRAY_SIZE(types));
    uint32_t layout_size = dmGraphics::GetUniformBufferTypeSize(0, types, DM_ARRAY_SIZE(types));

    dmGraphics::HProgram program = dmRender::GetMaterialProgram(material);
    uint32_t program_type_count = 0;
    const dmGraphics::ShaderResourceTypeInfo* program_types = dmGraphics::TestGetShaderTypes(program, &program_type_count);

    dmGraphics::UniformBufferLayout built_layout = dmGraphics::GetUniformBufferLayout(0, program_types, program_type_count);
    uint32_t built_layout_size = dmGraphics::GetUniformBufferTypeSize(0, program_types, program_type_count);

    ASSERT_EQ(layout_size, built_layout_size);
    ASSERT_EQ(layout, built_layout);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, TestLightBuffer)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/light_buffer.materialc", (void**)&material_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    ASSERT_TRUE(dmRender::TestGetMaterialLightBufferInfo(material).m_Enabled);
    // Set and binding are assigned from the shader's uniform block; ensure they are initialized
    ASSERT_LT(dmRender::TestGetMaterialLightBufferInfo(material).m_Set, 8u);
    ASSERT_LT(dmRender::TestGetMaterialLightBufferInfo(material).m_Binding, 32u);
    ASSERT_EQ(32u, dmRender::TestGetMaterialLightBufferInfo(material).m_Capacity);

    // Verify the material's program declares a LightBuffer with the expected layout
    dmGraphics::HProgram program = dmRender::GetMaterialProgram(material);
    ASSERT_NE((dmGraphics::HProgram)0, program);
    uint32_t program_type_count = 0;
    const dmGraphics::ShaderResourceTypeInfo* program_types = dmGraphics::TestGetShaderTypes(program, &program_type_count);
    ASSERT_NE((void*)0, program_types);

    const dmhash_t light_buffer_type = dmHashString64("LightBuffer");
    const dmhash_t lights_member = dmHashString64("lights");
    bool found_light_buffer = false;
    for (uint32_t i = 0; i < program_type_count; ++i)
    {
        const dmGraphics::ShaderResourceTypeInfo& type_info = program_types[i];
        if (type_info.m_NameHash == light_buffer_type)
        {
            found_light_buffer = true;
            for (uint32_t m = 0; m < type_info.m_MemberCount; ++m)
            {
                if (type_info.m_Members[m].m_NameHash == lights_member)
                {
                    ASSERT_EQ(32, type_info.m_Members[m].m_ElementCount);
                    break;
                }
            }
            break;
        }
    }
    ASSERT_TRUE(found_light_buffer);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialTest, TestLightBufferSmallerThanProjectMax)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/light_buffer_small.materialc", (void**)&material_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    ASSERT_TRUE(dmRender::TestGetMaterialLightBufferInfo(material).m_Enabled);
    ASSERT_LT(dmRender::TestGetMaterialLightBufferInfo(material).m_Set, 8u);
    ASSERT_LT(dmRender::TestGetMaterialLightBufferInfo(material).m_Binding, 32u);
    ASSERT_EQ(4u, dmRender::TestGetMaterialLightBufferInfo(material).m_Capacity);

    dmResource::Release(m_Factory, material_res);
}

TEST_F(MaterialResourceTest, TestLightBufferWriteIntoUbo)
{
    // Spawns ambient and point-light components, updates their persistent instance data, renders the
    // collection to submit the visible instances, then applies light_buffer.material. The ambient
    // instance is folded into light_info.xyz while only point lights are uploaded to lights[].
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance ambient_go = Spawn(m_Factory, m_Collection, "/light/valid_ambient_light.goc", dmHashString64("/ubo_ambient"), 0, Point3(0.0f, 0.0f, 0.0f), Quat(0.0f, 0.0f, 0.0f, 1.0f), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, ambient_go);

    Point3 positions[10];
    for (uint32_t i = 0; i < 10; ++i)
    {
        char id_buf[32];
        dmSnPrintf(id_buf, sizeof(id_buf), "/lpl%u", i);

        positions[i] = Point3(i * 0.1f, (float) i * 1.5f, (float) i * 2.0f);
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64(id_buf), 0, positions[i], Quat(0.0f, 0.0f, 0.0f, 1.0f), Vector3(1, 1, 1));
        ASSERT_NE((dmGameObject::HInstance)0, go);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Light data is commited into a scratch buffer before pushing it to the GPU
    ASSERT_EQ(11u, dmRender::TestGetLightState(render_ctx).m_ScratchCount);
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_VEC3(positions[i], dmRender::TestGetLightScratch(render_ctx, i + 1).m_Position);
    }

    dmRender::BeginFrame(m_RenderContext, 1.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);

    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/light_buffer.materialc", (void**) &material_res));
    ASSERT_NE((void*)0, material_res);
    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);
    ASSERT_TRUE(dmRender::TestGetMaterialLightBufferInfo(material).m_Enabled);

    // Writes the light count into the light uniform buffer
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material);

    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::HUniformBuffer ubo = dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(material).m_Set, dmRender::TestGetMaterialLightBufferInfo(material).m_Binding);
    ASSERT_NE((void*)0, ubo);
    ASSERT_NE((void*)0, dmGraphics::TestGetUniformBufferData(ubo));
    ASSERT_EQ(sizeof(dmVMath::Vector4) + dmRender::TestGetLightState(render_ctx).m_MaxLightCount * sizeof(dmRender::TestLight), dmGraphics::TestGetUniformBufferSize(ubo));

    Vector4 light_info_written;
    memcpy(&light_info_written, dmGraphics::TestGetUniformBufferData(ubo) + dmRender::TestGetLightState(render_ctx).m_LightBufferInfoWriteStart, sizeof(light_info_written));
    ASSERT_VEC4(Vector4(0.5f, 1.0f, 1.5f, 10.0f), light_info_written);

    const uint32_t light_data_offset = dmRender::TestGetLightState(render_ctx).m_LightBufferDataWriteStart;
    const uint32_t light_data_bytes  = 10u * (uint32_t) sizeof(dmRender::TestLight);
    ASSERT_LE(light_data_offset + light_data_bytes, dmGraphics::TestGetUniformBufferSize(ubo));
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetUniformBufferData(ubo) + light_data_offset, dmRender::TestGetLightUploadData(render_ctx), light_data_bytes));

    dmGameSystem::MaterialResource* small_material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/light_buffer_small.materialc", (void**) &small_material_res));
    ASSERT_NE((void*)0, small_material_res);
    dmRender::HMaterial small_material = small_material_res->m_Material;
    ASSERT_NE((void*)0, small_material);
    ASSERT_TRUE(dmRender::TestGetMaterialLightBufferInfo(small_material).m_Enabled);
    ASSERT_EQ(4u, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Capacity);

    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, small_material);
    dmGraphics::HUniformBuffer small_ubo = dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Set, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Binding);
    ASSERT_NE((void*)0, small_ubo);
    ASSERT_EQ(ubo, small_ubo);
    ASSERT_EQ(sizeof(dmVMath::Vector4) + dmRender::TestGetLightState(render_ctx).m_MaxLightCount * sizeof(dmRender::TestLight), dmGraphics::TestGetUniformBufferSize(small_ubo));
    memcpy(&light_info_written, dmGraphics::TestGetUniformBufferData(small_ubo) + dmRender::TestGetLightState(render_ctx).m_LightBufferInfoWriteStart, sizeof(light_info_written));
    ASSERT_VEC4(Vector4(0.5f, 1.0f, 1.5f, 10.0f), light_info_written);

    // Programs with a smaller declaration share the project-sized buffer and
    // clamp light_info.w to their own MAX_LIGHTS before indexing lights[].
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetUniformBufferData(small_ubo) + light_data_offset, dmRender::TestGetLightUploadData(render_ctx), light_data_bytes));

    // Exercise adapter validation: a project-sized buffer is compatible with a
    // shader whose trailing lights[] declaration is smaller.
    dmGraphics::EnableProgram(m_GraphicsContext, dmRender::GetMaterialProgram(small_material));
    dmGraphics::Draw(m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 0, 0);
    ASSERT_TRUE(dmGraphics::TestWasUniformBufferUsed(small_ubo));
    ASSERT_EQ(small_ubo, dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Set, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Binding));
    dmGraphics::DisableProgram(m_GraphicsContext);

    dmGameSystem::MaterialResource* unlit_material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/valid.materialc", (void**) &unlit_material_res));
    ASSERT_NE((void*)0, unlit_material_res);
    dmRender::HMaterial unlit_material = unlit_material_res->m_Material;
    ASSERT_NE((void*)0, unlit_material);
    ASSERT_FALSE(dmRender::TestGetMaterialLightBufferInfo(unlit_material).m_Enabled);

    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, unlit_material);
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(material).m_Set, dmRender::TestGetMaterialLightBufferInfo(material).m_Binding));
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Set, dmRender::TestGetMaterialLightBufferInfo(small_material).m_Binding));

    dmResource::Release(m_Factory, (void*) unlit_material_res);
    dmResource::Release(m_Factory, (void*) small_material_res);
    dmResource::Release(m_Factory, (void*) material_res);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MaterialResourceTest, TestLightBufferWriteIntoUboAfterDelete)
{
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    Point3 positions[3] =
    {
        Point3(0.0f, 0.0f, 0.0f),
        Point3(1.0f, 2.0f, 3.0f),
        Point3(4.0f, 5.0f, 6.0f)
    };

    dmGameObject::HInstance gos[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        char id_buf[32];
        dmSnPrintf(id_buf, sizeof(id_buf), "/lpl_delete%u", i);
        gos[i] = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64(id_buf), 0, positions[i], Quat(0.0f, 0.0f, 0.0f, 1.0f), Vector3(1, 1, 1));
        ASSERT_NE((dmGameObject::HInstance)0, gos[i]);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmRender::BeginFrame(m_RenderContext, 1.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);

    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/light_buffer.materialc", (void**) &material_res));
    ASSERT_NE((void*)0, material_res);
    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);
    ASSERT_TRUE(dmRender::TestGetMaterialLightBufferInfo(material).m_Enabled);

    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material);

    DeleteInstance(m_Collection, gos[1]);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmRender::BeginFrame(m_RenderContext, 2.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);

    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material);

    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::HUniformBuffer ubo = dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetMaterialLightBufferInfo(material).m_Set, dmRender::TestGetMaterialLightBufferInfo(material).m_Binding);
    ASSERT_NE((void*)0, ubo);
    ASSERT_NE((void*)0, dmGraphics::TestGetUniformBufferData(ubo));

    Vector4 light_info_written;
    memcpy(&light_info_written, dmGraphics::TestGetUniformBufferData(ubo) + dmRender::TestGetLightState(render_ctx).m_LightBufferInfoWriteStart, sizeof(light_info_written));
    ASSERT_VEC4(Vector4(0.0f, 0.0f, 0.0f, 2.0f), light_info_written);

    const uint32_t light_data_offset = dmRender::TestGetLightState(render_ctx).m_LightBufferDataWriteStart;
    dmRender::TestLight uploaded_lights[2];
    memcpy(uploaded_lights, dmGraphics::TestGetUniformBufferData(ubo) + light_data_offset, sizeof(uploaded_lights));
    ASSERT_VEC3(positions[0], uploaded_lights[0].m_Position);
    ASSERT_VEC3(positions[2], uploaded_lights[1].m_Position);

    dmResource::Release(m_Factory, (void*) material_res);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MaterialTest, TestLightBufferAbsent)
{
    dmGameSystem::MaterialResource* material_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/material/valid.materialc", (void**)&material_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, material_res);

    dmRender::HMaterial material = material_res->m_Material;
    ASSERT_NE((void*)0, material);

    ASSERT_FALSE(dmRender::TestGetMaterialLightBufferInfo(material).m_Enabled);

    dmResource::Release(m_Factory, material_res);
}

#if defined(DM_HAVE_PLATFORM_COMPUTE_SUPPORT)
TEST_F(MaterialResourceTest, TestLightBufferWriteIntoUboCompute)
{
    // Same as TestLightBufferWriteIntoUbo, but dispatches a compute program
    // that declares LightBuffer to exercise the automatic binding path.
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    Point3 positions[10];
    for (uint32_t i = 0; i < 10; ++i)
    {
        char id_buf[32];
        dmSnPrintf(id_buf, sizeof(id_buf), "/lcpl%u", i);

        positions[i] = Point3(i * 0.1f, (float) i * 1.5f, (float) i * 2.0f);
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64(id_buf), 0, positions[i], Quat(0.0f, 0.0f, 0.0f, 1.0f), Vector3(1, 1, 1));
        ASSERT_NE((dmGameObject::HInstance)0, go);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(10u, dmRender::TestGetLightState(render_ctx).m_ScratchCount);
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_VEC3(positions[i], dmRender::TestGetLightScratch(render_ctx, i).m_Position);
    }

    dmRender::BeginFrame(m_RenderContext, 1.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);

    dmGameSystem::ComputeResource* compute_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/shader/light_buffer.computec", (void**) &compute_res));
    ASSERT_NE((void*)0, compute_res);
    dmRender::HComputeProgram compute_program = compute_res->m_Program;
    ASSERT_NE((void*)0, compute_program);
    ASSERT_TRUE(dmRender::TestGetComputeLightBufferInfo(compute_program).m_Enabled);

    dmRender::TestSetComputeProgram(render_ctx, compute_program);
    dmRender::DispatchCompute(m_RenderContext, 1, 1, 1, 0);
    dmRender::TestSetComputeProgram(render_ctx, 0);

    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::HUniformBuffer ubo = dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetComputeLightBufferInfo(compute_program).m_Set, dmRender::TestGetComputeLightBufferInfo(compute_program).m_Binding);
    ASSERT_NE((void*)0, ubo);
    ASSERT_NE((void*)0, dmGraphics::TestGetUniformBufferData(ubo));
    ASSERT_EQ(ubo, dmGraphics::TestGetBoundUniformBuffer(null_context, dmRender::TestGetComputeLightBufferInfo(compute_program).m_Set, dmRender::TestGetComputeLightBufferInfo(compute_program).m_Binding));
    ASSERT_EQ(sizeof(dmVMath::Vector4) + dmRender::TestGetLightState(render_ctx).m_MaxLightCount * sizeof(dmRender::TestLight), dmGraphics::TestGetUniformBufferSize(ubo));

    Vector4 light_info_written;
    memcpy(&light_info_written, dmGraphics::TestGetUniformBufferData(ubo) + dmRender::TestGetLightState(render_ctx).m_LightBufferInfoWriteStart, sizeof(light_info_written));
    ASSERT_VEC4(Vector4(0.0f, 0.0f, 0.0f, 10.0f), light_info_written);

    const uint32_t light_data_offset = dmRender::TestGetLightState(render_ctx).m_LightBufferDataWriteStart;
    const uint32_t light_data_bytes  = 10u * (uint32_t) sizeof(dmRender::TestLight);
    ASSERT_LE(light_data_offset + light_data_bytes, dmGraphics::TestGetUniformBufferSize(ubo));
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetUniformBufferData(ubo) + light_data_offset, dmRender::TestGetLightUploadData(render_ctx), light_data_bytes));

    dmResource::Release(m_Factory, (void*) compute_res);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}
#endif // DM_HAVE_PLATFORM_COMPUTE_SUPPORT

#endif // !defined(DM_PLATFORM_VENDOR)

#ifdef DM_HAVE_PLATFORM_COMPUTE_SUPPORT

TEST_F(ShaderTest, Compute)
{
    dmGraphics::ShaderDesc* ddf;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile("build/src/gamesys/test/shader/shader/valid.spc", dmGraphics::ShaderDesc::m_DDFDescriptor, (void**) &ddf));
    ASSERT_EQ(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, ddf->m_Shaders[0].m_ShaderType);
    ASSERT_NE(0, ddf->m_Shaders.m_Count);

    dmGraphics::ShaderDesc::Shader* compute_shader = 0;

    for (int i = 0; i < ddf->m_Shaders.m_Count; ++i)
    {
        if (ddf->m_Shaders[i].m_Language == dmGraphics::ShaderDesc::LANGUAGE_SPIRV ||
            ddf->m_Shaders[i].m_Language == dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430)
        {
            compute_shader = &ddf->m_Shaders[i];
        }
    }
    ASSERT_NE((void*)0, compute_shader);

    // Note: We cannot get this informtion from our shader pipeline for other languages than SPIR-V at the momemnt.
    //       When we can create actual dmGraphics::HProgram from compute we can verify this via the GFX context.
    if (compute_shader->m_Language == dmGraphics::ShaderDesc::LANGUAGE_SPIRV)
    {
        dmGraphics::ShaderDesc::ResourceTypeInfo color_type_info = ddf->m_Reflection.m_Types[ddf->m_Reflection.m_UniformBuffers[0].m_Type.m_Type.m_TypeIndex];

        // Slot 1
        ASSERT_EQ(1,                                        ddf->m_Reflection.m_UniformBuffers.m_Count);
        ASSERT_EQ(dmHashString64("color"),                  color_type_info.m_Members[0].m_NameHash);
        ASSERT_EQ(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, color_type_info.m_Members[0].m_Type.m_Type.m_ShaderType);
        // Slot 2,
        ASSERT_EQ(1,                                           ddf->m_Reflection.m_Textures.m_Count);
        ASSERT_EQ(dmHashString64("texture_out"),               ddf->m_Reflection.m_Textures[0].m_NameHash);
        ASSERT_EQ(dmGraphics::ShaderDesc::SHADER_TYPE_IMAGE2D, ddf->m_Reflection.m_Textures[0].m_Type.m_Type.m_ShaderType);
    }

    dmDDF::FreeMessage(ddf);
}

TEST_F(ShaderTest, ComputeResource)
{
    dmGameSystem::ComputeResource* compute_program_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/shader/inputs.computec", (void**) &compute_program_res);

    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((dmGameSystem::ComputeResource*) 0, compute_program_res);

    dmRender::HComputeProgram compute_program = compute_program_res->m_Program;

    dmGraphics::HProgram graphics_compute_program = dmRender::GetComputeProgram(compute_program);
    ASSERT_EQ(7, dmGraphics::GetUniformCount(graphics_compute_program));

    dmRender::HConstant ca, cb, cc, cd;
    ASSERT_TRUE(dmRender::GetComputeProgramConstant(compute_program, dmHashString64("buffer_a"), ca));
    ASSERT_TRUE(dmRender::GetComputeProgramConstant(compute_program, dmHashString64("buffer_b"), cb));
    ASSERT_TRUE(dmRender::GetComputeProgramConstant(compute_program, dmHashString64("buffer_c"), cc));
    ASSERT_TRUE(dmRender::GetComputeProgramConstant(compute_program, dmHashString64("buffer_d"), cd));

    uint32_t vca,vcb,vcc,vcd;
    dmVMath::Vector4* va = dmRender::GetConstantValues(ca, &vca);

    dmVMath::Vector4 exp_a(1,2,3,4);
    ASSERT_VEC4(exp_a, (*va));

    dmVMath::Vector4* vb = dmRender::GetConstantValues(cb, &vcb);
    dmVMath::Vector4 exp_b(11,21,31,41);
    ASSERT_VEC4(exp_b, (*vb));

    dmVMath::Vector4* vc = dmRender::GetConstantValues(cc, &vcc);
    dmVMath::Vector4 exp_m_c[] = {
        dmVMath::Vector4(1, 2,  3, 4),
        dmVMath::Vector4(5, 6,  7, 8),
        dmVMath::Vector4(9, 10,11,12),
        dmVMath::Vector4(13,14,15,16),
    };
    ASSERT_VEC4(exp_m_c[0], vc[0]);
    ASSERT_VEC4(exp_m_c[1], vc[1]);
    ASSERT_VEC4(exp_m_c[2], vc[2]);
    ASSERT_VEC4(exp_m_c[3], vc[3]);

    dmVMath::Vector4* vd = dmRender::GetConstantValues(cd, &vcd);
    dmVMath::Vector4 exp_m_d[] = {
        dmVMath::Vector4(11,  12,  13, 14),
        dmVMath::Vector4(15,  16,  17, 18),
        dmVMath::Vector4(19, 110, 111,112),
        dmVMath::Vector4(113,114, 115,116),
    };
    ASSERT_VEC4(exp_m_d[0], vd[0]);
    ASSERT_VEC4(exp_m_d[1], vd[1]);
    ASSERT_VEC4(exp_m_d[2], vd[2]);
    ASSERT_VEC4(exp_m_d[3], vd[3]);

    dmGraphics::HUniformLocation la = dmRender::GetComputeProgramSamplerUnit(compute_program, dmHashString64("texture_a"));
    dmGraphics::HUniformLocation lb = dmRender::GetComputeProgramSamplerUnit(compute_program, dmHashString64("texture_b"));
    dmGraphics::HUniformLocation lc = dmRender::GetComputeProgramSamplerUnit(compute_program, dmHashString64("texture_c"));

    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, la);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, lb);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, lc);

    // Note: texture_a is a storage texture, so we only have two actual samplers here:
    ASSERT_EQ(2, compute_program_res->m_NumTextures);

    dmRender::HSampler sampler_tex_b = dmRender::GetComputeProgramSampler(compute_program, 0);
    dmRender::SamplerInfo sampler_tex_b_info;
    ASSERT_TRUE(dmRender::GetSamplerInfo(sampler_tex_b, &sampler_tex_b_info));
    dmRender::HSampler sampler_tex_c = dmRender::GetComputeProgramSampler(compute_program, 1);
    dmRender::SamplerInfo sampler_tex_c_info;
    ASSERT_TRUE(dmRender::GetSamplerInfo(sampler_tex_c, &sampler_tex_c_info));

    ASSERT_NE((dmRender::HSampler) 0, sampler_tex_b);
    ASSERT_EQ(dmHashString64("texture_b"),            sampler_tex_b_info.m_NameHash);
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D,            sampler_tex_b_info.m_TextureType);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_NEAREST,     sampler_tex_b_info.m_MinFilter);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_NEAREST,     sampler_tex_b_info.m_MagFilter);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_REPEAT,        sampler_tex_b_info.m_UWrap);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_REPEAT,        sampler_tex_b_info.m_VWrap);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_REPEAT,        sampler_tex_b_info.m_WWrap);
    ASSERT_NEAR(0.0f, sampler_tex_b_info.m_MaxAnisotropy, EPSILON);

    ASSERT_NE((dmRender::HSampler) 0, sampler_tex_c);
    ASSERT_EQ(dmHashString64("texture_c"),             sampler_tex_c_info.m_NameHash);
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D,             sampler_tex_c_info.m_TextureType);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR,       sampler_tex_c_info.m_MinFilter);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR,       sampler_tex_c_info.m_MagFilter);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE,  sampler_tex_c_info.m_UWrap);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE,  sampler_tex_c_info.m_VWrap);
    ASSERT_EQ(dmGraphics::TEXTURE_WRAP_MIRRORED_REPEAT, sampler_tex_c_info.m_WWrap);
    ASSERT_NEAR(14.0f, sampler_tex_c_info.m_MaxAnisotropy, EPSILON);

    dmResource::Release(m_Factory, (void*) compute_program_res);
}

TEST_F(ShaderTest, ComputeLightBuffer)
{
    dmGameSystem::ComputeResource* compute_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/shader/light_buffer.computec", (void**) &compute_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, compute_res);

    dmRender::HComputeProgram compute_program = compute_res->m_Program;
    ASSERT_NE((void*)0, compute_program);

    ASSERT_TRUE(dmRender::TestGetComputeLightBufferInfo(compute_program).m_Enabled);
    ASSERT_LT(dmRender::TestGetComputeLightBufferInfo(compute_program).m_Set, 8u);
    ASSERT_LT(dmRender::TestGetComputeLightBufferInfo(compute_program).m_Binding, 32u);
    ASSERT_EQ(32u, dmRender::TestGetComputeLightBufferInfo(compute_program).m_Capacity);

    dmGraphics::HProgram program = dmRender::GetComputeProgram(compute_program);
    ASSERT_NE((dmGraphics::HProgram)0, program);
    uint32_t program_type_count = 0;
    const dmGraphics::ShaderResourceTypeInfo* program_types = dmGraphics::TestGetShaderTypes(program, &program_type_count);
    ASSERT_NE((void*)0, program_types);

    const dmhash_t light_buffer_type = dmHashString64("LightBuffer");
    const dmhash_t lights_member = dmHashString64("lights");
    bool found_light_buffer = false;
    for (uint32_t i = 0; i < program_type_count; ++i)
    {
        const dmGraphics::ShaderResourceTypeInfo& type_info = program_types[i];
        if (type_info.m_NameHash == light_buffer_type)
        {
            found_light_buffer = true;
            for (uint32_t m = 0; m < type_info.m_MemberCount; ++m)
            {
                if (type_info.m_Members[m].m_NameHash == lights_member)
                {
                    ASSERT_EQ(32, type_info.m_Members[m].m_ElementCount);
                    break;
                }
            }
            break;
        }
    }
    ASSERT_TRUE(found_light_buffer);

    dmResource::Release(m_Factory, (void*) compute_res);
}

TEST_F(ShaderTest, ComputeLightBufferAbsent)
{
    dmGameSystem::ComputeResource* compute_res;
    dmResource::Result res = dmResource::Get(m_Factory, "/shader/valid.computec", (void**) &compute_res);
    ASSERT_EQ(dmResource::RESULT_OK, res);
    ASSERT_NE((void*)0, compute_res);

    dmRender::HComputeProgram compute_program = compute_res->m_Program;
    ASSERT_NE((void*)0, compute_program);
    ASSERT_FALSE(dmRender::TestGetComputeLightBufferInfo(compute_program).m_Enabled);

    dmResource::Release(m_Factory, (void*) compute_res);
}

#endif

// Shared geometry must survive another model's CPU access, reload and release.
TEST_F(ModelTest, SharedModelBuffers)
{
    dmGameSystem::ModelResource* first;
    dmGameSystem::ModelResource* second;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/valid.modelc", (void**)&first));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/empty_texture.modelc", (void**)&second));
    ASSERT_GT(first->m_Meshes.Size(), 0u);
    ASSERT_EQ(first->m_Meshes.Size(), second->m_Meshes.Size());
    ASSERT_EQ(&first->m_Model->m_MeshSet, first->m_RigScene->m_MeshSetRes->m_MeshSet);
    dmGameSystem::ModelResourceBuffers* buffers = first->m_Meshes[0].m_Buffers;
    ASSERT_EQ((uint32_t)(dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_NORMAL | dmGraphics::SEMANTIC_FLAG_TEXCOORD), buffers->m_SemanticFlags);
    ASSERT_EQ(buffers, second->m_Meshes[0].m_Buffers);
    ASSERT_EQ(0u, first->m_Meshes[0].m_Mesh->m_Positions.m_Count);
    ASSERT_EQ(0u, second->m_Meshes[0].m_Mesh->m_Positions.m_Count);
    ASSERT_NE(first->m_Meshes[0].m_Mesh, second->m_Meshes[0].m_Mesh);

    dmResource::HDescriptor descriptor;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetDescriptor(m_Factory, first->m_Model->m_Buffers, &descriptor));
    const uint32_t initial_size = dmResource::GetResourceSize(descriptor);

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::LoadModelMeshData(m_Factory, buffers, first->m_Meshes[0].m_Mesh));
    const uint32_t cpu_size = dmResource::GetResourceSize(descriptor);
    ASSERT_GT(cpu_size, initial_size);
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::LoadModelMeshData(m_Factory, buffers, second->m_Meshes[0].m_Mesh));
    ASSERT_EQ(cpu_size, dmResource::GetResourceSize(descriptor));
    const float* positions = second->m_Meshes[0].m_Mesh->m_Positions.m_Data;
    ASSERT_NE((const float*)0, positions);
    ASSERT_EQ(first->m_Meshes[0].m_Mesh->m_Positions.m_Data, positions);
    ASSERT_EQ(buffers->m_VertexCount * 3, second->m_Meshes[0].m_Mesh->m_Positions.m_Count);
    const float first_position = positions[0];
    const dmGraphics::HVertexBuffer vertex_buffer = buffers->m_VertexBuffer;
    const dmGraphics::HIndexBuffer index_buffer = buffers->m_IndexBuffer;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/model/valid.modelc", 0));
    ASSERT_EQ(buffers, first->m_Meshes[0].m_Buffers);
    ASSERT_EQ(vertex_buffer, second->m_Meshes[0].m_Buffers->m_VertexBuffer);
    ASSERT_EQ(index_buffer, second->m_Meshes[0].m_Buffers->m_IndexBuffer);
    ASSERT_EQ(positions, second->m_Meshes[0].m_Mesh->m_Positions.m_Data);
    dmResource::Release(m_Factory, first);
    ASSERT_EQ(first_position, positions[0]);
    ASSERT_GT(dmGraphics::GetVertexBufferSize(vertex_buffer), 0u);
    ASSERT_GT(dmGraphics::GetIndexBufferSize(index_buffer), 0u);
    dmResource::Release(m_Factory, second);
}

// Distinct mesh ranges must share GPU handles and recover CPU data at their own offsets.
TEST_F(ModelTest, SharedModelBufferRanges)
{
    dmGameSystem::ModelResource* model;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/several_meshes.modelc", (void**)&model));
    ASSERT_GT(model->m_Meshes.Size(), 1u);
    dmGameSystem::ModelResourceBuffers* first = model->m_Meshes[0].m_Buffers;
    bool different_range = false;
    const uint8_t* vertices = (const uint8_t*)dmGraphics::MapVertexBuffer(m_GraphicsContext, first->m_VertexBuffer, dmGraphics::BUFFER_ACCESS_READ_ONLY);
    for (uint32_t i = 0; i < model->m_Meshes.Size(); ++i)
    {
        dmGameSystem::MeshInfo& info = model->m_Meshes[i];
        ASSERT_EQ(first->m_VertexBuffer, info.m_Buffers->m_VertexBuffer);
        ASSERT_EQ(first->m_IndexBuffer, info.m_Buffers->m_IndexBuffer);
        different_range |= first->m_VertexBufferOffset != info.m_Buffers->m_VertexBufferOffset;
        ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::LoadModelMeshData(m_Factory, info.m_Buffers, info.m_Mesh));
        const dmRig::RigModelVertex* vertex = (const dmRig::RigModelVertex*)(vertices + info.m_Buffers->m_VertexBufferOffset);
        ASSERT_EQ(vertex->pos[0], info.m_Mesh->m_Positions[0]);
        ASSERT_EQ(vertex->pos[1], info.m_Mesh->m_Positions[1]);
        ASSERT_EQ(vertex->pos[2], info.m_Mesh->m_Positions[2]);
    }
    ASSERT_TRUE(different_range);
    dmGraphics::UnmapVertexBuffer(m_GraphicsContext, first->m_VertexBuffer);
    dmResource::Release(m_Factory, model);
}

// Local draws, with and without instancing, must address each shared geometry range.
TEST_F(ModelTest, SharedModelBufferDrawRanges)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/one_mesh_two_materials.goc", dmHashString64("/ranges"), 0, Point3(0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/one_mesh_two_materials.modelc", (void**)&resource));
    ASSERT_EQ(2u, resource->m_Meshes.Size());
    ASSERT_NE(resource->m_Meshes[0].m_Buffers->m_VertexBufferOffset, resource->m_Meshes[1].m_Buffers->m_VertexBufferOffset);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::HRenderContext context = m_RenderContext;
    for (uint32_t instanced = 0; instanced < 2; ++instanced)
    {
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        if (instanced)
        {
            shader.AddInput("instance_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        }
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
        dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        if (instanced)
        {
            dmGraphics::VertexAttribute attribute = {};
            attribute.m_NameHash = dmHashString64("instance_world");
            attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
            attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
            attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
            attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            Matrix4 identity = Matrix4::identity();
            attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
            attribute.m_Values.m_BinaryValues.m_Count = sizeof(identity);
            dmRender::SetMaterialProgramAttributes(material, &attribute, 1);
        }
        dmRender::TestSetMaterial(context, material);
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(resource->m_Meshes.Size(), dmRender::TestGetRenderObjectCount(context));
        for (uint32_t i = 0; i < resource->m_Meshes.Size(); ++i)
        {
            const dmGameSystem::ModelResourceBuffers* buffers = resource->m_Meshes[i].m_Buffers;
            bool found = false;
            for (uint32_t j = 0; j < dmRender::TestGetRenderObjectCount(context); ++j)
            {
                const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, j);
                if (ro.m_VertexBufferOffsets[0] != buffers->m_VertexBufferOffset)
                {
                    continue;
                }
                ASSERT_EQ(buffers->m_VertexBuffer, ro.m_VertexBuffers[0]);
                ASSERT_EQ(buffers->m_IndexBuffer, ro.m_IndexBuffer);
                ASSERT_EQ(buffers->m_IndexBufferOffset, ro.m_VertexStart);
                ASSERT_EQ(buffers->m_IndexCount, ro.m_VertexCount);
                ASSERT_EQ(instanced != 0, ro.m_VertexDeclarations[1] != 0);
                found = true;
            }
            ASSERT_TRUE(found);
        }
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::TestSetMaterial(context, 0);
        dmRender::DeleteMaterial(m_RenderContext, material);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }
    dmResource::Release(m_Factory, resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

struct PbrLegacyContextScope
{
    dmGraphics::HContext m_Context;
    uint32_t             m_Features;
    PbrLegacyContextScope(dmGraphics::HContext context)
    : m_Context(context), m_Features(dmGraphics::TestGetContextFeatures(context))
    {
        dmGraphics::TestSetContextFeatures(m_Context, m_Features & ~(1 << dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    }
    ~PbrLegacyContextScope()
    {
        dmGraphics::TestSetContextFeatures(m_Context, m_Features);
    }
};

class ModelBufferInstancingTest : public ModelTest
{
    public:
    void Run(bool use_pbr, bool different_pbr, bool render_override)
    {
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        shader.AddInput("instance_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
        dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRenderDDF::MaterialDesc::PbrParameters pbr = {};
        pbr.m_HasParameters = use_pbr;
        pbr.m_HasMetallicRoughness = use_pbr;
        dmRender::SetMaterialPBRParameters(material, &pbr);
        dmGraphics::VertexAttribute attribute = {};
        attribute.m_NameHash = dmHashString64("instance_world");
        attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
        attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
        attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
        attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
        Matrix4 identity = Matrix4::identity();
        attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
        attribute.m_Values.m_BinaryValues.m_Count = sizeof(identity);
        dmRender::SetMaterialProgramAttributes(material, &attribute, 1);
        dmhash_t tag = dmHashString64("model");
        dmRender::SetMaterialTags(material, 1, &tag);
        dmRender::HMaterial override_material = 0;
        if (render_override)
        {
            override_material = dmRender::NewMaterial(m_RenderContext, program);
            dmRender::SetMaterialVertexSpace(override_material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
            pbr.m_HasParameters = true;
            pbr.m_HasMetallicRoughness = true;
            dmRender::SetMaterialPBRParameters(override_material, &pbr);
            dmRender::SetMaterialProgramAttributes(override_material, &attribute, 1);
            dmRender::SetMaterialTags(override_material, 1, &tag);
        }

        dmGameSystem::ModelResource* first;
        dmGameSystem::ModelResource* second;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/valid.modelc", (void**)&first));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, different_pbr ? "/model/shared_model_tinted.modelc" : "/model/shared_model.modelc", (void**)&second));
        ASSERT_NE(first, second);
        ASSERT_NE(first->m_Meshes[0].m_Mesh, second->m_Meshes[0].m_Mesh);
        ASSERT_EQ(first->m_Meshes[0].m_Buffers, second->m_Meshes[0].m_Buffers);
        ASSERT_EQ(first->m_Materials[0].m_Material, second->m_Materials[0].m_Material);
        ASSERT_GT(first->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials.m_Count, 0u);
        ASSERT_GT(second->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials.m_Count, 0u);
        const Vector4 first_color = first->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials[0].m_Pbrmetallicroughness.m_Basecolorfactor;
        const Vector4 second_color = second->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials[0].m_Pbrmetallicroughness.m_Basecolorfactor;
        ASSERT_EQ(different_pbr, first_color.getX() != second_color.getX());
        dmRender::HMaterial saved = first->m_Materials[0].m_Material->m_Material;
        first->m_Materials[0].m_Material->m_Material = material;

        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        dmGameObject::HInstance instances[] = {
            Spawn(m_Factory, m_Collection, "/model/valid_model.goc", dmHashString64("/a"), 0, Point3(-1, 0, 0), Quat::identity(), Vector3(1)),
            Spawn(m_Factory, m_Collection, different_pbr ? "/model/shared_model_tinted.goc" : "/model/shared_model.goc", dmHashString64("/b"), 0, Point3(1, 0, 0), Quat::identity(), Vector3(1)),
        };
        ASSERT_NE((dmGameObject::HInstance)0, instances[0]);
        ASSERT_NE((dmGameObject::HInstance)0, instances[1]);
        dmRender::HRenderContext context = m_RenderContext;
        dmRender::TestSetMaterial(context, override_material);
        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            if (frame)
            {
                ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::LoadModelMeshData(m_Factory, first->m_Meshes[0].m_Buffers, first->m_Meshes[0].m_Mesh));
                ASSERT_GT(first->m_Meshes[0].m_Mesh->m_Positions.m_Count, 0u);
                ASSERT_EQ(0u, second->m_Meshes[0].m_Mesh->m_Positions.m_Count);
            }
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmRender::ClearRenderObjects(m_RenderContext);
            dmGraphics::ResetDrawCount();
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
            const uint32_t expected_batches = different_pbr ? 2 : 1;
            ASSERT_EQ(expected_batches, dmGraphics::GetDrawCount());
            ASSERT_EQ(expected_batches, dmRender::TestGetRenderObjectCount(context));
            bool found_first_color = false;
            bool found_second_color = false;
            for (uint32_t i = 0; i < dmRender::TestGetRenderObjectCount(context); ++i)
            {
                const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, i);
                ASSERT_EQ(different_pbr ? 1u : 2u, ro.m_InstanceCount);
                ASSERT_EQ(first->m_Meshes[0].m_Buffers->m_VertexBuffer, ro.m_VertexBuffers[0]);
                ASSERT_EQ(first->m_Meshes[0].m_Buffers->m_IndexBuffer, ro.m_IndexBuffer);
                if (use_pbr || render_override)
                {
                    Vector4* values;
                    uint32_t count;
                    ASSERT_TRUE(dmRender::GetNamedConstant(ro.m_ConstantBuffer, dmHashString64("pbrMetallicRoughness.baseColorFactor"), &values, &count));
                    ASSERT_EQ(1u, count);
                    found_first_color |= values[0].getX() == first_color.getX();
                    found_second_color |= values[0].getX() == second_color.getX();
                }
            }
            if (use_pbr || render_override)
            {
                ASSERT_TRUE(found_first_color);
                ASSERT_TRUE(found_second_color);
            }
            dmRender::ClearRenderObjects(m_RenderContext);
        }
        dmRender::TestSetMaterial(context, 0);
        ASSERT_TRUE(dmGameObject::Final(m_Collection));
        first->m_Materials[0].m_Material->m_Material = saved;
        dmResource::Release(m_Factory, first);
        dmResource::Release(m_Factory, second);
        if (override_material)
        {
            dmRender::DeleteMaterial(m_RenderContext, override_material);
        }
        dmRender::DeleteMaterial(m_RenderContext, material);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }
};

// Separate model resources must instance through shared geometry, including after CPU recovery.
TEST_F(ModelBufferInstancingTest, MatchingBindings)
{
    Run(false, false, false);
}

// Matching PBR values must allow separate model resources to share an instanced draw.
TEST_F(ModelBufferInstancingTest, MatchingPBRBindings)
{
    Run(true, false, false);
}

// Different PBR values must keep shared geometry in separate draws with their own colors.
TEST_F(ModelBufferInstancingTest, DifferentPBRBindings)
{
    Run(true, true, false);
}

// Render-script PBR overrides must preserve different source colors in separate instanced draws.
TEST_F(ModelBufferInstancingTest, DifferentPBRBindingsWithRenderOverride)
{
    Run(false, true, true);
}

// CPU skinning must recover integer bone indices and weights from GPU-ready vertices.
TEST_F(ModelTest, ModelBuffersSkinData)
{
    dmGameSystem::ModelResource* model;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/fox.modelc", (void**)&model));
    ASSERT_GT(model->m_Meshes.Size(), 0u);
    dmGameSystem::MeshInfo& info = model->m_Meshes[0];
    ASSERT_EQ(dmGameSystem::RIG_MODEL_VERTEX_FORMAT_SKINNED, info.m_Buffers->m_RigModelVertexFormat);
    ASSERT_EQ((uint32_t)(dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_TEXCOORD | dmGraphics::SEMANTIC_FLAG_BONE_WEIGHTS | dmGraphics::SEMANTIC_FLAG_BONE_INDICES), info.m_Buffers->m_SemanticFlags);
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::LoadModelMeshData(m_Factory, info.m_Buffers, info.m_Mesh));
    ASSERT_EQ(info.m_Buffers->m_VertexCount * 4, info.m_Mesh->m_BoneIndices.m_Count);
    ASSERT_EQ(info.m_Buffers->m_VertexCount * 4, info.m_Mesh->m_Weights.m_Count);
    const uint8_t* vertex_data = (const uint8_t*)dmGraphics::MapVertexBuffer(m_GraphicsContext, info.m_Buffers->m_VertexBuffer, dmGraphics::BUFFER_ACCESS_READ_ONLY);
    const dmRig::RigModelSkinnedVertex* vertices = (const dmRig::RigModelSkinnedVertex*)(vertex_data + info.m_Buffers->m_VertexBufferOffset);
    for (uint32_t v = 0; v < info.m_Buffers->m_VertexCount; ++v)
    {
        for (uint32_t c = 0; c < 4; ++c)
        {
            ASSERT_EQ((uint32_t)vertices[v].m_BoneIndices[c], info.m_Mesh->m_BoneIndices.m_Data[v * 4 + c]);
            ASSERT_EQ(vertices[v].m_BoneWeights[c], info.m_Mesh->m_Weights.m_Data[v * 4 + c]);
        }
    }
    dmGraphics::UnmapVertexBuffer(m_GraphicsContext, info.m_Buffers->m_VertexBuffer);
    dmResource::Release(m_Factory, model);
}

// Either GPU allocation can fail. The resource must remain unpublished and a subsequent load must succeed.
TEST_F(ModelTest, ModelBuffersCreationFailure)
{
    dmGameSystem::ModelResource* model;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/valid.modelc", (void**)&model));
    char path[dmResource::RESOURCE_PATH_MAX];
    dmStrlCpy(path, model->m_Model->m_Buffers, sizeof(path));
    dmResource::Release(m_Factory, model);

    void* buffers = 0;
    dmGraphics::TestSetBufferCreationFailures(m_GraphicsContext, true, false);
    EXPECT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, dmResource::Get(m_Factory, path, &buffers));
    EXPECT_EQ((void*)0, buffers);
    dmGraphics::TestSetBufferCreationFailures(m_GraphicsContext, false, true);
    EXPECT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, dmResource::Get(m_Factory, path, &buffers));
    EXPECT_EQ((void*)0, buffers);
    dmGraphics::TestSetBufferCreationFailures(m_GraphicsContext, false, false);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, &buffers));
    dmResource::Release(m_Factory, buffers);
}

// Invalid magic, malformed offsets, unsupported versions and truncated geometry must fail before upload.
TEST_F(ModelTest, ModelBuffersValidation)
{
    dmGameSystem::ModelResource* model;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/valid.modelc", (void**)&model));
    void* bytes;
    uint32_t size;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, model->m_Model->m_Buffers, &bytes, &size));
    ASSERT_EQ(0, memcmp(bytes, "DMMB", 4));
    void* preload = 0;
    dmResource::ResourcePreloadParams params = {};
    params.m_Buffer = bytes;
    params.m_BufferSize = size;
    params.m_PreloadData = &preload;
    const uint32_t offsets[] = { 0, 1, 2, 3, 4, 8, 20, 28, 36 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(offsets); ++i)
    {
        uint8_t* value = (uint8_t*)bytes + offsets[i];
        const uint8_t saved = *value;
        *value ^= 0xff;
        ASSERT_EQ(dmResource::RESULT_INVALID_DATA, dmGameSystem::ResModelBuffersPreload(&params));
        ASSERT_EQ((void*)0, preload);
        *value = saved;
    }
    params.m_BufferSize = size - 1;
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, dmGameSystem::ResModelBuffersPreload(&params));
    params.m_BufferSize = 4;
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, dmGameSystem::ResModelBuffersPreload(&params));
    free(bytes);
    dmResource::Release(m_Factory, model);
}

// Guards retained model registration across unchanged frames, component
// disable/enable, resource reload replacement, and component destruction.
TEST_F(ModelTest, RetainedRenderItems)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/retained"), 0, Point3(3, 4, 5), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    dmRender::HRenderItem item = ((uint64_t)dmRender::TestGetPersistentRenderItem(context, 0).m_Generation << 32);
    uint64_t              user_data = dmRender::TestGetRenderListEntry(context, 0).m_UserData;
    ASSERT_EQ(3.0f, dmRender::TestGetRenderListEntry(context, 0).m_WorldPosition.getX());
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ((uint32_t)(item >> 32), dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    ASSERT_EQ(user_data, dmRender::TestGetRenderListEntry(context, 0).m_UserData);

    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmHashString64("/retained");
    receiver.m_Fragment = dmHashString64("model");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameObjectDDF::Disable::m_DDFDescriptor, 0, 0, 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmRender::TestGetPersistentRenderItem(context, 0).m_Alive);
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(context, 0).m_Enabled);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameObjectDDF::Enable::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameObjectDDF::Enable::m_DDFDescriptor, 0, 0, 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ((uint32_t)(item >> 32), dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/model/dynamic_vertex_attributes.modelc", 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_NE((uint32_t)(item >> 32), dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    ASSERT_FALSE(dmRender::Enable(m_RenderContext, item, true));
    ASSERT_EQ(3.0f, dmRender::TestGetRenderListEntry(context, 0).m_WorldPosition.getX());

    dmGameObject::Delete(m_Collection, instance, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(context, 0).m_Alive);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

static void ReloadMaterialTag(dmResource::HFactory factory, const char* path, const char* tag)
{
    void*    bytes = 0;
    uint32_t size = 0;
    ASSERT_EQ(RESOURCE_RESULT_OK, ResourceGetRaw(factory, path, &bytes, &size));
    dmRenderDDF::MaterialDesc* original = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage<dmRenderDDF::MaterialDesc>(bytes, size, &original));
    free(bytes);
    dmRenderDDF::MaterialDesc replacement = *original;
    const char*               tags[] = { tag };
    replacement.m_Tags.m_Data = tags;
    replacement.m_Tags.m_Count = 1;
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmRenderDDF::MaterialDesc::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    dmDDF::FreeMessage(original);
}

// Material reload and mesh toggles must refresh retained model state without
// a component render scan, including toggles between update and rendering.
TEST_F(ModelTest, RetainedMaterialReload)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/retained"), 0, Point3(0, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    uint32_t                 generation = dmRender::TestGetPersistentRenderItem(context, 0).m_Generation;
    uint32_t                 tag_key = dmRender::TestGetRenderListEntry(context, 0).m_TagListKey;
    ReloadMaterialTag(m_Factory, "/model/dynamic_vertex_attributes.materialc", "retained_reload");
    ASSERT_NE(tag_key, dmRender::TestGetRenderListEntry(context, 0).m_TagListKey);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(generation, dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    ASSERT_NE(tag_key, dmRender::TestGetRenderListEntry(context, 0).m_TagListKey);
    dmhash_t tag = dmHashString64("retained_reload");
    ASSERT_EQ(dmRender::RegisterMaterialTagList(m_RenderContext, 1, &tag), dmRender::TestGetRenderListEntry(context, 0).m_TagListKey);
    dmGameObject::HComponent      component;
    dmGameObject::HComponentWorld world;
    uint32_t                      type;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &type, &component, &world));
    dmhash_t mesh_id;
    Vector3  min, max;
    dmGameSystem::CompModelGetMeshAABB((dmGameSystem::ModelComponent*)component, 0, &mesh_id, &min, &max);
    ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)world, (dmGameSystem::ModelComponent*)component, mesh_id, false));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)world, (dmGameSystem::ModelComponent*)component, mesh_id, true));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Material reload must refresh retained sprite tags through the component's
// change path while preserving its registration and draw eligibility.
TEST_F(SpriteTest, RetainedMaterialReload)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/sprite/textureless.goc", dmHashString64("/retained"), 0, Point3(0, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    uint32_t                 generation = dmRender::TestGetPersistentRenderItem(context, 0).m_Generation;
    ReloadMaterialTag(m_Factory, "/sprite/textureless.materialc", "retained_reload");
    dmhash_t tag = dmHashString64("retained_reload");
    ASSERT_EQ(dmRender::RegisterMaterialTagList(m_RenderContext, 1, &tag), dmRender::TestGetRenderListEntry(context, 0).m_TagListKey);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(generation, dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ(dmRender::RegisterMaterialTagList(m_RenderContext, 1, &tag), dmRender::TestGetRenderListEntry(context, 0).m_TagListKey);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Guards model OBB visibility against an unchanged frustum as the game object
// moves, including the component's local offset, without replacing its handle.
TEST_F(ModelTest, RetainedRenderItemVisibility)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes_offset.goc", dmHashString64("/retained"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    uint32_t                 generation = dmRender::TestGetPersistentRenderItem(context, 0).m_Generation;
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        dmGameObject::SetPosition(instance, Point3(frame == 1 ? 10000 : 0, 0, 0));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::RenderListBegin(m_RenderContext);
        ASSERT_TRUE(dmGameObject::Render(m_Collection));
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(frame == 1 ? 0u : 1u, dmRender::TestGetSortedRenderListCount(context));
        ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
        ASSERT_EQ(generation, dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A disabled identity mesh may hold an older matrix; it must not make the
// enabled meshes skip an update when their game object returns to that matrix.
TEST_F(ModelTest, RetainedTransformsWithDisabledIdentityMesh)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/several_meshes.modelc", (void**)&resource));
    ASSERT_EQ(3u, resource->m_Meshes.Size());
    dmTransform::Transform saved_local[3];
    for (uint32_t i = 0; i < resource->m_Meshes.Size(); ++i)
    {
        saved_local[i] = resource->m_Meshes[i].m_Model->m_Local;
        resource->m_Meshes[i].m_Model->m_Local.SetIdentity();
    }
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/retained_transform_cache.goc", dmHashString64("/retained"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    uint32_t type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &type, &component, &world));
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    const dmhash_t mesh_id = resource->m_Meshes[0].m_Model->m_Id;
    const float positions[] = { 0, 5, 0, 0, 7 };
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(positions); ++frame)
    {
        if (frame == 1)
            ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)world, (dmGameSystem::ModelComponent*)component, mesh_id, false));
        dmGameObject::SetPosition(instance, Point3(positions[frame], 0, 0));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        if (frame == 4)
            ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)world, (dmGameSystem::ModelComponent*)component, mesh_id, true));
        RenderCollection(m_RenderContext, m_Collection);
        ASSERT_EQ(frame > 0 && frame < 4 ? 2u : 3u, dmRender::TestGetSortedRenderListCount(context));
        for (uint32_t i = 0; i < dmRender::TestGetSortedRenderListCount(context); ++i)
        {
            const dmRender::RenderListEntry& entry = dmRender::TestGetRenderListEntry(context, dmRender::TestGetSortedRenderListEntry(context, i));
            ASSERT_NEAR(positions[frame], entry.m_WorldPosition.getX(), EPSILON);
        }
    }
    dmGameObject::Delete(m_Collection, instance, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    for (uint32_t i = 0; i < resource->m_Meshes.Size(); ++i)
        resource->m_Meshes[i].m_Model->m_Local = saved_local[i];
    dmResource::Release(m_Factory, resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A rigid attachment follows its parent bone. Applying the same pose to a
// skinned mesh here would transform it twice when the shader applies skinning.
TEST_F(ModelTest, RigidAndSkinnedMeshBoneTransforms)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameSystem::ModelResource* fox;
    dmGameSystem::ModelResource* attachment;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/fox.modelc", (void**)&fox));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&attachment));
    ASSERT_EQ(1u, fox->m_Meshes.Size());
    ASSERT_EQ(1u, attachment->m_Meshes.Size());

    // Put both meshes under the same animated node.
    dmGameSystem::MeshInfo rigid = attachment->m_Meshes[0];
    rigid.m_Model = fox->m_Meshes[0].m_Model;
    const dmhash_t saved_bone_id = rigid.m_Model->m_BoneId;
    rigid.m_Model->m_BoneId = dmHashString64("b_Spine01_02");
    const uint32_t* bone_index = fox->m_RigScene->m_SkeletonRes->m_BoneIndices.Get(rigid.m_Model->m_BoneId);
    ASSERT_NE((const uint32_t*)0, bone_index);
    fox->m_Meshes.OffsetCapacity(1);
    fox->m_Meshes.Push(rigid);

    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/benchmark_animated.goc", dmHashString64("/fox"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    uint32_t                 type;
    dmGameObject::HComponent component;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &type, &component, 0));
    dmGameObject::HInstance bone = dmGameSystem::CompModelGetNodeInstance((dmGameSystem::HModelComponent)component, *bone_index);
    ASSERT_NE((dmGameObject::HInstance)0, bone);
    const Matrix4 local = dmTransform::ToMatrix4(rigid.m_Model->m_Local);
    const Matrix4 expected[] = { dmGameObject::GetWorldMatrix(instance) * local, dmGameObject::GetWorldMatrix(bone) * local };
    ASSERT_EQ(2u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(expected); ++i)
    {
        const Matrix4 actual = dmRender::TestGetPersistentRenderItem(m_RenderContext, i).m_WorldTransform;
        for (uint32_t column = 0; column < 4; ++column)
        {
            // Bone game objects compose matrices while the rig composes transforms.
            EXPECT_NEAR(0.0f, length(expected[i].getCol(column) - actual.getCol(column)), 0.001f);
        }
    }

    dmGameObject::Delete(m_Collection, instance, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    fox->m_Meshes.Pop();
    rigid.m_Model->m_BoneId = saved_bone_id;
    dmResource::Release(m_Factory, attachment);
    dmResource::Release(m_Factory, fox);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, GetAABB)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, PlayAnim)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_anim.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "play_anim_done", 5));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies opaque handles, deferred destruction, validation, completion identity, replacement and cancellation.
TEST_F(ModelTest, AnimationLayers)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_animation_layers.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "animation_layers_done", 5));
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState, "assert(animation_layer_callbacks.teardown_base and animation_layer_callbacks.teardown_layer)"));
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState, "collectgarbage('collect'); assert(next(animation_layer_callbacks) == nil)"));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies handles survive Lua collection and context teardown cleans up definitions left without explicit destruction.
TEST_F(ModelTest, AnimationLayerContextLifetime)
{
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState,
                          "local layers = {}\n"
                          "for i = 1, 64 do\n"
                          "    layers[i] = model.animation_layer('context_layer_' .. i, { order = i, bones = { 'spine' } })\n"
                          "    assert(type(layers[i]) == 'number')\n"
                          "end\n"
                          "collectgarbage('collect')\n"
                          "for i = 1, 64, 2 do\n"
                          "    model.destroy_animation_layer(layers[i])\n"
                          "    assert(not pcall(model.destroy_animation_layer, layers[i]))\n"
                          "end\n"));
    // The remaining definitions have no Lua owner and must be released by the fixture's context finalization.
}

// Verifies 32-bit handle validation, slot reuse and access from Lua coroutines.
TEST_F(ModelTest, AnimationLayerOpaqueHandles)
{
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState,
                          "local old = model.animation_layer('old', { order = 1 })\n"
                          "assert(type(old) == 'number' and old == math.floor(old) and old < 4294967295)\n"
                          "model.destroy_animation_layer(old)\n"
                          "local current = model.animation_layer('current', { order = 1 })\n"
                          "assert(current ~= old and current % 65536 == old % 65536)\n"
                          "local ok, err = pcall(model.destroy_animation_layer, old)\n"
                          "assert(not ok and string.find(err, tostring(old), 1, true), err)\n"
                          "for _, invalid in ipairs({ 0, -1, 1.5, math.huge, 0/0, 65535, 131071, 4294967294, 4294967295, 4294967296, '65536', false, {} }) do\n"
                          "    assert(not pcall(model.destroy_animation_layer, invalid))\n"
                          "end\n"
                          "for _, invalid in ipairs({ -1, 1.5, 65535, 4294967296 }) do\n"
                          "    local ok, err = pcall(model.destroy_animation_layer, invalid)\n"
                          "    assert(not ok and string.find(err, tostring(invalid), 1, true), err)\n"
                          "end\n"
                          "local thread = coroutine.create(function()\n"
                          "    model.destroy_animation_layer(current)\n"
                          "    return model.animation_layer('coroutine', { order = 1 })\n"
                          "end)\n"
                          "local ok, handle = coroutine.resume(thread)\n"
                          "assert(ok, handle)\n"
                          "model.destroy_animation_layer(handle)\n"
                          "assert(not pcall(model.destroy_animation_layer, current))\n"));
}

// Verifies finalization invalidates handles without resetting versions on the same Lua state.
TEST_F(ModelTest, AnimationLayerContextRestart)
{
    lua_State* L = m_Scriptlibcontext.m_LuaState;
    ASSERT_TRUE(RunString(L, "old_layer = model.animation_layer('old', { order = 1 })"));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Finalize(&m_Params));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Initialize(&m_Params));
    ASSERT_TRUE(RunString(L,
                          "local current = model.animation_layer('current', { order = 1 })\n"
                          "assert(current ~= old_layer and current % 65536 == old_layer % 65536)\n"
                          "assert(not pcall(model.destroy_animation_layer, old_layer))\n"
                          "model.destroy_animation_layer(current)\n"));
}

// Verifies resource reload releases active layer and base callbacks before recreating the rig.
TEST_F(ModelTest, AnimationLayersReload)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_animation_layers.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "animation_layers_done", 5));
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState, "assert(animation_layer_callbacks.teardown_base and animation_layer_callbacks.teardown_layer)"));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/model/fox.modelc", 0));
    ASSERT_TRUE(RunString(m_Scriptlibcontext.m_LuaState, "collectgarbage('collect'); assert(next(animation_layer_callbacks) == nil)"));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, PlayAnimMessage)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_anim_message.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "play_anim_message_done", 5));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

struct ModelAnimationCallbackCounts
{
    uint32_t m_Completed;
    uint32_t m_Destroyed;
};

static void CountModelAnimationCompletion(void* context, dmRig::RigEventType event_type, void*)
{
    if (event_type == dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        ++((ModelAnimationCallbackCounts*)context)->m_Completed;
    }
}

static void CountModelAnimationCallbackDestruction(void* context)
{
    ++((ModelAnimationCallbackCounts*)context)->m_Destroyed;
}

static void PlayModelAnimationOnce(dmGameObject::HInstance instance, ModelAnimationCallbackCounts* counts)
{
    uint32_t                      type;
    dmGameObject::HComponentWorld world;
    dmGameObject::HComponent      component;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &type, &component, &world));

    // Start at the end so the next rig update delivers the completion event.
    ASSERT_EQ(dmRig::RESULT_OK, dmGameSystem::CompModelPlayAnimation((dmGameSystem::HModelWorld)world, (dmGameSystem::HModelComponent)component,
                                                                     dmHashString64("Run"), dmRig::PLAYBACK_ONCE_FORWARD, 0.0f, 1.0f, 1.0f,
                                                                     CountModelAnimationCompletion, counts, 0, CountModelAnimationCallbackDestruction, 0));
}

// Deleting a model must release only its own pending callback and overrides.
// The surviving model and the replacement must each receive their own completion.
TEST_F(ModelTest, CallbackAndOverrideOwnershipOnDelete)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* prototype = "/model/benchmark_animated.goc";
    dmGameObject::HInstance original = Spawn(m_Factory, m_Collection, prototype, dmHashString64("/original"));
    ASSERT_NE((dmGameObject::HInstance)0, original);
    dmGameObject::HInstance survivor = Spawn(m_Factory, m_Collection, prototype, dmHashString64("/survivor"));
    ASSERT_NE((dmGameObject::HInstance)0, survivor);

    const dmhash_t model = dmHashString64("model");
    struct
    {
        dmhash_t    m_Property;
        const char* m_Path;
        dmhash_t    m_Default;
        void*       m_Resource;
    } overrides[] = {
        { dmHashString64("material"), "/model/pose_only.materialc", 0, 0 },
        { dmHashString64("texture0"), "/model/texture_valid_png.texturec", 0, 0 },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(overrides); ++i)
    {
        const dmhash_t property = overrides[i].m_Property;
        const dmhash_t value = dmHashString64(overrides[i].m_Path);
        overrides[i].m_Default = GetHashProperty(original, model, property);
        ASSERT_NE(overrides[i].m_Default, value);
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, overrides[i].m_Path, &overrides[i].m_Resource));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(original, model, property, value));
        ASSERT_EQ(value, GetHashProperty(original, model, property));
    }

    ModelAnimationCallbackCounts pending = {};
    ModelAnimationCallbackCounts surviving = {};
    PlayModelAnimationOnce(original, &pending);
    PlayModelAnimationOnce(survivor, &surviving);
    ASSERT_EQ(0u, pending.m_Destroyed);

    dmGameObject::Delete(m_Collection, original, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(0u, pending.m_Completed);
    ASSERT_EQ(1u, pending.m_Destroyed);
    ASSERT_EQ(0u, surviving.m_Destroyed);

    dmGameObject::HInstance replacement = Spawn(m_Factory, m_Collection, prototype, dmHashString64("/replacement"));
    ASSERT_NE((dmGameObject::HInstance)0, replacement);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(overrides); ++i)
    {
        const dmhash_t value = GetHashProperty(replacement, model, overrides[i].m_Property);
        EXPECT_EQ(overrides[i].m_Default, value);
        EXPECT_EQ(1u, dmResource::GetRefCount(m_Factory, overrides[i].m_Resource));
        dmResource::Release(m_Factory, overrides[i].m_Resource);
    }

    ModelAnimationCallbackCounts active = {};
    PlayModelAnimationOnce(replacement, &active);
    ASSERT_EQ(0u, active.m_Completed);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(1u, surviving.m_Completed);
    ASSERT_EQ(1u, surviving.m_Destroyed);
    ASSERT_EQ(1u, active.m_Completed);
    ASSERT_EQ(1u, active.m_Destroyed);
    ASSERT_EQ(0u, pending.m_Completed);
    ASSERT_EQ(1u, pending.m_Destroyed);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, PlayAnimMissingAnimation)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_anim_missing.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "play_anim_missing_done", 5));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, BlendWeightsScript)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/script_model_blend_weights.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "blend_weights_script_done", 5));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A single mesh with multiple materials that have different coordinate spaces
// should generate the corresponding batch types. In this case the .gltf file
// has two sub-meshes (RenderItems) with one world space material and one
// local space material. Hence there should be one of each batch rendered.
TEST_F(ModelTest, MultiMaterialVertexSpaceRenderBatching)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/one_mesh_two_materials.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void*    model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    uint8_t world_batch_count;
    uint8_t local_batch_count;
    uint8_t local_instanced_batch_count;
    dmGameSystem::GetModelWorldRenderBatchStats(model_world, &world_batch_count, &local_batch_count, &local_instanced_batch_count);
    ASSERT_EQ(1, world_batch_count);
    ASSERT_EQ(1, local_batch_count);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// World-space geometry must use the complete late-update transform, including
// component and mesh offsets, when the game object moves between frames.
// Also cover meshes first shown or re-enabled after late update.
TEST_F(ModelTest, WorldSpaceVertexTransforms)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&resource));
    ASSERT_EQ(1u, resource->m_Meshes.Size());
    dmGameSystem::MeshInfo& mesh_info = resource->m_Meshes[0];
    dmRigDDF::Mesh* mesh = mesh_info.m_Mesh;
    const dmTransform::Transform saved_local = mesh_info.m_Model->m_Local;

    TestShaderDesc shader("void main() {}");
    shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
    dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    dmRender::TestSetMaterial(render_context, material);

    const char* prototypes[] = { "/model/static_vertex_attributes.goc", "/model/static_vertex_attributes_offset.goc" };
    for (uint32_t variant = 0; variant < DM_ARRAY_SIZE(prototypes); ++variant)
    {
        mesh_info.m_Model->m_Local = variant == 0 ? dmTransform::Transform(Vector3(0, 0, 0), Quat::identity(), 1.0f) : dmTransform::Transform(Vector3(4, -3, 2), Quat::rotationZ(0.4f), 2.0f);
        dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, prototypes[variant], dmHashString64("/model"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4));
        ASSERT_NE((dmGameObject::HInstance)0, instance);
        uint32_t model_type;
        dmGameObject::HComponent model_component;
        dmGameObject::HComponentWorld model_world;
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &model_type, &model_component, &model_world));
        for (uint32_t frame = 0; frame < 3; ++frame)
        {
            const bool late_enable = frame != 1;
            if (late_enable)
                ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)model_world, (dmGameSystem::ModelComponent*)model_component, mesh_info.m_Model->m_Id, false));
            dmGameObject::SetPosition(instance, Point3(-3.0f + frame * 5.0f, 2, 1));
            dmRender::ClearRenderObjects(m_RenderContext);
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            if (late_enable)
                ASSERT_TRUE(dmGameSystem::CompModelSetMeshEnabled((dmGameSystem::ModelWorld*)model_world, (dmGameSystem::ModelComponent*)model_component, mesh_info.m_Model->m_Id, true));
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_NONE));
            ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(render_context));
            const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(render_context, 0);
            ASSERT_EQ(mesh_info.m_Buffers->m_IndexCount, ro.m_VertexCount);
            ASSERT_GT(ro.m_VertexCount, 0u);

            Matrix4 expected_world = dmGameObject::GetWorldMatrix(instance);
            if (variant != 0)
                expected_world *= Matrix4::translation(Vector3(1, 2, 3));
            expected_world *= dmTransform::ToMatrix4(mesh_info.m_Model->m_Local);

            const uint32_t stride = dmGraphics::GetVertexDeclarationStride(ro.m_VertexDeclarations[0]);
            const uint32_t position_offset = dmGraphics::GetVertexStreamOffset(ro.m_VertexDeclarations[0], dmHashString64("position"));
            ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, position_offset);
            const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[0], dmGraphics::BUFFER_ACCESS_READ_ONLY);
            for (uint32_t vertex = 0; vertex < ro.m_VertexCount; ++vertex)
            {
                const uint32_t index = mesh->m_IndicesFormat == dmRigDDF::INDEXBUFFER_FORMAT_32 ? ((const uint32_t*)mesh->m_Indices.m_Data)[vertex] : ((const uint16_t*)mesh->m_Indices.m_Data)[vertex];
                const float* position = &mesh->m_Positions.m_Data[index * 3];
                const Vector4 expected = expected_world * Point3(position[0], position[1], position[2]);
                const char* actual = data + (ro.m_VertexStart + vertex) * stride + position_offset;
                for (uint32_t axis = 0; axis < 3; ++axis)
                    ASSERT_NEAR(expected.getElem(axis), ReadUnalignedFloat(actual + axis * sizeof(float)), EPSILON);
            }
            dmGraphics::UnmapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[0]);
        }
        dmGameObject::Delete(m_Collection, instance, false);
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }
    mesh_info.m_Model->m_Local = saved_local;
    dmRender::TestSetMaterial(render_context, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmRender::DeleteMaterial(m_RenderContext, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmResource::Release(m_Factory, resource);
}

// Model dispatch owns vertex-buffer limits, including expanded indices, culled
// items and repeated draws that switch between instanced and CPU geometry.
TEST_F(ModelTest, WorldSpaceBatchPartitions)
{
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&resource));
    ASSERT_EQ(1u, resource->m_Meshes.Size());
    uint32_t vertices_per_model = resource->m_Meshes[0].m_Buffers->m_IndexCount;
    uint32_t max_vertices = dmGraphics::GetMaxElementsVertices(m_GraphicsContext);
    ASSERT_GT(vertices_per_model, resource->m_Meshes[0].m_Buffers->m_VertexCount);
    uint32_t population = max_vertices / vertices_per_model + 1;
    m_ModelContext.m_MaxModelCount = population;
    dmGameObject::HCollection collection = dmGameObject::NewCollection("model_partitions", m_Factory, m_Register, population, 0);
    ASSERT_NE((dmGameObject::HCollection)0, collection);
    ASSERT_TRUE(dmGameObject::Init(collection));

    TestShaderDesc shader("void main() {}");
    shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
    shader.AddInput("mtx_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial  instanced = dmRender::NewMaterial(m_RenderContext, program);
    dmRender::HMaterial  cpu = dmRender::NewMaterial(m_RenderContext, program);
    dmRender::SetMaterialVertexSpace(instanced, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
    dmRender::SetMaterialVertexSpace(cpu, dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
    dmRender::SetMaterialTags(instanced, 0, 0);
    dmRender::SetMaterialTags(cpu, 0, 0);
    dmGraphics::VertexAttribute attribute = {};
    attribute.m_NameHash = dmHashString64("mtx_world");
    attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
    attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
    attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
    Matrix4 identity = Matrix4::identity();
    attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
    attribute.m_Values.m_BinaryValues.m_Count = sizeof(identity);
    dmRender::SetMaterialProgramAttributes(instanced, &attribute, 1);
    dmRender::HMaterial original_material = resource->m_Materials[0].m_Material->m_Material;
    resource->m_Materials[0].m_Material->m_Material = instanced;
    dmGameObject::HComponentWorld world = 0;
    for (uint32_t i = 0; i < population; ++i)
    {
        char id[32];
        dmSnPrintf(id, sizeof(id), "/model_%u", i);
        Point3                  position(i + 1 == population ? 100 : 0, 0, 0);
        dmGameObject::HInstance instance = Spawn(m_Factory, collection, "/model/static_vertex_attributes.goc", dmHashString64(id), 0, position, Quat::identity(), Vector3(1));
        ASSERT_NE((dmGameObject::HInstance)0, instance);
        if (i == 0)
        {
            dmGameObject::HComponent component;
            uint32_t                 type;
            ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, dmHashString64("model"), &type, &component, &world));
        }
    }
    ASSERT_TRUE(dmGameObject::Update(collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(collection));
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    bool                     multi_buffering = dmRender::TestGetMultiBufferingRequired(context);
    dmRender::TestSetMultiBufferingRequired(context, 1);
    dmRender::FrustumOptions frustum;
    frustum.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    frustum.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmGraphics::HVertexBuffer first_cpu_buffer = 0;
    for (uint32_t pass = 0; pass < 5; ++pass)
    {
        bool use_cpu = pass != 0 && pass != 4;
        bool cull = pass == 2;
        dmRender::TestSetMaterial(context, use_cpu ? cpu : 0);
        dmRender::ClearRenderObjects(m_RenderContext);
        dmGraphics::ResetDrawCount();
        dmRender::RenderListBegin(m_RenderContext);
        ASSERT_TRUE(dmGameObject::Render(collection));
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, cull ? &frustum : 0, dmRender::SORT_FRONT_TO_BACK));
        uint32_t expected_draws = use_cpu && !cull ? 2 : 1;
        ASSERT_EQ(expected_draws, dmGraphics::GetDrawCount());
        ASSERT_EQ(population - (cull ? 1 : 0), dmRender::TestGetSortedRenderListCount(context));
        uint32_t rendered_vertices = 0;
        for (uint32_t i = 0; i < dmRender::TestGetRenderObjectCount(context); ++i)
        {
            const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, i);
            ASSERT_LE(ro.m_VertexCount, max_vertices);
            rendered_vertices += ro.m_VertexCount * dmMath::Max(1u, ro.m_InstanceCount);
            if (use_cpu)
            {
                ASSERT_LE(ro.m_InstanceCount, 1u);
                uint32_t stride = dmGraphics::GetVertexDeclarationStride(ro.m_VertexDeclarations[0]);
                ASSERT_LE(dmGraphics::GetVertexBufferSize(ro.m_VertexBuffers[0]) / stride, max_vertices);
            }
        }
        ASSERT_EQ((population - (cull ? 1 : 0)) * vertices_per_model, rendered_vertices);
        if (pass == 1)
        {
            first_cpu_buffer = dmRender::TestGetRenderObject(context, 0)->m_VertexBuffers[0];
        }
        if (pass == 3)
        {
            ASSERT_NE(first_cpu_buffer, dmRender::TestGetRenderObject(context, 0)->m_VertexBuffers[0]);
        }
        uint8_t world_batches, local_batches, instanced_batches;
        dmGameSystem::GetModelWorldRenderBatchStats(world, &world_batches, &local_batches, &instanced_batches);
        ASSERT_EQ(use_cpu ? expected_draws : 0, world_batches);
        ASSERT_EQ(0u, local_batches);
        ASSERT_EQ(use_cpu ? 0u : 1u, instanced_batches);
    }
    dmRender::TestSetMaterial(context, 0);
    dmRender::TestSetMultiBufferingRequired(context, multi_buffering);
    ASSERT_TRUE(dmGameObject::Final(collection));
    dmGameObject::DeleteCollection(collection);
    dmGameObject::PostUpdate(m_Register);
    resource->m_Materials[0].m_Material->m_Material = original_material;
    dmResource::Release(m_Factory, resource);
    dmRender::DeleteMaterial(m_RenderContext, instanced);
    dmRender::DeleteMaterial(m_RenderContext, cpu);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Texture overrides in every slot must split model batches, while matching
// overrides must batch together; guards against hashing a pointer count as bytes.
TEST_F(ModelTest, TextureOverridesSplitBatchKeys)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* texture_path = "/model/texture_valid_png.texturec";
    void* texture_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, texture_path, &texture_resource));
    dmGameObject::HInstance instances[] = {
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/a")),
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/b")),
    };
    ASSERT_NE((dmGameObject::HInstance)0, instances[0]);
    ASSERT_NE((dmGameObject::HInstance)0, instances[1]);
    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar texture(dmHashString64(texture_path));
    for (uint32_t slot = 0; slot < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++slot)
    {
        char property[32];
        dmSnPrintf(property, sizeof(property), "texture%u", slot);
        for (uint32_t instance = 0; instance < 2; ++instance)
        {
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[instance], dmHashString64("model"), dmHashString64(property), options, texture));
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(2u, dmRender::TestGetRenderListCount(render_context));
            uint32_t first_key = dmRender::TestGetRenderListEntry(render_context, 0).m_BatchKey;
            uint32_t second_key = dmRender::TestGetRenderListEntry(render_context, 1).m_BatchKey;
            if (instance == 0)
                ASSERT_NE(first_key, second_key);
            else
                ASSERT_EQ(first_key, second_key);
        }
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, texture_resource);
}

// Missing source streams use attribute defaults without CPU recovery; available streams recover their source data.
TEST_F(ModelTest, AttributeSemanticAvailability)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/semantics"), 0, Point3(0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);

    dmGameSystem::ModelResource* model;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&model));
    ASSERT_EQ(1u, model->m_Meshes.Size());
    dmRigDDF::Mesh* mesh = model->m_Meshes[0].m_Mesh;
    ASSERT_EQ(0u, mesh->m_Positions.m_Count);
    ASSERT_EQ(0u, model->m_Meshes[0].m_Buffers->m_SemanticFlags & dmGraphics::SEMANTIC_FLAG_COLOR);

    dmRender::HMaterial materials[2];
    dmGraphics::HProgram programs[2];
    const float default_color[] = { 1, 0, 0, 1 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        shader.AddInput("custom_color", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        programs[i] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        materials[i] = dmRender::NewMaterial(m_RenderContext, programs[i]);
        dmRender::SetMaterialVertexSpace(materials[i], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmGraphics::VertexAttribute attribute = {};
        attribute.m_NameHash = dmHashString64("custom_color");
        attribute.m_SemanticType = i == 0 ? dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR : dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION;
        attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
        attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
        attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
        attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)default_color;
        attribute.m_Values.m_BinaryValues.m_Count = sizeof(default_color);
        dmRender::SetMaterialProgramAttributes(materials[i], &attribute, 1);
    }

    dmRender::HRenderContext context = m_RenderContext;
    void* model_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc")));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        dmRender::TestSetMaterial(context, materials[i]);
        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            RenderCollection(m_RenderContext, m_Collection);
            ASSERT_EQ(i == 0 ? 0u : model->m_Meshes[0].m_Buffers->m_VertexCount * 3, mesh->m_Positions.m_Count);
            dmRender::BufferedRenderBuffer* buffer;
            dmGameSystem::GetModelWorldInstanceRenderBuffer(model_world, &buffer);
            ASSERT_EQ(sizeof(default_color), dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(buffer, 0)));
            const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, dmRender::TestGetBufferedBuffer(buffer, 0), dmGraphics::BUFFER_ACCESS_READ_ONLY);
            for (uint32_t element = 0; element < 4; ++element)
            {
                float expected = i == 0 ? default_color[element] : (element < 3 ? mesh->m_Positions[element] : 1.0f);
                ASSERT_NEAR(expected, ReadUnalignedFloat(data + element * sizeof(float)), EPSILON);
            }
            dmGraphics::UnmapVertexBuffer(m_GraphicsContext, dmRender::TestGetBufferedBuffer(buffer, 0));
        }
    }

    dmRender::TestSetMaterial(context, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, model);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        dmRender::DeleteMaterial(m_RenderContext, materials[i]);
        dmGraphics::DeleteProgram(m_GraphicsContext, programs[i]);
    }
}

// Compare native instance packing with the generic writer, including layout
// changes between draws, changing transforms, and unsupported-layout fallbacks.
TEST_F(ModelTest, InstanceTransformAttributeLayouts)
{
    typedef dmGraphics::VertexAttribute Attribute;
    const ModelInstanceLayoutTestCase   cases[] = {
        { 1, { Attribute::SEMANTIC_TYPE_WORLD_MATRIX }, { Attribute::VECTOR_TYPE_MAT4 } },
        { 1, { Attribute::SEMANTIC_TYPE_NORMAL_MATRIX }, { Attribute::VECTOR_TYPE_MAT4 } },
        { 1, { Attribute::SEMANTIC_TYPE_NORMAL_MATRIX }, { Attribute::VECTOR_TYPE_MAT3 } },
        { 2, { Attribute::SEMANTIC_TYPE_WORLD_MATRIX, Attribute::SEMANTIC_TYPE_NORMAL_MATRIX }, { Attribute::VECTOR_TYPE_MAT4, Attribute::VECTOR_TYPE_MAT4 } },
        { 2, { Attribute::SEMANTIC_TYPE_NORMAL_MATRIX, Attribute::SEMANTIC_TYPE_WORLD_MATRIX }, { Attribute::VECTOR_TYPE_MAT4, Attribute::VECTOR_TYPE_MAT4 } },
        { 2, { Attribute::SEMANTIC_TYPE_WORLD_MATRIX, Attribute::SEMANTIC_TYPE_NORMAL_MATRIX }, { Attribute::VECTOR_TYPE_MAT4, Attribute::VECTOR_TYPE_MAT3 } },
        { 2, { Attribute::SEMANTIC_TYPE_NORMAL_MATRIX, Attribute::SEMANTIC_TYPE_WORLD_MATRIX }, { Attribute::VECTOR_TYPE_MAT3, Attribute::VECTOR_TYPE_MAT4 } },
        { 2, { Attribute::SEMANTIC_TYPE_WORLD_MATRIX, Attribute::SEMANTIC_TYPE_WORLD_MATRIX }, { Attribute::VECTOR_TYPE_MAT4, Attribute::VECTOR_TYPE_MAT4 } },
    };

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instances[] = {
        Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/a"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4)),
        Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/b"), 0, Point3(5, -2, 4), Quat::rotationX(0.7f), Vector3(3, 4, 2)),
    };
    ASSERT_NE((dmGameObject::HInstance)0, instances[0]);
    ASSERT_NE((dmGameObject::HInstance)0, instances[1]);

    dmRender::HMaterial      materials[DM_ARRAY_SIZE(cases)];
    dmGraphics::HProgram     programs[DM_ARRAY_SIZE(cases)];
    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    dmRender::SetViewMatrix(m_RenderContext, Matrix4::rotationY(0.4f));

    for (uint32_t c = 0; c < DM_ARRAY_SIZE(cases); ++c)
    {
        const char*                   names[] = { "instance_a", "instance_b" };
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);

        Attribute attributes[2] = {};
        Matrix4   default_value = Matrix4::identity();
        for (uint32_t a = 0; a < cases[c].m_Count; ++a)
        {
            shader.AddInput(names[a], 1 + a * 4, cases[c].m_Shapes[a] == Attribute::VECTOR_TYPE_MAT3 ? dmGraphics::ShaderDesc::SHADER_TYPE_MAT3 : dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
            attributes[a].m_NameHash = dmHashString64(names[a]);
            attributes[a].m_SemanticType = cases[c].m_Semantics[a];
            attributes[a].m_VectorType = cases[c].m_Shapes[a];
            attributes[a].m_DataType = Attribute::TYPE_FLOAT;
            attributes[a].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            attributes[a].m_Values.m_BinaryValues.m_Data = (uint8_t*)&default_value;
            attributes[a].m_Values.m_BinaryValues.m_Count = dmGraphics::VectorTypeToElementCount(cases[c].m_Shapes[a]) * sizeof(float);
        }
        programs[c] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        materials[c] = dmRender::NewMaterial(m_RenderContext, programs[c]);
        dmRender::SetMaterialVertexSpace(materials[c], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRender::SetMaterialProgramAttributes(materials[c], attributes, cases[c].m_Count);
        dmRender::TestSetMaterial(render_context, materials[c]);

        dmGraphics::VertexAttributeInfos infos;
        dmGraphics::HVertexDeclaration   declaration = dmRender::GetVertexDeclaration(materials[c], dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        dmGameSystem::FillMaterialAttributeInfos(materials[c], declaration, &infos);
        const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);

        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            dmGameObject::SetPosition(instances[0], Point3(-3.0f + frame, 2, 1));
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

            void*                           model_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc")));
            dmRender::HBufferedRenderBuffer buffer;
            dmGameSystem::GetModelWorldInstanceRenderBuffer(model_world, &buffer);
            dmGraphics::HVertexBuffer vertex_buffer = (dmGraphics::HVertexBuffer)dmRender::TestGetBufferedBuffer(buffer, 0);
            ASSERT_EQ(2 * stride, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(buffer, 0)));

            bool matched[2] = {};
            for (uint32_t i = 0; i < 2; ++i)
            {
                Matrix4                          world = dmGameObject::GetWorldMatrix(instances[i]);
                Matrix4                          normal = dmRender::GetNormalMatrix(m_RenderContext, world);
                const float*                     world_channel[] = { (const float*)&world };
                const float*                     normal_channel[] = { (const float*)&normal };
                dmGraphics::WriteAttributeParams params = {};
                params.m_VertexAttributeInfos = &infos;
                params.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
                dmGraphics::SetWriteAttributeStreamDesc(&params.m_WorldMatrix, world_channel, Attribute::VECTOR_TYPE_MAT4, 1, true);
                dmGraphics::SetWriteAttributeStreamDesc(&params.m_NormalMatrix, normal_channel, Attribute::VECTOR_TYPE_MAT4, 1, true);
                uint8_t expected[2 * sizeof(Matrix4)];
                ASSERT_EQ(expected + stride, dmGraphics::WriteAttributes(expected, 0, 1, params));
                for (uint32_t j = 0; j < 2; ++j)
                {
                    if (!matched[j] && memcmp(expected, (uint8_t*)dmGraphics::TestGetVertexBufferData(vertex_buffer) + j * stride, stride) == 0)
                    {
                        matched[j] = true;
                        break;
                    }
                }
            }
            ASSERT_TRUE(matched[0]);
            ASSERT_TRUE(matched[1]);
        }
    }
    dmRender::TestSetMaterial(render_context, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    for (uint32_t c = 0; c < DM_ARRAY_SIZE(cases); ++c)
    {
        dmRender::DeleteMaterial(m_RenderContext, materials[c]);
        dmGraphics::DeleteProgram(m_GraphicsContext, programs[c]);
    }
}

// Built-in mat3 normals use packed columns for every instance, with animated
// models retaining their pose-cache offsets and texture binding at the new stride.
// No custom vertex buffers are needed, including after attribute-cache expiry.
TEST_F(ModelTest, GltfPackedInstanceTransforms)
{
    const char* material_paths[] = { "/builtins/materials/gltf_instanced.materialc", "/builtins/materials/gltf_skinned_instanced.materialc" };
    const char* model_paths[] = { "/model/dynamic_vertex_attributes.modelc", "/model/fox.modelc" };
    const char* go_paths[] = { "/model/static_vertex_attributes.goc", "/model/benchmark_animated.goc" };
    dmGameSystem::MaterialResource* materials[2];
    dmGameSystem::ModelResource* models[2];
    dmRender::HMaterial saved_materials[2];
    dmGameObject::HComponent components[2][2];
    dmGameObject::HComponentWorld model_world;
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, material_paths[i], (void**)&materials[i]));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, model_paths[i], (void**)&models[i]));
        saved_materials[i] = models[i]->m_Materials[0].m_Material->m_Material;
        models[i]->m_Materials[0].m_Material->m_Material = materials[i]->m_Material;
        for (uint32_t instance = 0; instance < 2; ++instance)
        {
            char id[32];
            dmSnPrintf(id, sizeof(id), "/model%u_%u", i, instance);
            dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_paths[i], dmHashString64(id), 0, Point3(instance ? 3 : -3, 2, 1), Quat::rotationY(0.3f), Vector3(instance ? -2 : 2, 3, 4));
            ASSERT_NE((dmGameObject::HInstance)0, go);
            uint32_t component_type;
            ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &components[i][instance], &model_world));
        }
    }
    dmRender::SetViewMatrix(m_RenderContext, Matrix4::rotationX(0.4f));
    dmRender::HRenderContext render_context = m_RenderContext;
    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
        ASSERT_EQ(2u, dmRender::TestGetRenderObjectCount(render_context));
        for (uint32_t draw = 0; draw < dmRender::TestGetRenderObjectCount(render_context); ++draw)
        {
            const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(render_context, draw);
            const bool skinned = ro.m_Material == materials[1]->m_Material;
            ASSERT_EQ(materials[skinned ? 1 : 0]->m_Material, ro.m_Material);
            ASSERT_EQ(2u, ro.m_InstanceCount);
            dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[1];
            const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
            ASSERT_EQ(skinned ? 116u : 100u, stride);
            const uint32_t world_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("mtx_world"));
            const uint32_t normal_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("mtx_normal"));
            ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, world_offset);
            ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, normal_offset);
            const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1], dmGraphics::BUFFER_ACCESS_READ_ONLY);
            data += ro.m_VertexBufferOffsets[1];
            for (uint32_t instance = 0; instance < ro.m_InstanceCount; ++instance)
            {
                Matrix4 world;
                memcpy(&world, data + instance * stride + world_offset, sizeof(world));
                const Matrix4 normal = dmRender::GetNormalMatrix(m_RenderContext, world);
                for (uint32_t column = 0; column < 3; ++column)
                    for (uint32_t row = 0; row < 3; ++row)
                        ASSERT_NEAR(normal.getElem(column, row), ReadUnalignedFloat(data + instance * stride + normal_offset + (column * 3 + row) * sizeof(float)), EPSILON);
                if (skinned)
                {
                    const uint32_t animation_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_ANIMATION_DATA);
                    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, animation_offset);
                    float animation[4];
                    memcpy(animation, data + instance * stride + animation_offset, sizeof(animation));
                    ASSERT_GE(animation[0], 0.0f);
                    ASSERT_GT(animation[1], 0.0f);
                    const uint32_t unit = dmRender::GetMaterialSamplerUnit(ro.m_Material, dmRender::SAMPLER_POSE_MATRIX_CACHE);
                    ASSERT_NE(dmRender::INVALID_SAMPLER_UNIT, unit);
                    ASSERT_NE((dmGraphics::HTexture)0, ro.m_Textures[unit]);
                    ASSERT_EQ((float)dmGraphics::GetTextureWidth(m_GraphicsContext, ro.m_Textures[unit]), animation[2]);
                    ASSERT_EQ((float)dmGraphics::GetTextureHeight(m_GraphicsContext, ro.m_Textures[unit]), animation[3]);
                    ASSERT_LE(animation[0] + animation[1] * 3, animation[2] * animation[3]);
                }
            }
            dmGraphics::UnmapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1]);
        }
        for (uint32_t model = 0; model < 2; ++model)
        {
            for (uint32_t instance = 0; instance < 2; ++instance)
            {
                dmGraphics::HVertexBuffer buffer;
                dmGraphics::HVertexDeclaration vertex_declaration, instance_declaration;
                dmGameSystem::GetModelComponentAttributeRenderData(components[model][instance], 0, &buffer, &vertex_declaration, &instance_declaration);
                ASSERT_EQ((dmGraphics::HVertexBuffer)0, buffer);
                ASSERT_EQ((dmGraphics::HVertexDeclaration)0, vertex_declaration);
            }
        }
        // Expire the warmed cache before the third draw.
        if (frame == 1)
            dmGameSystem::SetModelWorldCurrentFrameTick(model_world, 33);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    for (uint32_t i = 0; i < 2; ++i)
    {
        models[i]->m_Materials[0].m_Material->m_Material = saved_materials[i];
        dmResource::Release(m_Factory, models[i]);
        dmResource::Release(m_Factory, materials[i]);
    }
}

// A pose-only override must bind the same cache at unit 0 that a textured skinned material binds at unit 1.
TEST_F(ModelTest, PoseOnlyMaterialOverride)
{
    dmGameSystem::MaterialResource* textured;
    dmGameSystem::MaterialResource* pose_only;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/builtins/materials/model_skinned.materialc", (void**)&textured));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pose_only.materialc", (void**)&pose_only));
    ASSERT_EQ(1u, dmRender::GetMaterialSamplerUnit(textured->m_Material, dmRender::SAMPLER_POSE_MATRIX_CACHE));
    ASSERT_EQ(0u, dmRender::GetMaterialSamplerUnit(pose_only->m_Material, dmRender::SAMPLER_POSE_MATRIX_CACHE));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/benchmark_animated.goc", dmHashString64("/fox"), 0, Point3(0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);

    dmRender::TestSetMaterial(m_RenderContext, textured->m_Material);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
    const dmRender::RenderObject* ro = dmRender::TestGetRenderObject(m_RenderContext, 0);
    dmGraphics::HTexture pose_cache = ro->m_Textures[1];
    ASSERT_NE((dmGraphics::HTexture)0, pose_cache);
    ASSERT_NE((dmGraphics::HTexture)0, ro->m_Textures[0]);
    ASSERT_NE(pose_cache, ro->m_Textures[0]);

    dmRender::TestSetMaterial(m_RenderContext, pose_only->m_Material);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
    ASSERT_EQ(pose_cache, dmRender::TestGetRenderObject(m_RenderContext, 0)->m_Textures[0]);

    dmRender::TestSetMaterial(m_RenderContext, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, pose_only);
    dmResource::Release(m_Factory, textured);
}

// A rigid mesh's morph array wins over a component texture at the override's morph sampler.
TEST_F(ModelTest, RigidMorphMaterialOverride)
{
    dmGameSystem::MaterialResource* material;
    dmGameSystem::ModelResource* model;
    dmGameSystem::TextureResource* diffuse;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/morph_pose_override.materialc", (void**)&material));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/morph_instanced_legacy.modelc", (void**)&model));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/fox_texture.texturec", (void**)&diffuse));
    ASSERT_EQ(0u, dmRender::GetMaterialSamplerUnit(material->m_Material, dmRender::SAMPLER_MORPH_TARGETS));
    ASSERT_EQ(1u, dmRender::GetMaterialSamplerUnit(material->m_Material, dmRender::SAMPLER_POSE_MATRIX_CACHE));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/morph_instanced_legacy.goc", dmHashString64("/morph"), 0, Point3(0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("model"), dmHashString64("texture0"), dmHashString64("/model/fox_texture.texturec")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmRender::TestSetMaterial(m_RenderContext, material->m_Material);
    RenderCollection(m_RenderContext, m_Collection);
    ASSERT_EQ(1u, model->m_Meshes.Size());
    ASSERT_NE((void*)0, model->m_Meshes[0].m_MorphTargetTexture);
    ASSERT_EQ(0, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, model->m_Meshes[0].m_MorphTargetTexture->m_Texture, 0));
    ASSERT_EQ(-1, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, diffuse->m_Texture, 0));

    dmRender::TestSetMaterial(m_RenderContext, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, diffuse);
    dmResource::Release(m_Factory, model);
    dmResource::Release(m_Factory, material);
}

// Shader-only pose samplers count toward the material limit on load and reload.
TEST_F(ModelTest, PoseSamplerExceedsMaterialLimit)
{
    const char* over_limit_path = "/model/pose_sampler_over_limit.materialc";
    dmGameSystem::MaterialResource* material = 0;
    ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, dmResource::Get(m_Factory, over_limit_path, (void**)&material));

    const char* valid_path = "/model/sampler_limit.materialc";
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, valid_path, (void**)&material));
    dmRender::HMaterial original = material->m_Material;
    ASSERT_EQ(15u, dmRender::GetMaterialSamplerUnit(original, dmRender::SAMPLER_MORPH_TARGETS));

    void* bytes;
    uint32_t size;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, over_limit_path, &bytes, &size));
    dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(valid_path), bytes, size);
    free(bytes);
    ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, result);
    ASSERT_EQ(original, material->m_Material);
    ASSERT_EQ(15u, dmRender::GetMaterialSamplerUnit(material->m_Material, dmRender::SAMPLER_MORPH_TARGETS));
    dmResource::Release(m_Factory, material);
}

class ModelCustomInstanceSkinningTest : public ModelTest
{
    public:
    void Run(bool render_override, bool update_vertex_attribute = false)
    {
        dmGraphics::HProgram programs[2];
        dmRender::HMaterial materials[2];
        const float default_brightness = 1.0f;
        for (uint32_t custom = 0; custom < 2; ++custom)
        {
            TestShaderDesc shader("uniform sampler2D tex0; uniform sampler2D pose_matrix_cache; void main() {}");
            shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
            shader.AddInput("mtx_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
            shader.AddInput("mtx_normal", 5, render_override ? dmGraphics::ShaderDesc::SHADER_TYPE_MAT3 : dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
            shader.AddInput("bone_weights", 9, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
            shader.AddInput("bone_indices", 10, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
            if (custom)
            {
                shader.AddInput("brightness", 11, dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT);
            }

            if (update_vertex_attribute)
            {
                shader.AddInput("custom_vertex", 13, dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT);
            }

            shader.AddInput("animation_data", 12, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
            // The fox occupies tex0; leave a second sampler for the pose cache.
            const char* sampler_names[] = { "tex0", "pose_matrix_cache" };
            dmGraphics::ShaderDesc::ResourceBinding textures[2] = {};
            for (uint32_t sampler = 0; sampler < DM_ARRAY_SIZE(textures); ++sampler)
            {
                textures[sampler].m_Name = sampler_names[sampler];
                textures[sampler].m_NameHash = dmHashString64(sampler_names[sampler]);
                textures[sampler].m_Binding = sampler;
                textures[sampler].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D;
                textures[sampler].m_StageFlags = dmGraphics::GetShaderStageFlags(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX);
            }

            shader.m_Desc.m_Reflection.m_Textures.m_Data = textures;
            shader.m_Desc.m_Reflection.m_Textures.m_Count = DM_ARRAY_SIZE(textures);
            programs[custom] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
            materials[custom] = dmRender::NewMaterial(m_RenderContext, programs[custom]);
            dmRender::SetMaterialVertexSpace(materials[custom], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
            dmhash_t tag = dmHashString64("model");
            dmRender::SetMaterialTags(materials[custom], 1, &tag);
            for (uint32_t sampler = 0; sampler < DM_ARRAY_SIZE(textures); ++sampler)
            {
                ASSERT_TRUE(dmRender::SetMaterialSampler(materials[custom], textures[sampler].m_NameHash, sampler,
                                                         dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE,
                                                         dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, 1.0f));
            }

            if (custom)
            {
                dmGraphics::VertexAttribute attribute = {};
                attribute.m_NameHash = dmHashString64("brightness");
                attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE;
                attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
                attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR;
                attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
                attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&default_brightness;
                attribute.m_Values.m_BinaryValues.m_Count = sizeof(default_brightness);
                dmRender::SetMaterialProgramAttributes(materials[custom], &attribute, 1);
            }

            if (update_vertex_attribute)
            {
                dmGraphics::VertexAttribute attribute = {};
                attribute.m_NameHash = dmHashString64("custom_vertex");
                attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE;
                attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
                attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR;
                attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
                attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&default_brightness;
                attribute.m_Values.m_BinaryValues.m_Count = sizeof(default_brightness);
                dmRender::SetMaterialProgramAttributes(materials[custom], &attribute, 1);
            }
        }

        dmGameSystem::ModelResource* model;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/fox.modelc", (void**)&model));
        dmRender::HMaterial saved_material = model->m_Materials[0].m_Material->m_Material;
        model->m_Materials[0].m_Material->m_Material = materials[render_override ? 0 : 1];
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        dmGameObject::HInstance instances[] = {
            Spawn(m_Factory, m_Collection, "/model/benchmark_animated.goc", dmHashString64("/a"), 0, Point3(-3, 0, 0), Quat::identity(), Vector3(1)),
            Spawn(m_Factory, m_Collection, "/model/benchmark_animated.goc", dmHashString64("/b"), 0, Point3(3, 0, 0), Quat::identity(), Vector3(1)),
        };
        dmGameObject::PropertyOptions options;
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
        {
            ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("model"), dmHashString64("playback_rate"), options, dmGameObject::PropertyVar(0.0)));
        }

        dmRender::HRenderContext context = m_RenderContext;
        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
            {
                ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("model"), dmHashString64("cursor"), options, dmGameObject::PropertyVar(0.1 + 0.4 * i + 0.1 * frame)));
                if (frame && !render_override)
                {
                    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("model"), dmHashString64("brightness"), options, dmGameObject::PropertyVar(2.0 + i)));
                }
            }

            if (frame && update_vertex_attribute)
            {
                ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[0], dmHashString64("model"), dmHashString64("custom_vertex"), options, dmGameObject::PropertyVar(2.0)));
            }

            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            float animation_values[2][2][4];
            for (uint32_t pass = 0; pass < 2; ++pass)
            {
                // Draw the custom material first so a reference draw cannot clear the dirty vertex state.
                const uint32_t custom = update_vertex_attribute ? 1 - pass : pass;
                dmRender::TestSetMaterial(context, custom == 0 ? materials[0] : render_override ? materials[1] : 0);
                dmRender::ClearRenderObjects(m_RenderContext);
                dmRender::RenderListBegin(m_RenderContext);
                dmGameObject::Render(m_Collection);
                dmRender::RenderListEnd(m_RenderContext);
                ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
                ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(context));
                const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, 0);
                ASSERT_EQ(2u, ro.m_InstanceCount);
                const uint32_t unit = dmRender::GetMaterialSamplerUnit(materials[custom], dmRender::SAMPLER_POSE_MATRIX_CACHE);
                ASSERT_NE(dmRender::INVALID_SAMPLER_UNIT, unit);
                ASSERT_NE((dmGraphics::HTexture)0, ro.m_Textures[unit]);
                dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[1];
                const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
                const uint32_t world_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("mtx_world"));
                const uint32_t animation_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_ANIMATION_DATA);
                const uint32_t brightness_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("brightness"));
                ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, world_offset);
                ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, animation_offset);
                if (custom)
                {
                    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, brightness_offset);
                }

                ASSERT_EQ(ro.m_VertexBufferOffsets[1] + ro.m_InstanceCount * stride, dmGraphics::GetVertexBufferSize(ro.m_VertexBuffers[1]));
                const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1], dmGraphics::BUFFER_ACCESS_READ_ONLY);
                data += ro.m_VertexBufferOffsets[1];
                bool matched[2] = {};
                for (uint32_t i = 0; i < ro.m_InstanceCount; ++i)
                {
                    Matrix4 world;
                    memcpy(&world, data + i * stride + world_offset, sizeof(world));
                    const uint32_t instance = world.getTranslation().getX() < 0 ? 0 : 1;
                    ASSERT_FALSE(matched[instance]);
                    matched[instance] = true;
                    float animation[4];
                    memcpy(animation, data + i * stride + animation_offset, sizeof(animation));
                    ASSERT_GE(animation[0], 0.0f);
                    ASSERT_GT(animation[1], 0.0f);
                    ASSERT_EQ((float)dmGraphics::GetTextureWidth(m_GraphicsContext, ro.m_Textures[unit]), animation[2]);
                    ASSERT_EQ((float)dmGraphics::GetTextureHeight(m_GraphicsContext, ro.m_Textures[unit]), animation[3]);
                    ASSERT_LE(animation[0] + animation[1] * 3, animation[2] * animation[3]);
                    memcpy(animation_values[custom][instance], animation, sizeof(animation));
                    if (custom)
                    {
                        const float expected_brightness = frame && !render_override ? 2.0f + instance : default_brightness;
                        ASSERT_EQ(expected_brightness, ReadUnalignedFloat(data + i * stride + brightness_offset));
                    }
                }

                dmGraphics::UnmapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1]);
                ASSERT_TRUE(matched[0]);
                ASSERT_TRUE(matched[1]);
                ASSERT_NE(animation_values[custom][0][0], animation_values[custom][1][0]);
            }

            for (uint32_t instance = 0; instance < DM_ARRAY_SIZE(instances); ++instance)
            {
                for (uint32_t element = 0; element < 4; ++element)
                {
                    ASSERT_EQ(animation_values[0][instance][element], animation_values[1][instance][element]);
                }
            }
        }

        dmRender::TestSetMaterial(context, 0);
        ASSERT_TRUE(dmGameObject::Final(m_Collection));
        model->m_Materials[0].m_Material->m_Material = saved_material;
        dmResource::Release(m_Factory, model);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
        {
            dmRender::DeleteMaterial(m_RenderContext, materials[i]);
            dmGraphics::DeleteProgram(m_GraphicsContext, programs[i]);
        }
    }

};

// Custom instance values must preserve each animated model's skinning data and batching (#13777).
TEST_F(ModelCustomInstanceSkinningTest, ComponentMaterial)
{
    Run(false);
}

// A render material adding custom instance values must retain skinning with packed mat3 normals (#13777).
TEST_F(ModelCustomInstanceSkinningTest, RenderMaterialOverride)
{
    Run(true);
}

// A vertex property rebuild must preserve both animated instance records in the custom material batch.
TEST_F(ModelCustomInstanceSkinningTest, ComponentMaterialVertexUpdate)
{
    Run(false, true);
}

// A dirty vertex rebuild must preserve instance data when the custom render override is drawn first.
TEST_F(ModelCustomInstanceSkinningTest, RenderMaterialOverrideVertexUpdate)
{
    Run(true, true);
}

// The caller deletes the returned material and its program.
static dmRender::HMaterial NewLegacyModelInstanceMaterial(dmRender::HRenderContext context, bool skinned, dmGraphics::HProgram* program)
{
    TestShaderDesc shader("void main() {}");
    shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
    shader.AddInput("mtx_world", 1, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader.AddInput("mtx_normal", 5, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    if (skinned)
    {
        shader.AddInput("bone_weights", 9, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        shader.AddInput("bone_indices", 10, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        shader.AddInput("animation_data", 11, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    }
    *program = dmGraphics::NewProgram(dmRender::GetGraphicsContext(context), shader.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(context, *program);
    dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
    dmhash_t tag = dmHashString64("model");
    dmRender::SetMaterialTags(material, 1, &tag);
    return material;
}

// A component material property switch must select mat3 packing without an
// earlier custom-material draw, and preserve transforms when switching back.
TEST_F(ModelTest, GltfComponentMaterialSwitch)
{
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&resource));
    dmGameSystem::MaterialResource* compact;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/builtins/materials/gltf_instanced.materialc", (void**)&compact));
    dmGraphics::HProgram program;
    dmRender::HMaterial legacy = NewLegacyModelInstanceMaterial(m_RenderContext, false, &program);
    dmRender::HMaterial saved = resource->m_Materials[0].m_Material->m_Material;
    resource->m_Materials[0].m_Material->m_Material = legacy;
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/switch"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmRender::HRenderContext context = m_RenderContext;
    for (uint32_t pass = 0; pass < 3; ++pass)
    {
        const bool mat3 = pass != 1;
        dmGameObject::PropertyOptions options;
        const char* path = mat3 ? "/builtins/materials/gltf_instanced.materialc" : "/model/dynamic_vertex_attributes.materialc";
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("model"), dmHashString64("material"), options, dmGameObject::PropertyVar(dmHashString64(path))));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
        ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(context));
        const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, 0);
        ASSERT_EQ(mat3 ? compact->m_Material : legacy, ro.m_Material);
        dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[1];
        ASSERT_EQ(mat3 ? 100u : 128u, dmGraphics::GetVertexDeclarationStride(declaration));
        const uint32_t normal_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_NORMAL_MATRIX);
        ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, normal_offset);
        const Matrix4 normal = dmRender::GetNormalMatrix(m_RenderContext, dmGameObject::GetWorldMatrix(instance));
        const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1], dmGraphics::BUFFER_ACCESS_READ_ONLY);
        for (uint32_t element = 0; element < (mat3 ? 9u : 16u); ++element)
        {
            uint32_t source = mat3 ? element / 3 * 4 + element % 3 : element;
            ASSERT_NEAR(((const float*)&normal)[source], ReadUnalignedFloat(data + ro.m_VertexBufferOffsets[1] + normal_offset + element * sizeof(float)), EPSILON);
        }
        dmGraphics::UnmapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1]);
    }
    dmGameObject::Delete(m_Collection, instance, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    resource->m_Materials[0].m_Material->m_Material = saved;
    dmResource::Release(m_Factory, resource);
    dmResource::Release(m_Factory, compact);
    dmRender::DeleteMaterial(m_RenderContext, legacy);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// A compact batch can leave the shared stream unaligned for SIMD structs.
// Static and skinned legacy batches must still write correct matrices and poses.
TEST_F(ModelTest, GltfMixedInstanceLayouts)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    for (uint32_t skinned = 0; skinned < 2; ++skinned)
    {
        const char* model_path = skinned ? "/model/fox.modelc" : "/model/dynamic_vertex_attributes.modelc";
        const char* go_path = skinned ? "/model/benchmark_animated.goc" : "/model/static_vertex_attributes.goc";
        const char* material_path = skinned ? "/builtins/materials/gltf_skinned_instanced.materialc" : "/builtins/materials/gltf_instanced.materialc";
        dmGameSystem::ModelResource* resource;
        dmGameSystem::MaterialResource* compact;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, model_path, (void**)&resource));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, material_path, (void**)&compact));
        dmGraphics::HProgram program;
        dmRender::HMaterial legacy = NewLegacyModelInstanceMaterial(m_RenderContext, skinned != 0, &program);
        dmRender::HMaterial saved = resource->m_Materials[0].m_Material->m_Material;
        dmGameObject::HInstance instances[2];
        for (uint32_t i = 0; i < 2; ++i)
        {
            resource->m_Materials[0].m_Material->m_Material = i ? legacy : compact->m_Material;
            instances[i] = Spawn(m_Factory, m_Collection, go_path, i ? dmHashString64("/legacy") : dmHashString64("/compact"), 0, Point3(i ? 3 : -3, 2, 1), Quat::rotationY(0.3f), Vector3(i ? -2 : 2, 3, 4));
            ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
            if (!i)
            {
                dmGameObject::PropertyOptions options;
                ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("model"), dmHashString64("material"), options, dmGameObject::PropertyVar(dmHashString64(material_path))));
            }
        }
        dmRender::HRenderContext context = m_RenderContext;
        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            for (uint32_t i = 0; i < dmRender::TestGetPersistentRenderItemCount(context); ++i)
            {
                dmRender::TestPersistentRenderItem item = dmRender::TestGetPersistentRenderItem(context, i);
                if (item.m_Alive)
                {
                    dmRender::HRenderItem handle = ((uint64_t)item.m_Generation << 32) | i;
                    ASSERT_TRUE(dmRender::SetOrder(m_RenderContext, handle, dmRender::RENDER_ORDER_BEFORE_WORLD, item.m_WorldTransform.getTranslation().getX() < 0 ? 0 : 1));
                }
            }
            dmRender::ClearRenderObjects(m_RenderContext);
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
            ASSERT_EQ(2u, dmRender::TestGetRenderObjectCount(context));
            uint32_t previous_end = 0;
            for (uint32_t draw = 0; draw < 2; ++draw)
            {
                const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(context, draw);
                ASSERT_EQ(draw ? legacy : compact->m_Material, ro.m_Material);
                ASSERT_EQ(1u, ro.m_InstanceCount);
                dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[1];
                uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
                ASSERT_EQ(draw ? (skinned ? 144u : 128u) : (skinned ? 116u : 100u), stride);
                uint32_t offset = ro.m_VertexBufferOffsets[1];
                ASSERT_GE(offset, previous_end);
                const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1], dmGraphics::BUFFER_ACCESS_READ_ONLY);
                const uint32_t world_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_WORLD_MATRIX);
                const uint32_t normal_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_NORMAL_MATRIX);
                ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, world_offset);
                ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, normal_offset);
                const Matrix4 normal = dmRender::GetNormalMatrix(m_RenderContext, ro.m_WorldTransform);
                for (uint32_t element = 0; element < 16; ++element)
                    ASSERT_NEAR(((const float*)&ro.m_WorldTransform)[element], ReadUnalignedFloat(data + offset + world_offset + element * sizeof(float)), EPSILON);
                for (uint32_t element = 0; element < (draw ? 16u : 9u); ++element)
                {
                    uint32_t source = draw ? element : element / 3 * 4 + element % 3;
                    ASSERT_NEAR(((const float*)&normal)[source], ReadUnalignedFloat(data + offset + normal_offset + element * sizeof(float)), EPSILON);
                }
                if (skinned)
                {
                    const uint32_t animation_offset = dmGraphics::GetVertexStreamOffset(declaration, dmRender::VERTEX_STREAM_ANIMATION_DATA);
                    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, animation_offset);
                    ASSERT_GT(ReadUnalignedFloat(data + offset + animation_offset + sizeof(float)), 0.0f);
                }
                dmGraphics::UnmapVertexBuffer(m_GraphicsContext, ro.m_VertexBuffers[1]);
                previous_end = offset + stride;
            }
        }
        for (uint32_t i = 0; i < 2; ++i)
            dmGameObject::Delete(m_Collection, instances[i], false);
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        resource->m_Materials[0].m_Material->m_Material = saved;
        dmResource::Release(m_Factory, resource);
        dmResource::Release(m_Factory, compact);
        dmRender::DeleteMaterial(m_RenderContext, legacy);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Immutable vertex data is shared per batch; matrices stay per instance and deleting
// the cache owner must let a surviving instance prepare its own render data next frame.
// Both identity and translated component transforms must reach the instance buffer.
TEST_F(ModelTest, SharedInstanceVertexData)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instances[] = {
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/a"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4)),
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes_offset.goc", dmHashString64("/b"), 0, Point3(5, -2, 4), Quat::rotationX(0.7f), Vector3(3, 4, 2)),
    };
    dmGameObject::HComponent      components[2];
    dmGameObject::HComponentWorld world;
    uint32_t                      component_type;
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instances[i], dmHashString64("model"), &component_type, &components[i], &world));
    }

    TestShaderDesc shader("void main() {}");
    shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
    shader.AddInput("custom_color", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader.AddInput("instance_world", 2, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial  material = dmRender::NewMaterial(m_RenderContext, program);
    dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
    dmGraphics::VertexAttribute attribute = {};
    attribute.m_NameHash = dmHashString64("instance_world");
    attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
    attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
    attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
    Matrix4 identity = Matrix4::identity();
    attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
    attribute.m_Values.m_BinaryValues.m_Count = sizeof(identity);
    dmRender::SetMaterialProgramAttributes(material, &attribute, 1);
    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    dmRender::TestSetMaterial(render_context, material);

    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        dmRender::ClearRenderObjects(m_RenderContext);
        dmGraphics::ResetDrawCount();
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(1u, dmGraphics::GetDrawCount());
        ASSERT_EQ(2 - frame, dmRender::TestGetSortedRenderListCount(render_context));
        uint8_t world_batches, local_batches, instanced_batches;
        dmGameSystem::GetModelWorldRenderBatchStats(world, &world_batches, &local_batches, &instanced_batches);
        ASSERT_EQ(0u, world_batches);
        ASSERT_EQ(0u, local_batches);
        ASSERT_EQ(1u, instanced_batches);

        dmRender::HBufferedRenderBuffer buffer;
        dmGameSystem::GetModelWorldInstanceRenderBuffer(world, &buffer);
        dmGraphics::HVertexBuffer vertex_buffer = (dmGraphics::HVertexBuffer)dmRender::TestGetBufferedBuffer(buffer, 0);
        ASSERT_EQ((2 - frame) * sizeof(Matrix4), dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(buffer, 0)));
        const Matrix4* matrices = (const Matrix4*)dmGraphics::TestGetVertexBufferData(vertex_buffer);
        uint32_t       initialized_total = 0;
        uint32_t       owner = 0;
        for (uint32_t i = 0; i < 2; ++i)
        {
            if (!instances[i])
                continue;
            Matrix4 expected = dmGameObject::GetWorldMatrix(instances[i]);
            if (i == 1)
                expected *= Matrix4::translation(Vector3(1, 2, 3));
            bool matched = false;
            for (uint32_t j = 0; j < 2 - frame; ++j)
                matched |= memcmp(&expected, &matrices[j], sizeof(Matrix4)) == 0;
            ASSERT_TRUE(matched);
            uint32_t initialized_count;
            dmGameSystem::GetModelComponentAttributeRenderDataCount(components[i], &initialized_count);
            initialized_total += initialized_count;
            if (initialized_count)
                owner = i;
        }
        ASSERT_EQ(1u, initialized_total);
        if (frame == 0)
        {
            dmGameObject::Delete(m_Collection, instances[owner], false);
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            instances[owner] = 0;
        }
    }
    dmRender::TestSetMaterial(render_context, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmRender::DeleteMaterial(m_RenderContext, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Returning from a shared material override must keep the bound instance stride
// and packed matrices consistent, with the cache owner first or last in the batch.
TEST_F(ModelTest, SharedInstanceVertexDataMaterialSwitch)
{
    typedef dmGraphics::VertexAttribute Attribute;
    dmRender::HMaterial                 materials[3];
    dmGraphics::HProgram                programs[3];
    Matrix4                             identity = Matrix4::identity();
    for (uint32_t material_index = 0; material_index < DM_ARRAY_SIZE(materials); ++material_index)
    {
        const bool                    custom = material_index == 0;
        const bool                    mat3 = material_index == 2;
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        if (custom)
            shader.AddInput("custom_color", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        const char* names[] = { custom ? "instance_world" : "mtx_world", custom ? "instance_normal" : "mtx_normal" };
        Attribute   attributes[2] = {};
        uint32_t    count = custom || mat3 ? 2 : 1;
        for (uint32_t a = 0; a < count; ++a)
        {
            const bool normal_mat3 = mat3 && a == 1;
            shader.AddInput(names[a], 2 + a * 4, normal_mat3 ? dmGraphics::ShaderDesc::SHADER_TYPE_MAT3 : dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
            attributes[a].m_NameHash = dmHashString64(names[a]);
            attributes[a].m_SemanticType = a == 0 ? Attribute::SEMANTIC_TYPE_WORLD_MATRIX : Attribute::SEMANTIC_TYPE_NORMAL_MATRIX;
            attributes[a].m_VectorType = normal_mat3 ? Attribute::VECTOR_TYPE_MAT3 : Attribute::VECTOR_TYPE_MAT4;
            attributes[a].m_DataType = Attribute::TYPE_FLOAT;
            attributes[a].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
            attributes[a].m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
            attributes[a].m_Values.m_BinaryValues.m_Count = sizeof(identity);
        }
        programs[material_index] = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        materials[material_index] = dmRender::NewMaterial(m_RenderContext, programs[material_index]);
        dmRender::SetMaterialVertexSpace(materials[material_index], dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRender::SetMaterialProgramAttributes(materials[material_index], attributes, count);
        dmhash_t tag = dmHashString64("model");
        dmRender::SetMaterialTags(materials[material_index], 1, &tag);
    }

    // Use a standard component material so only the shared override's owner
    // acquires an attribute-data index on the first pass.
    dmGameSystem::ModelResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/dynamic_vertex_attributes.modelc", (void**)&resource));
    dmRender::HMaterial saved_material = resource->m_Materials[0].m_Material->m_Material;
    resource->m_Materials[0].m_Material->m_Material = materials[1];
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instances[] = {
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/a"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4)),
        Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/b"), 0, Point3(5, -2, 4), Quat::rotationX(0.7f), Vector3(3, 4, 2)),
    };
    dmGameObject::HComponent      components[2];
    dmGameObject::HComponentWorld world;
    uint32_t                      component_type;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
    {
        ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instances[i], dmHashString64("model"), &component_type, &components[i], &world));
    }

    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        dmGameObject::SetPosition(instances[0], Point3(-3.0f + frame, 2, 1));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        for (uint32_t pass = 0; pass < 5; ++pass)
        {
            const bool mat3 = pass == 1 || pass == 3;
            dmRender::ClearRenderObjects(m_RenderContext);
            dmGraphics::ResetDrawCount();
            dmRender::TestSetMaterial(render_context, pass == 0 ? materials[0] : mat3 ? materials[2] : 0);
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(2u, dmRender::TestGetRenderListCount(render_context));
            dmRender::TestDispatchCache dispatch = dmRender::TestGetSubmittedDispatchCache(render_context, 0);
            // Reverse equal-key traversal to exercise both cache-owner orders
            // without moving retained registrations or their user data.
            if (pass == 4)
            {
                ASSERT_FALSE(dispatch.m_RebuildCache);
                ASSERT_EQ(2u, dispatch.m_SortIndexCount);
                dmRender::TestSwapSubmittedDispatchIndices(render_context, 0, 0, 1);
            }
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
            ASSERT_EQ(1u, dmGraphics::GetDrawCount());
            ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(render_context));
            const dmRender::RenderObject& ro = *dmRender::TestGetRenderObject(render_context, 0);
            ASSERT_EQ(2u, ro.m_InstanceCount);
            dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[1];
            dmGraphics::HVertexBuffer      buffer = ro.m_VertexBuffers[1];
            uint32_t                       stride = dmGraphics::GetVertexDeclarationStride(declaration);
            if (mat3)
                ASSERT_EQ(100u, stride);
            ASSERT_EQ(2 * stride, dmGraphics::GetVertexBufferSize(buffer));
            ASSERT_EQ(0u, ro.m_VertexBufferOffsets[1]);

            uint32_t world_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64(pass == 0 ? "instance_world" : "mtx_world"));
            ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, world_offset);
            const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, buffer, dmGraphics::BUFFER_ACCESS_READ_ONLY);
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
            {
                uint32_t instance_index = pass == 4 ? 1 - i : i;
                Matrix4  expected = dmGameObject::GetWorldMatrix(instances[instance_index]);
                for (uint32_t element = 0; element < 16; ++element)
                    ASSERT_NEAR(((const float*)&expected)[element], ReadUnalignedFloat(data + i * stride + world_offset + element * sizeof(float)), EPSILON);
                if (pass == 0 || mat3)
                {
                    uint32_t normal_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64(mat3 ? "mtx_normal" : "instance_normal"));
                    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, normal_offset);
                    expected = dmRender::GetNormalMatrix(m_RenderContext, expected);
                    for (uint32_t element = 0; element < (mat3 ? 9u : 16u); ++element)
                    {
                        uint32_t source_element = mat3 ? element / 3 * 4 + element % 3 : element;
                        ASSERT_NEAR(((const float*)&expected)[source_element], ReadUnalignedFloat(data + i * stride + normal_offset + element * sizeof(float)), EPSILON);
                    }
                }
            }
            dmGraphics::UnmapVertexBuffer(m_GraphicsContext, buffer);
            if (pass == 4)
            {
                dmRender::TestSwapSubmittedDispatchIndices(render_context, 0, 0, 1);
            }
            if (frame == 0 && pass == 0)
            {
                uint32_t initialized[2];
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(components); ++i)
                    dmGameSystem::GetModelComponentAttributeRenderDataCount(components[i], &initialized[i]);
                ASSERT_EQ(1u, initialized[0] + initialized[1]);
            }
        }
    }
    dmRender::TestSetMaterial(render_context, 0);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    resource->m_Materials[0].m_Material->m_Material = saved_material;
    dmResource::Release(m_Factory, resource);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        dmRender::DeleteMaterial(m_RenderContext, materials[i]);
        dmGraphics::DeleteProgram(m_GraphicsContext, programs[i]);
    }
}

class ModelVertexDataSharingTest : public ModelTest
{
    public:
    void Run(dmGraphics::VertexAttribute::SemanticType semantic)
    {
        typedef dmGraphics::VertexAttribute Attribute;
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        dmGameObject::HInstance instances[] = {
            Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/a"), 0, Point3(-3, 2, 1), Quat::rotationY(0.3f), Vector3(2, 3, 4)),
            Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/b"), 0, Point3(5, -2, 4), Quat::rotationX(0.7f), Vector3(3, 4, 2)),
        };
        dmGameObject::HComponent      components[2];
        dmGameObject::HComponentWorld world;
        uint32_t                      component_type;
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
        {
            ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
            ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instances[i], dmHashString64("model"), &component_type, &components[i], &world));
        }

        dmRender::HRenderContext      render_context = (dmRender::HRenderContext)m_RenderContext;
        const bool                    dynamic = semantic == Attribute::SEMANTIC_TYPE_NONE;
        const bool                    world_position = semantic == Attribute::SEMANTIC_TYPE_POSITION;
        const char*                   vertex_name = dynamic ? "custom_color" : world_position ? "custom_position" : "vertex_matrix";
        const Attribute::VectorType   vertex_type = dynamic ? Attribute::VECTOR_TYPE_VEC4 : world_position ? Attribute::VECTOR_TYPE_VEC3 : Attribute::VECTOR_TYPE_MAT4;
        TestShaderDesc shader("void main() {}");
        shader.AddInput("position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC3);
        shader.AddInput(vertex_name, 1, dynamic ? dmGraphics::ShaderDesc::SHADER_TYPE_VEC4 : world_position ? dmGraphics::ShaderDesc::SHADER_TYPE_VEC3 : dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        shader.AddInput("instance_world", 5, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        dmRender::HMaterial  material = dmRender::NewMaterial(m_RenderContext, program);
        dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        Matrix4   identity = Matrix4::identity();
        Attribute attributes[2] = {};
        for (uint32_t a = 0; a < DM_ARRAY_SIZE(attributes); ++a)
        {
            attributes[a].m_NameHash = dmHashString64(a == 0 ? "instance_world" : vertex_name);
            attributes[a].m_SemanticType = a == 0 ? Attribute::SEMANTIC_TYPE_WORLD_MATRIX : semantic;
            attributes[a].m_VectorType = a == 0 ? Attribute::VECTOR_TYPE_MAT4 : vertex_type;
            attributes[a].m_DataType = Attribute::TYPE_FLOAT;
            attributes[a].m_StepFunction = a == 0 ? dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE : dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
            if (world_position && a == 1)
                attributes[a].m_CoordinateSpace = dmGraphics::COORDINATE_SPACE_WORLD;
            attributes[a].m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
            attributes[a].m_Values.m_BinaryValues.m_Count = dmGraphics::VectorTypeToElementCount(attributes[a].m_VectorType) * sizeof(float);
        }
        dmRender::SetMaterialProgramAttributes(material, attributes, DM_ARRAY_SIZE(attributes));
        dmRender::TestSetMaterial(render_context, material);

        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            const Vector4 color(0, 1.0f - frame, (float)frame, 1);
            if (dynamic)
            {
                // Equal overrides keep both objects in one batch, while each still owns its data.
                dmGameObject::PropertyOptions options;
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
                    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[i], dmHashString64("model"), dmHashString64("custom_color"), options, dmGameObject::PropertyVar(color)));
            }
            dmRender::ClearRenderObjects(m_RenderContext);
            dmGraphics::ResetDrawCount();
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
            ASSERT_EQ(1u, dmGraphics::GetDrawCount());

            dmRender::HBufferedRenderBuffer instance_buffer;
            dmGameSystem::GetModelWorldInstanceRenderBuffer(world, &instance_buffer);
            ASSERT_EQ(2 * sizeof(Matrix4), dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(instance_buffer, 0)));
            dmGraphics::HVertexBuffer buffers[2] = {};
            uint32_t initialized_cache_count = 0;
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(instances); ++i)
            {
                uint32_t initialized_count;
                uint32_t cache_count = dmGameSystem::GetModelComponentAttributeRenderDataCount(components[i], &initialized_count);
                initialized_cache_count += initialized_count;
                if (world_position && initialized_count == 0)
                    continue;
                ASSERT_EQ(1u, cache_count);
                ASSERT_EQ(1u, initialized_count);
                dmGraphics::HVertexDeclaration vertex_declaration, instance_declaration;
                dmGameSystem::GetModelComponentAttributeRenderData(components[i], 0, &buffers[i], &vertex_declaration, &instance_declaration);
                ASSERT_NE((dmGraphics::HVertexBuffer)0, buffers[i]);
                uint32_t stride = dmGraphics::GetVertexDeclarationStride(vertex_declaration);
                uint32_t offset = dmGraphics::GetVertexStreamOffset(vertex_declaration, dmHashString64(vertex_name));
                ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, offset);
                ASSERT_EQ(24 * stride, dmGraphics::GetVertexBufferSize(buffers[i]));
                Matrix4 expected = world_position ? identity : dmGameObject::GetWorldMatrix(instances[i]);
                if (semantic == Attribute::SEMANTIC_TYPE_NORMAL_MATRIX)
                    expected = dmRender::GetNormalMatrix(m_RenderContext, expected);
                const char* data = (const char*)dmGraphics::MapVertexBuffer(m_GraphicsContext, buffers[i], dmGraphics::BUFFER_ACCESS_READ_ONLY);
                for (uint32_t vertex = 0; vertex < 24; ++vertex)
                {
                    for (uint32_t element = 0; element < dmGraphics::VectorTypeToElementCount(vertex_type); ++element)
                    {
                        float value = dynamic ? color.getElem(element) : ((const float*)&expected)[element];
                        ASSERT_NEAR(value, ReadUnalignedFloat(data + vertex * stride + offset + element * sizeof(float)), EPSILON);
                    }
                }
                dmGraphics::UnmapVertexBuffer(m_GraphicsContext, buffers[i]);
            }
            if (world_position)
                ASSERT_EQ(1u, initialized_cache_count);
            else
                ASSERT_NE(buffers[0], buffers[1]);
        }
        dmRender::TestSetMaterial(render_context, 0);
        ASSERT_TRUE(dmGameObject::Final(m_Collection));
        dmRender::DeleteMaterial(m_RenderContext, material);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }
};

// Vertex world matrices depend on each model and must not use the immutable batch cache.
TEST_F(ModelVertexDataSharingTest, WorldMatrices)
{
    Run(dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX);
}

// Vertex normal matrices depend on each model's nonuniform scale and must retain separate buffers.
TEST_F(ModelVertexDataSharingTest, NormalMatrices)
{
    Run(dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX);
}

// Equal dynamic overrides still need separate buffers; dirty colors must refresh on the next draw.
TEST_F(ModelVertexDataSharingTest, DynamicOverrides)
{
    Run(dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE);
}

// Local-space materials supply no world-position stream; sharing must preserve fallback values.
TEST_F(ModelVertexDataSharingTest, WorldPositionFallback)
{
    Run(dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION);
}

TEST_F(ModelTest, MorphTargetInstancedWeightsBatch)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, "/model/morph_instanced_attr.goc", dmHashString64("/morph_a"), 0, Point3(-1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, "/model/morph_instanced_attr.goc", dmHashString64("/morph_b"), 0, Point3(1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);
    ASSERT_NE(0, go_b);

    uint32_t component_type;
    dmGameObject::HComponent component_a;
    dmGameObject::HComponent component_b;
    dmGameObject::HComponentWorld world;

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go_a, dmHashString64("model"), &component_type, &component_a, &world));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go_b, dmHashString64("model"), &component_type, &component_b, &world));

    const float weights_a[] = { 0.25f, 0.75f };
    const float weights_b[] = { 0.50f, 0.125f };
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component_a, weights_a, DM_ARRAY_SIZE(weights_a));
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component_b, weights_b, DM_ARRAY_SIZE(weights_b));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void*    model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    uint8_t world_batch_count;
    uint8_t local_batch_count;
    uint8_t local_instanced_batch_count;
    dmGameSystem::GetModelWorldRenderBatchStats(model_world, &world_batch_count, &local_batch_count, &local_instanced_batch_count);
    ASSERT_EQ(0, world_batch_count);
    ASSERT_EQ(0, local_batch_count);
    ASSERT_EQ(1, local_instanced_batch_count);

    struct MorphInstanceData
    {
        float mtx_world[16];
        float mtx_normal[16];
        float morph_targets_weights[16];
    };

    dmRender::HBufferedRenderBuffer instance_buffer = 0;
    dmGameSystem::GetModelWorldInstanceRenderBuffer(model_world, &instance_buffer);
    ASSERT_NE((dmRender::HBufferedRenderBuffer)0, instance_buffer);
    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(instance_buffer));

    dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(instance_buffer, 0);
    dmGraphics::HVertexBuffer gfx_vx_buffer = (dmGraphics::HVertexBuffer) vx_buffer_handle;
    ASSERT_EQ(2u * sizeof(MorphInstanceData), dmGraphics::GetVertexBufferSize(vx_buffer_handle));

    const MorphInstanceData* instances = (const MorphInstanceData*) dmGraphics::TestGetVertexBufferData(gfx_vx_buffer);
    bool found_a = false;
    bool found_b = false;
    for (uint32_t i = 0; i < 2; ++i)
    {
        const float* weights = instances[i].morph_targets_weights;
        found_a |= dmMath::Abs(weights[0] - weights_a[0]) < EPSILON && dmMath::Abs(weights[1] - weights_a[1]) < EPSILON;
        found_b |= dmMath::Abs(weights[0] - weights_b[0]) < EPSILON && dmMath::Abs(weights[1] - weights_b[1]) < EPSILON;
        ASSERT_NEAR(0.0f, weights[2], EPSILON);
        ASSERT_NEAR(0.0f, weights[3], EPSILON);
    }
    ASSERT_TRUE(found_a);
    ASSERT_TRUE(found_b);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, InstancedRenderBufferUsesOneBackingPerDispatch)
{
    dmRender::HRenderContext render_context = (dmRender::HRenderContext) m_RenderContext;
    const bool multi_buffering_required = dmRender::TestGetMultiBufferingRequired(render_context);
    dmRender::TestSetMultiBufferingRequired(render_context, true);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/morph_instanced_attr.goc", dmHashString64("/model"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);

    const uint32_t dispatch_count = 3;
    for (uint32_t i = 0; i < dispatch_count; ++i)
    {
        dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
    }

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void* model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    dmRender::HBufferedRenderBuffer instance_buffer = 0;
    dmGameSystem::GetModelWorldInstanceRenderBuffer(model_world, &instance_buffer);
    ASSERT_NE((dmRender::HBufferedRenderBuffer)0, instance_buffer);
    ASSERT_EQ(dispatch_count, dmRender::TestGetBufferedBufferCount(instance_buffer));

    dmRender::TestSetMultiBufferingRequired(render_context, multi_buffering_required);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, SelectedMeshUsesInstantiatedMorphModelId)
{
    dmGameSystem::ModelResource* model_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/morph_selected.modelc", (void**)&model_resource));
    ASSERT_NE((dmGameSystem::ModelResource*)0, model_resource);
    ASSERT_EQ(1u, model_resource->m_Meshes.Size());

    const dmGameSystem::MeshInfo& mesh_info = model_resource->m_Meshes[0];
    ASSERT_EQ(dmHashString64("MorphSource"), mesh_info.m_Model->m_Id);
    ASSERT_EQ(dmHashString64("MorphedMesh"), mesh_info.m_MorphModelId);

    dmResource::Release(m_Factory, model_resource);
}

TEST_F(ModelTest, MorphTargetUniformWeightsSplitInstancedBatches)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, "/model/morph_instanced_legacy.goc", dmHashString64("/morph_a"), 0, Point3(-1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, "/model/morph_instanced_legacy.goc", dmHashString64("/morph_b"), 0, Point3(1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);
    ASSERT_NE(0, go_b);

    uint32_t component_type;
    dmGameObject::HComponent component_a;
    dmGameObject::HComponent component_b;
    dmGameObject::HComponentWorld world;

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go_a, dmHashString64("model"), &component_type, &component_a, &world));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go_b, dmHashString64("model"), &component_type, &component_b, &world));

    const float weights_a[] = { 0.25f, 0.75f };
    const float weights_b[] = { 0.50f, 0.125f };
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component_a, weights_a, DM_ARRAY_SIZE(weights_a));
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component_b, weights_b, DM_ARRAY_SIZE(weights_b));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void*    model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    uint8_t world_batch_count;
    uint8_t local_batch_count;
    uint8_t local_instanced_batch_count;
    dmGameSystem::GetModelWorldRenderBatchStats(model_world, &world_batch_count, &local_batch_count, &local_instanced_batch_count);
    ASSERT_EQ(0, world_batch_count);
    ASSERT_EQ(0, local_batch_count);
    ASSERT_EQ(2, local_instanced_batch_count);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// One model component can hold meshes with different morph target counts, but the blend weights are
// stored once per component. Each mesh must only apply as many of them as it has morph targets, the
// rest are ignored (model.set_blend_weights). Without the per mesh clamp the mesh with fewer targets
// keeps the extra weights and samples morph texture layers outside its own range, which corrupts it.
// morph_mixed_targets.gltf has one mesh with two targets and one with a single target.
TEST_F(ModelTest, MorphTargetInstancedWeightsClampedPerMesh)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/morph_mixed_targets_attr.goc", dmHashString64("/morph"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world));

    const float weights[] = { 0.25f, 0.75f };
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component, weights, DM_ARRAY_SIZE(weights));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void*    model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    struct MorphInstanceData
    {
        float mtx_world[16];
        float mtx_normal[16];
        float morph_targets_weights[16];
    };

    dmRender::HBufferedRenderBuffer instance_buffer = 0;
    dmGameSystem::GetModelWorldInstanceRenderBuffer(model_world, &instance_buffer);
    ASSERT_NE((dmRender::HBufferedRenderBuffer)0, instance_buffer);
    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(instance_buffer));

    // The meshes are rendered in separate batches, but both write into the same instance buffer.
    dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(instance_buffer, 0);
    dmGraphics::HVertexBuffer gfx_vx_buffer = (dmGraphics::HVertexBuffer) vx_buffer_handle;
    ASSERT_EQ(2u * sizeof(MorphInstanceData), dmGraphics::GetVertexBufferSize(vx_buffer_handle));

    const MorphInstanceData* instances = (const MorphInstanceData*) dmGraphics::TestGetVertexBufferData(gfx_vx_buffer);
    bool found_two_targets = false;
    bool found_one_target = false;
    for (uint32_t i = 0; i < 2; ++i)
    {
        const float* w = instances[i].morph_targets_weights;
        found_two_targets |= dmMath::Abs(w[0] - 0.25f) < EPSILON && dmMath::Abs(w[1] - 0.75f) < EPSILON;
        found_one_target  |= dmMath::Abs(w[0] - 0.25f) < EPSILON && dmMath::Abs(w[1]) < EPSILON;
        ASSERT_NEAR(0.0f, w[2], EPSILON);
        ASSERT_NEAR(0.0f, w[3], EPSILON);
    }
    ASSERT_TRUE(found_two_targets);
    ASSERT_TRUE(found_one_target);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Same per mesh clamp as above, but for materials that take the weights as a uniform instead of an
// instance attribute. The weights are written to a scratch constant buffer per render object.
TEST_F(ModelTest, MorphTargetUniformWeightsClampedPerMesh)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/morph_mixed_targets_legacy.goc", dmHashString64("/morph"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world));

    const float weights[] = { 0.25f, 0.75f };
    dmGameSystem::CompModelSetBlendWeights((dmGameSystem::ModelComponent*) component, weights, DM_ARRAY_SIZE(weights));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t model_type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc"));
    void*    model_world = dmGameObject::GetWorld(m_Collection, model_type);
    ASSERT_NE((void*)0, model_world);

    dmGameSystem::HComponentRenderConstants* constant_buffers = 0;
    uint32_t constant_buffer_count = 0;
    dmGameSystem::GetModelWorldScratchConstantBuffers(model_world, &constant_buffers, &constant_buffer_count);
    ASSERT_EQ(2u, constant_buffer_count);

    bool found_two_targets = false;
    bool found_one_target = false;
    for (uint32_t i = 0; i < constant_buffer_count; ++i)
    {
        dmRender::HNamedConstantBuffer buffer = dmGameSystem::GetRenderConstantsNamedBuffer(constant_buffers[i]);

        dmVMath::Vector4* values = 0;
        uint32_t num_values = 0;
        ASSERT_TRUE(dmRender::GetNamedConstant(buffer, dmRender::CONSTANT_MORPH_TARGETS_WEIGHTS, &values, &num_values));
        ASSERT_EQ(1u, num_values);

        found_two_targets |= dmMath::Abs(values[0].getX() - 0.25f) < EPSILON && dmMath::Abs(values[0].getY() - 0.75f) < EPSILON;
        found_one_target  |= dmMath::Abs(values[0].getX() - 0.25f) < EPSILON && dmMath::Abs(values[0].getY()) < EPSILON;
        ASSERT_NEAR(0.0f, values[0].getZ(), EPSILON);
        ASSERT_NEAR(0.0f, values[0].getW(), EPSILON);
    }
    ASSERT_TRUE(found_two_targets);
    ASSERT_TRUE(found_one_target);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, DynamicVertexAttributes)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);

    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;

    dmGameObject::Result res = dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    // Inspect the render data after render
    dmGraphics::HVertexBuffer vx_buffer;
    dmGraphics::HVertexDeclaration vx_decl;
    dmGraphics::HVertexDeclaration inst_decl;
    dmGameSystem::GetModelComponentAttributeRenderData(component, 0, &vx_buffer, &vx_decl, &inst_decl);

    ASSERT_EQ(4, vx_decl->m_StreamCount);
    ASSERT_EQ(dmHashString64("custom_color"), vx_decl->m_Streams[0].m_NameHash);
    ASSERT_EQ(dmHashString64("custom_transform"), vx_decl->m_Streams[1].m_NameHash);
    ASSERT_EQ(dmHashString64("custom_mat3"), vx_decl->m_Streams[2].m_NameHash);
    ASSERT_EQ(dmHashString64("custom_mat2"), vx_decl->m_Streams[3].m_NameHash);

    // Should be a cube with 24 vertices
    uint32_t exp_num_vertices = 24;
    uint32_t vertex_stride = dmGraphics::GetVertexDeclarationStride(vx_decl);
    uint32_t vx_buffer_size = dmGraphics::GetVertexBufferSize(vx_buffer);
    ASSERT_EQ(exp_num_vertices, vx_buffer_size / vertex_stride);

    uint32_t color_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("custom_color"));
    uint32_t transform_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("custom_transform"));
    uint32_t mat3_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("custom_mat3"));
    uint32_t mat2_offset = dmGraphics::GetVertexStreamOffset(vx_decl, dmHashString64("custom_mat2"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, color_offset);
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, transform_offset);
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, mat3_offset);
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, mat2_offset);

    const char* vx_data = (const char*) dmGraphics::MapVertexBuffer(m_GraphicsContext, vx_buffer, dmGraphics::BUFFER_ACCESS_READ_ONLY);

    // This should be the last value that the script "dynamic_vertex_attributes.script" sets
    const float exp_color[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
    const float exp_transform[16] = {
        1.0f, 2.0f, 3.0f, 4.0f,
        5.0f, 6.0f, 7.0f, 8.0f,
        9.0f, 10.0f, 11.0f, 12.0f,
        13.0f, 14.0f, 15.0f, 16.0f
    };
    const float exp_mat3[9] = { 1.0f, 2.0f, 3.0f, 5.0f, 6.0f, 7.0f, 9.0f, 10.0f, 11.0f };
    const float exp_mat2[4] = { 1.0f, 2.0f, 5.0f, 6.0f };

    for (int i = 0; i < exp_num_vertices; ++i)
    {
        const char* vertex = vx_data + i * vertex_stride;
        for (uint32_t element = 0; element < 4; ++element)
        {
            ASSERT_NEAR(exp_color[element], ReadUnalignedFloat(vertex + color_offset + element * sizeof(float)), EPSILON);
        }
        for (uint32_t element = 0; element < 16; ++element)
        {
            ASSERT_NEAR(exp_transform[element], ReadUnalignedFloat(vertex + transform_offset + element * sizeof(float)), EPSILON);
        }
        for (uint32_t element = 0; element < 9; ++element)
        {
            ASSERT_NEAR(exp_mat3[element], ReadUnalignedFloat(vertex + mat3_offset + element * sizeof(float)), EPSILON);
        }
        for (uint32_t element = 0; element < 4; ++element)
        {
            ASSERT_NEAR(exp_mat2[element], ReadUnalignedFloat(vertex + mat2_offset + element * sizeof(float)), EPSILON);
        }
    }

    dmGraphics::UnmapVertexBuffer(m_GraphicsContext, vx_buffer);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// In-place reloads of both the primary and secondary override must rebuild vertex data without growing the cache.
TEST_F(ModelTest, MeshAttributeRenderDataOverrideReload)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world));

    const char* sources[] = { "/model/material_local_vertexspace.materialc", "/model/dynamic_vertex_attributes.materialc" };
    const char* paths[] = { "/first.materialc", "/second.materialc" };
    void* bytes[2];
    uint32_t sizes[2];
    dmGameSystem::MaterialResource* overrides[2];
    dmRender::HMaterial handles[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, sources[i], &bytes[i], &sizes[i]));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, paths[i], bytes[i], sizes[i], (void**)&overrides[i]));
        handles[i] = overrides[i]->m_Material;
    }

    for (uint32_t pass = 0; pass < 3; ++pass)
    {
        for (uint32_t i = 0; i < 2; ++i)
        {
            uint32_t source = (i + pass) % 2;
            if (pass)
            {
                ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(paths[i]), bytes[source], sizes[source]));
                ASSERT_EQ(handles[i], overrides[i]->m_Material);
            }

            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmRender::ClearRenderObjects(m_RenderContext);
            dmRender::RenderListBegin(m_RenderContext);
            dmGameObject::Render(m_Collection);
            dmRender::RenderListEnd(m_RenderContext);
            dmRender::TestSetMaterial(m_RenderContext, handles[i]);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
            dmRender::TestSetMaterial(m_RenderContext, 0);
            ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(m_RenderContext));
            const dmRender::RenderObject* ro = dmRender::TestGetRenderObject(m_RenderContext, 0);
            ASSERT_EQ(source ? 4u : 1u, dmGraphics::GetVertexDeclarationStreamCount(ro->m_VertexDeclarations[1]));
        }

        uint32_t initialized_count = 0;
        ASSERT_EQ(2u, dmGameSystem::GetModelComponentAttributeRenderDataCount(component, &initialized_count));
        ASSERT_EQ(2u, initialized_count);
    }

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmResource::Release(m_Factory, overrides[i]);
        free(bytes[i]);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, MeshAttributeRenderDataPurge)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // First frame: update, post-update and render once to create attribute render data
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;

    dmGameObject::Result res = dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    dmGraphics::HVertexBuffer vx_buffer;
    dmGraphics::HVertexDeclaration vx_decl;
    dmGraphics::HVertexDeclaration inst_decl;

    // After first render, attribute render data must exist
    dmGameSystem::GetModelComponentAttributeRenderData(component, 0, &vx_buffer, &vx_decl, &inst_decl);
    ASSERT_NE((dmGraphics::HVertexBuffer)0, vx_buffer);
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, vx_decl);

    // Advance enough frames without rendering to trigger purge (~30 frames)
    const int kFrames = 40;
    for (int i = 0; i < kFrames; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    // After purge, the cached attribute data should have been released
    dmGameSystem::GetModelComponentAttributeRenderData(component, 0, &vx_buffer, &vx_decl, &inst_decl);
    ASSERT_EQ((dmGraphics::HVertexBuffer)0, vx_buffer);
    ASSERT_EQ((dmGraphics::HVertexDeclaration)0, vx_decl);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, MeshAttributeRenderDataStaysAliveAndBoundedAcrossFrameTickWrap)
{
    // Rendering with the model material and an override creates two attribute cache
    // entries. Both must stay initialized while used every frame, including past
    // the old 7-bit counter limit (127) and the frame tick wrap from 254 to 0.
    // After they expire, rendering again must reuse their slots so the cache stays bounded.
    dmGameSystem::MaterialResource* override_material_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/material_local_vertexspace.materialc", (void**) &override_material_resource));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world));

    dmRender::HRenderContext render_context = (dmRender::HRenderContext) m_RenderContext;
    const uint32_t frame_count = 300;
    for (uint32_t frame = 0; frame < frame_count; ++frame)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        uint32_t initialized_count = 0;
        if (frame > 0)
        {
            // Check before drawing: rendering could recreate an incorrectly purged
            // entry and hide the lifetime bug from the assertions after drawing.
            ASSERT_EQ(2u, dmGameSystem::GetModelComponentAttributeRenderDataCount(component, &initialized_count));
            ASSERT_EQ(2u, initialized_count);
        }

        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);

        dmRender::TestSetMaterial(render_context, 0);
        dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
        dmRender::TestSetMaterial(render_context, override_material_resource->m_Material);
        dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
        dmRender::TestSetMaterial(render_context, 0);

        ASSERT_EQ(2u, dmGameSystem::GetModelComponentAttributeRenderDataCount(component, &initialized_count));
        ASSERT_EQ(2u, initialized_count);
    }

    // Expire both entries, then render both materials again. The released
    // override entry must be reused instead of growing the cache.
    for (uint32_t frame = 0; frame < 32; ++frame)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    uint32_t initialized_count = 0;
    ASSERT_EQ(2u, dmGameSystem::GetModelComponentAttributeRenderDataCount(component, &initialized_count));
    ASSERT_EQ(0u, initialized_count);

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);

    dmRender::TestSetMaterial(render_context, 0);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
    dmRender::TestSetMaterial(render_context, override_material_resource->m_Material);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
    dmRender::TestSetMaterial(render_context, 0);

    ASSERT_EQ(2u, dmGameSystem::GetModelComponentAttributeRenderDataCount(component, &initialized_count));
    ASSERT_EQ(2u, initialized_count);

    dmResource::Release(m_Factory, override_material_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ModelTest, MeshAttributeRenderDataPurgeAcrossFrameTickWrap)
{
    // An entry last used near the end of the tick range must still expire after
    // more than 30 unused ticks, even when the counter wraps from 254 to 0.
    // Ordinary subtraction would produce a negative age after wrap and delay cleanup.
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/dynamic_vertex_attributes.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameSystem::SetModelWorldCurrentFrameTick(world, 240);

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    dmGraphics::HVertexBuffer vx_buffer;
    dmGraphics::HVertexDeclaration vx_decl;
    dmGraphics::HVertexDeclaration inst_decl;

    // The entry is still current on tick 240 and must survive this update.
    // This also catches truncation of the last-used tick to the old 7-bit field.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameSystem::GetModelComponentAttributeRenderData(component, 0, &vx_buffer, &vx_decl, &inst_decl);
    ASSERT_NE((dmGraphics::HVertexBuffer)0, vx_buffer);
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, vx_decl);

    // Advance without rendering through 254 -> 0 until the modular age exceeds
    // the purge limit, then verify that the cached GPU resources were released.
    for (uint32_t i = 0; i < 31; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    dmGameSystem::GetModelComponentAttributeRenderData(component, 0, &vx_buffer, &vx_decl, &inst_decl);
    ASSERT_EQ((dmGraphics::HVertexBuffer)0, vx_buffer);
    ASSERT_EQ((dmGraphics::HVertexDeclaration)0, vx_decl);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies missing textures use neutral factors while authored zero/nondefault factors are preserved.
TEST_F(ModelTest, PbrTextureFactorDefaults)
{
    PbrLegacyContextScope legacy_context(m_GraphicsContext);
    dmGameSystem::ModelResource* model = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_properties_textured.modelc", (void**)&model));
    ASSERT_EQ(1u, model->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials.m_Count);
    ASSERT_EQ(1u, model->m_Materials.Size());

    dmRigDDF::Material& source = model->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials[0];
    dmRigDDF::TextureView original_normal = source.m_Normaltexture;
    dmRigDDF::TextureView original_occlusion = source.m_Occlusiontexture;
    const dmGameSystem::MaterialInfo& material_info = model->m_Materials[0];
    struct TextureFactorCase
    {
        int32_t m_NormalIndex;
        int32_t m_OcclusionIndex;
        float   m_NormalScale;
        float   m_OcclusionStrength;
        float   m_ExpectedNormalScale;
        float   m_ExpectedOcclusionStrength;
    };
    const TextureFactorCase cases[] = {
        { -1, -1, 0.0f, 0.0f, 1.0f, 1.0f },
        {  0,  0, 0.0f, 0.0f, 0.0f, 0.0f },
        {  0,  0, 0.5f, 0.3f, 0.5f, 0.3f },
        { -1,  0, 0.0f, 0.0f, 1.0f, 0.0f },
        {  0, -1, 0.0f, 0.0f, 0.0f, 1.0f },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        source.m_Normaltexture.m_Texture.m_Index = cases[i].m_NormalIndex;
        source.m_Normaltexture.m_Scale = cases[i].m_NormalScale;
        source.m_Occlusiontexture.m_Texture.m_Index = cases[i].m_OcclusionIndex;
        source.m_Occlusiontexture.m_Scale = cases[i].m_OcclusionStrength;

        dmGameSystem::HComponentRenderConstants constants = 0;
        bool filled = dmGameSystem::FillPBRConstants(model, &constants, material_info.m_Material->m_Material, 0);
        source.m_Normaltexture = original_normal;
        source.m_Occlusiontexture = original_occlusion;
        ASSERT_TRUE(filled);

        dmRender::HConstant constant = 0;
        ASSERT_TRUE(dmGameSystem::GetRenderConstant(constants, dmHashString64("pbrNormalScaleAndOcclusionStrength"), &constant));
        uint32_t count = 0;
        dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &count);
        ASSERT_EQ(1u, count);
        dmVMath::Vector4 expected(cases[i].m_ExpectedNormalScale, cases[i].m_ExpectedOcclusionStrength, 0.0f, 0.0f);
        ASSERT_VEC4(expected, values[0]);
        dmGameSystem::DestroyRenderConstants(constants);
    }
    dmResource::Release(m_Factory, model);
}

// Repeated fallback fills must free removed texture overrides and preserve the component-owned source.
TEST_F(ModelTest, PbrFallbackTextureConstantOwnership)
{
    dmGameSystem::ModelResource* model = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_properties.modelc", (void**)&model));
    const char* paths[] = { "/model/pbr_legacy.materialc", "/model/pbr_custom.materialc" };
    const dmhash_t names[] = { dmHashString64("pbrCommonTextures"), dmHashString64("pbrMetallicRoughness.metallicRoughnessTextures") };
    Vector4 override_value(1.0f, 0.0f, 1.0f, 0.0f);
    dmGameSystem::HComponentRenderConstants overrides = dmGameSystem::CreateRenderConstants();
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        dmGameSystem::SetRenderConstant(overrides, names[i], &override_value, 1);
    }
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(paths); ++pass)
    {
        dmGameSystem::MaterialResource* material = 0;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[pass], (void**)&material));
        dmGameSystem::HComponentRenderConstants constants = 0;
        ASSERT_TRUE(dmGameSystem::FillPBRConstants(model, &constants, material->m_Material, 0));
        dmGameSystem::CopyRenderConstants(constants, overrides);
        for (uint32_t cycle = 0; cycle < 32; ++cycle)
        {
            dmRender::HConstant copies[DM_ARRAY_SIZE(names)];
            Vector4* values[DM_ARRAY_SIZE(names)];
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
            {
                ASSERT_TRUE(dmGameSystem::GetRenderConstant(constants, names[i], &copies[i]));
                uint32_t count;
                values[i] = dmRender::GetConstantValues(copies[i], &count);
                ASSERT_EQ(1u, count);
                ASSERT_VEC4(override_value, values[i][0]);
            }
            ASSERT_TRUE(dmGameSystem::FillPBRConstants(model, &constants, material->m_Material, 0));
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
            {
                dmRender::HConstant source;
                ASSERT_FALSE(dmGameSystem::GetRenderConstant(constants, names[i], &source));
#if defined(DM_SANITIZE_ADDRESS) && !defined(_MSC_VER)
                ASSERT_FALSE(__sanitizer_get_ownership(copies[i]));
                ASSERT_FALSE(__sanitizer_get_ownership(values[i]));
#endif
                ASSERT_TRUE(dmGameSystem::GetRenderConstant(overrides, names[i], &source));
                uint32_t count;
                Vector4* source_values = dmRender::GetConstantValues(source, &count);
                ASSERT_EQ(1u, count);
                ASSERT_VEC4(override_value, source_values[0]);
            }
            dmGameSystem::CopyRenderConstants(constants, overrides);
        }
        dmGameSystem::DestroyRenderConstants(constants);
        dmResource::Release(m_Factory, material);
    }
    dmGameSystem::DestroyRenderConstants(overrides);
    dmResource::Release(m_Factory, model);
}

// Verifies imported/default PBR constants, including factors used by glTF shading.
TEST_F(ModelTest, PbrProperties)
{
    PbrLegacyContextScope legacy_context(m_GraphicsContext);
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/model/pbr_properties.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);

    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    dmGameSystem::HComponentRenderConstants render_constants;

    ///////////////////////////////
    // Test 1: Test data properties
    ///////////////////////////////
    dmGameObject::Result res = dmGameObject::GetComponent(go, dmHashString64("model"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    GetModelComponentRenderConstants(component, 0, &render_constants);
    ASSERT_NE((dmGameSystem::HComponentRenderConstants)0, render_constants);

    dmRender::HConstant constant = 0;
    dmVMath::Vector4* values     = 0;
    uint32_t num_values          = 0;
    dmVMath::Vector4 exp;

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.baseColorFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.10f, 0.0f, 0.0f, 0.19f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicAndRoughnessFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.12f, 0.135f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    // NOTE! Blender uses a "metallic-roguhess" workflow, which means that the "specular" values here will be all 1.0
    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecularGlossiness.diffuseFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecularGlossiness.specularAndSpecularGlossinessFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrClearCoat.clearCoatAndClearCoatRoughnessFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.16f, 0.165f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrTransmission.transmissionFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.175f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrIor.ior"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.17f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecular.specularColorAndSpecularFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);

    // JG: I don't know where these values are coming from in blender, so I'm ignoring them for now. It's something like this:
    // exp = dmVMath::Vector4(0.25f, 0.166f, 0.166f, 1.0f);
    // ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrVolume.thicknessFactorAndAttenuationColor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.2f, 0.205f, 0.210f, 0.215f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrVolume.attenuationDistance"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.22f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSheen.sheenColorAndRoughnessFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.225f, 0.230f, 0.235f, 0.240f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrEmissiveStrength.emissiveStrength"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.245f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrEmissiveFactorAndStrength"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.03422500088214875f, 0.0f, 0.0f, 0.245f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrNormalScaleAndOcclusionStrength"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrIridescence.iridescenceFactorAndIorAndThicknessMinMax"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.25f, 1.255f, 0.260f, 0.265f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrAlphaCutoffAndDoubleSidedAndIsUnlit"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.25f, 1.0f, 1.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    // No textures in this material
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicRoughnessTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecularGlossiness.specularGlossinessTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrClearCoat.clearCoatTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrTransmission.transmissionTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecular.specularTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrVolume.volumeTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSheen.sheenTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrIridescence.iridescenceTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrCommonTextures"), &constant));

    ///////////////////////////////////
    // Test 2: Test texture properties
    ///////////////////////////////////
    res = dmGameObject::GetComponent(go, dmHashString64("model_textured"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    GetModelComponentRenderConstants(component, 0, &render_constants);
    ASSERT_NE((dmGameSystem::HComponentRenderConstants) 0, render_constants);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicRoughnessTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecularGlossiness.specularGlossinessTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrClearCoat.clearCoatTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 1.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrTransmission.transmissionTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSpecular.specularTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrVolume.volumeTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrSheen.sheenTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrIridescence.iridescenceTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrCommonTextures"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 1.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ///////////////////////////////////////////////////////
    // Test 3: Test fallback defaults for meshes with no material entries
    ///////////////////////////////////////////////////////
    res = dmGameObject::GetComponent(go, dmHashString64("model_no_materials"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    GetModelComponentRenderConstants(component, 0, &render_constants);
    ASSERT_NE((dmGameSystem::HComponentRenderConstants) 0, render_constants);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.baseColorFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicAndRoughnessFactor"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_TRUE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrAlphaCutoffAndDoubleSidedAndIsUnlit"), &constant));
    values = dmRender::GetConstantValues(constant, &num_values);
    exp = dmVMath::Vector4(0.5f, 0.0f, 0.0f, 0.0f);
    ASSERT_VEC4(exp, values[0]);

    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicRoughnessTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrCommonTextures"), &constant));

    ///////////////////////////////////////////////////////
    // Test 4: Test model texture bindings for meshes with no material entries
    ///////////////////////////////////////////////////////
    res = dmGameObject::GetComponent(go, dmHashString64("model_no_materials_textured"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    GetModelComponentRenderConstants(component, 0, &render_constants);
    ASSERT_NE((dmGameSystem::HComponentRenderConstants) 0, render_constants);

    // The no-material fallback uses default PBR material properties. Model-level texture
    // bindings do not create PBR texture presence constants without glTF material entries.
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrMetallicRoughness.metallicRoughnessTextures"), &constant));
    ASSERT_FALSE(dmGameSystem::GetRenderConstant(render_constants, dmHashString64("pbrCommonTextures"), &constant));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies one imported material has immutable, shared buffers for different compiled channel combinations.
TEST_F(ModelTest, PbrUniformBufferLayouts)
{
    ASSERT_TRUE(dmGraphics::IsContextFeatureSupported(m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    dmGameSystem::ModelResource* model = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_properties.modelc", (void**) &model));
    const char* paths[] = { "/model/pbr_common.materialc", "/model/pbr_metallic.materialc",
                            "/model/pbr_transmission.materialc", "/model/pbr_metallic_transmission.materialc", "/model/pbr.materialc" };
    const uint32_t sizes[] = { 64, 112, 96, 144, 400 };
    dmGameSystem::MaterialResource* materials[5] = {};
    dmRender::RenderObject objects[5];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[i], (void**) &materials[i]));
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[i]->m_Material, 0, &objects[i]));
        ASSERT_NE((dmRender::HUniformBufferBinding) 0, objects[i].m_UniformBuffers[0]);
        ASSERT_EQ(sizes[i], objects[i].m_UniformBuffers[0]->m_Size);
        const uint8_t* data = dmGraphics::TestGetUniformBufferData(objects[i].m_UniformBuffers[0]->m_Buffer);
        Vector4 value;
        memcpy(&value, data, sizeof(value));
        ASSERT_VEC4(Vector4(0.25f, 1.0f, 1.0f, 0.0f), value);
        memcpy(&value, data + 16, sizeof(value));
        ASSERT_VEC4(Vector4(0.0f), value); // No textures, including every unused flag.
        memcpy(&value, data + 48, sizeof(value));
        ASSERT_VEC4(Vector4(1.0f, 1.0f, 0.0f, 0.0f), value);
        dmRender::RenderObject another_instance;
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[i]->m_Material, 0, &another_instance));
        ASSERT_EQ(objects[i].m_UniformBuffers[0], another_instance.m_UniformBuffers[0]);
    }
    ASSERT_EQ(5u, model->m_MaterialBuffers.Size());
    Vector4 value;
    const uint8_t* transmission = dmGraphics::TestGetUniformBufferData(objects[2].m_UniformBuffers[0]->m_Buffer);
    memcpy(&value, transmission + 64, sizeof(value));
    ASSERT_VEC4(Vector4(0.175f, 0.0f, 0.0f, 0.0f), value);
    const uint8_t* combined = dmGraphics::TestGetUniformBufferData(objects[3].m_UniformBuffers[0]->m_Buffer);
    memcpy(&value, combined + 112, sizeof(value));
    ASSERT_VEC4(Vector4(0.175f, 0.0f, 0.0f, 0.0f), value);
    memcpy(&value, combined + 64, sizeof(value));
    ASSERT_VEC4(Vector4(0.10f, 0.0f, 0.0f, 0.19f), value);

    // A warm cache must not repack or re-upload, even if source memory changes.
    dmRigDDF::Material& source = model->m_RigScene->m_MeshSetRes->m_MeshSet->m_Materials[0];
    float original = source.m_Transmission.m_Transmissionfactor;
    source.m_Transmission.m_Transmissionfactor = 0.75f;
    dmRender::RenderObject cached;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[3]->m_Material, 0, &cached));
    ASSERT_EQ(objects[3].m_UniformBuffers[0], cached.m_UniformBuffers[0]);
    memcpy(&value, combined + 112, sizeof(value));
    ASSERT_VEC4(Vector4(0.175f, 0.0f, 0.0f, 0.0f), value);
    dmGameSystem::DeleteModelMaterialBuffers(m_GraphicsContext, model);
    dmRender::RenderObject replacement;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[3]->m_Material, 0, &replacement));
    combined = dmGraphics::TestGetUniformBufferData(replacement.m_UniformBuffers[0]->m_Buffer);
    memcpy(&value, combined + 112, sizeof(value));
    source.m_Transmission.m_Transmissionfactor = original;
    ASSERT_VEC4(Vector4(0.75f, 0.0f, 0.0f, 0.0f), value);
    ASSERT_EQ(1u, model->m_MaterialBuffers.Size());
    // Model reload must invalidate embedded material data even with no live component.
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/model/pbr_properties.modelc", 0));
    ASSERT_EQ(0u, model->m_MaterialBuffers.Size());
    dmRender::RenderObject after_reload;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[3]->m_Material, 0, &after_reload));
    combined = dmGraphics::TestGetUniformBufferData(after_reload.m_UniformBuffers[0]->m_Buffer);
    memcpy(&value, combined + 112, sizeof(value));
    ASSERT_VEC4(Vector4(0.175f, 0.0f, 0.0f, 0.0f), value);
    // In-memory resource replacement has no filename in its reload notification.
    dmArray<uint8_t> model_bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(model->m_Model,
                                                          dmModelDDF::Model::m_DDFDescriptor, model_bytes));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64("/model/pbr_properties.modelc"),
                                                             model_bytes.Begin(), model_bytes.Size()));
    ASSERT_EQ(0u, model->m_MaterialBuffers.Size());
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[3]->m_Material, 0, &after_reload));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, paths[3], 0));
    ASSERT_EQ(0u, model->m_MaterialBuffers.Size());
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        dmResource::Release(m_Factory, materials[i]);
    }
    dmResource::Release(m_Factory, model);
}

// Cache growth must preserve binding addresses and distinguish source materials and shader programs.
TEST_F(ModelTest, PbrUniformBufferCacheGrowth)
{
    dmGameSystem::ModelResource* model = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_properties.modelc", (void**)&model));
    dmRigDDF::MeshSet* mesh_set = model->m_RigScene->m_MeshSetRes->m_MeshSet;
    dmRigDDF::Material* original_materials = mesh_set->m_Materials.m_Data;
    uint32_t original_count = mesh_set->m_Materials.m_Count;
    const uint32_t material_count = 64;
    dmRigDDF::Material sources[material_count];
    for (uint32_t i = 0; i < material_count; ++i)
    {
        sources[i] = original_materials[0];
        sources[i].m_Alphacutoff = (float)i / material_count;
    }
    mesh_set->m_Materials.m_Data = sources;
    mesh_set->m_Materials.m_Count = material_count;
    const char* paths[] = { "/model/pbr_metallic.materialc", "/model/pbr_transmission.materialc" };
    const uint32_t sizes[] = { 112, 96 };
    dmGameSystem::MaterialResource* materials[DM_ARRAY_SIZE(paths)] = {};
    dmRender::RenderObject objects[DM_ARRAY_SIZE(paths)][material_count];
    for (uint32_t p = 0; p < DM_ARRAY_SIZE(paths); ++p)
    {
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[p], (void**)&materials[p]));
        for (uint32_t i = 0; i < material_count; ++i)
        {
            ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[p]->m_Material, i, &objects[p][i]));
        }
    }
    mesh_set->m_Materials.m_Data = original_materials;
    mesh_set->m_Materials.m_Count = original_count;
    ASSERT_EQ(material_count * DM_ARRAY_SIZE(paths), model->m_MaterialBuffers.Size());
    ASSERT_EQ(model->m_MaterialBuffers.Size(), model->m_MaterialBufferIndex.Size());
    for (uint32_t p = 0; p < DM_ARRAY_SIZE(paths); ++p)
    {
        for (uint32_t i = 0; i < material_count; ++i)
        {
            dmRender::RenderObject cached;
            ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[p]->m_Material, i, &cached));
            ASSERT_EQ(objects[p][i].m_UniformBuffers[0], cached.m_UniformBuffers[0]);
            ASSERT_EQ(sizes[p], cached.m_UniformBuffers[0]->m_Size);
            const uint8_t* data = dmGraphics::TestGetUniformBufferData(cached.m_UniformBuffers[0]->m_Buffer);
            Vector4 common;
            memcpy(&common, data, sizeof(common));
            ASSERT_EQ((float)i / material_count, common.getX());
        }
    }
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/model/pbr_properties.modelc", 0));
    ASSERT_EQ(0u, model->m_MaterialBuffers.Size());
    ASSERT_EQ(0u, model->m_MaterialBufferIndex.Size());
    dmRender::RenderObject replacement;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, model, materials[0]->m_Material, 0, &replacement));
    const uint8_t* data = dmGraphics::TestGetUniformBufferData(replacement.m_UniformBuffers[0]->m_Buffer);
    Vector4 common;
    memcpy(&common, data, sizeof(common));
    ASSERT_EQ(0.25f, common.getX());
    for (uint32_t p = 0; p < DM_ARRAY_SIZE(paths); ++p)
    {
        dmResource::Release(m_Factory, materials[p]);
    }
    dmResource::Release(m_Factory, model);
}

class PbrShaderReloadTest : public ModelTest
{
    public:
    dmGameSystem::ModelResource*              m_Model;
    dmGameSystem::MaterialResource*           m_Material;
    dmGraphics::ShaderDesc*                   m_Shader;
    dmGraphics::ShaderDesc::ResourceTypeInfo* m_PbrType;
    dmhash_t                                  m_ProgramPath;

    void SetUp() override
    {
        m_Model = 0;
        m_Material = 0;
        m_Shader = 0;
        ModelTest::SetUp();
        const char* material_path = "/model/pbr_metallic_transmission.materialc";
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_properties.modelc", (void**) &m_Model));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, material_path, (void**) &m_Material));

        void* material_bytes;
        uint32_t material_size;
        dmRenderDDF::MaterialDesc* material;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, material_path, &material_bytes, &material_size));
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage<dmRenderDDF::MaterialDesc>(material_bytes, material_size, &material));
        free(material_bytes);
        m_ProgramPath = dmHashString64(material->m_Program);

        void* shader_bytes;
        uint32_t shader_size;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, material->m_Program, &shader_bytes, &shader_size));
        dmDDF::FreeMessage(material);
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage<dmGraphics::ShaderDesc>(shader_bytes, shader_size, &m_Shader));
        free(shader_bytes);

        m_PbrType = 0;
        for (uint32_t i = 0; i < m_Shader->m_Reflection.m_UniformBuffers.m_Count; ++i)
        {
            const dmGraphics::ShaderDesc::ResourceBinding& binding = m_Shader->m_Reflection.m_UniformBuffers[i];
            if (binding.m_NameHash == dmHashString64("PbrMaterial"))
            {
                m_PbrType = &m_Shader->m_Reflection.m_Types[binding.m_Type.m_Type.m_TypeIndex];
                break;
            }
        }
        ASSERT_NE((dmGraphics::ShaderDesc::ResourceTypeInfo*) 0, m_PbrType);
        ASSERT_EQ(6u, m_PbrType->m_Members.m_Count);
        ASSERT_EQ(dmHashString64("pbrMetallicRoughness"), m_PbrType->m_Members[4].m_NameHash);
        ASSERT_EQ(dmHashString64("pbrTransmission"), m_PbrType->m_Members[5].m_NameHash);
        dmRender::RenderObject ro;
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &ro));
    }

    void TearDown() override
    {
        dmDDF::FreeMessage(m_Shader);
        if (m_Material)
        {
            dmResource::Release(m_Factory, m_Material);
        }
        if (m_Model)
        {
            dmResource::Release(m_Factory, m_Model);
        }
        ModelTest::TearDown();
    }

    void ReloadShader()
    {
        dmArray<uint8_t> bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(m_Shader, dmGraphics::ShaderDesc::m_DDFDescriptor, bytes));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, m_ProgramPath, bytes.Begin(), bytes.Size()));
        ASSERT_EQ(0u, m_Model->m_MaterialBuffers.Size());
        ASSERT_EQ(0u, m_Model->m_MaterialBufferIndex.Size());
        dmRenderDDF::MaterialDesc::PbrParameters parameters;
        dmRender::GetMaterialPBRParameters(m_Material->m_Material, &parameters);
        ASSERT_TRUE(parameters.m_HasFixedLayout); // Shader-only reload leaves the compiled material metadata unchanged.
    }
};

// A direct graphics reload must retire every stale cache entry while preserving other programs' bindings.
TEST_F(PbrShaderReloadTest, DirectProgramReloadInvalidatesCache)
{
    dmGameSystem::MaterialResource* other_material = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/model/pbr_common.materialc", (void**)&other_material));
    dmRender::RenderObject other;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, other_material->m_Material, 0, &other));
    for (uint32_t i = 1; i < 16; ++i)
    {
        dmRender::RenderObject object;
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, i, &object));
    }
    ASSERT_EQ(17u, m_Model->m_MaterialBuffers.Size());
    dmGraphics::HProgram program = dmRender::GetMaterialProgram(m_Material->m_Material);
    for (uint32_t cycle = 0; cycle < 3; ++cycle)
    {
        ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, m_Shader, 0, 0));
        dmRender::RenderObject reloaded;
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &reloaded));
        ASSERT_EQ(2u, m_Model->m_MaterialBuffers.Size());
        ASSERT_EQ(2u, m_Model->m_MaterialBufferIndex.Size());
        dmRender::RenderObject cached;
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, other_material->m_Material, 0, &cached));
        ASSERT_EQ(other.m_UniformBuffers[0], cached.m_UniformBuffers[0]);
        ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &cached));
        ASSERT_EQ(reloaded.m_UniformBuffers[0], cached.m_UniformBuffers[0]);
    }
    dmResource::Release(m_Factory, other_material);
}

// Shader-only reload must reject reordered common fields instead of uploading values at stale offsets.
TEST_F(PbrShaderReloadTest, RejectChangedCommonLayout)
{
    dmGraphics::ShaderDesc::ResourceMember first = m_PbrType->m_Members[0];
    dmGraphics::ShaderDesc::ResourceMember second = m_PbrType->m_Members[1];
    m_PbrType->m_Members[0] = second;
    m_PbrType->m_Members[0].m_Offset = first.m_Offset;
    m_PbrType->m_Members[1] = first;
    m_PbrType->m_Members[1].m_Offset = second.m_Offset;
    ReloadShader();
    dmRender::RenderObject ro;
    ASSERT_FALSE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &ro));
    ASSERT_EQ(0u, m_Model->m_MaterialBuffers.Size());
    ASSERT_EQ((dmRender::HUniformBufferBinding) 0, ro.m_UniformBuffers[0]);

    // A subsequent compatible reload restores buffer creation and the original values.
    m_PbrType->m_Members[0] = first;
    m_PbrType->m_Members[1] = second;
    ReloadShader();
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &ro));
    const uint8_t* data = dmGraphics::TestGetUniformBufferData(ro.m_UniformBuffers[0]->m_Buffer);
    Vector4 alpha;
    memcpy(&alpha, data, sizeof(alpha));
    ASSERT_VEC4(Vector4(0.25f, 1.0f, 1.0f, 0.0f), alpha);
}

// Reloaded channels must preserve field names, types, counts and offsets before native struct copies are allowed.
TEST_F(PbrShaderReloadTest, RejectChangedChannelLayout)
{
    dmGraphics::ShaderDesc::ResourceMember& channel = m_PbrType->m_Members[4];
    dmGraphics::ShaderDesc::ResourceTypeInfo& type = m_Shader->m_Reflection.m_Types[channel.m_Type.m_Type.m_TypeIndex];
    dmGraphics::ShaderDesc::ResourceMember original_channel = channel;
    dmGraphics::ShaderDesc::ResourceMember first = type.m_Members[0];
    dmGraphics::ShaderDesc::ResourceMember second = type.m_Members[1];
    uint32_t count = type.m_Members.m_Count;
    for (uint32_t i = 0; i < 6; ++i)
    {
        channel = original_channel;
        type.m_Members[0] = first;
        type.m_Members[1] = second;
        type.m_Members.m_Count = count;
        switch (i)
        {
            case 0:
            {
                type.m_Members[0] = second;
                type.m_Members[0].m_Offset = first.m_Offset;
                type.m_Members[1] = first;
                type.m_Members[1].m_Offset = second.m_Offset;
                break;
            }
            case 1:
            {
                type.m_Members[0].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
                break;
            }
            case 2:
            {
                type.m_Members[0].m_ElementCount = 2;
                break;
            }
            case 3:
            {
                type.m_Members.m_Count = count - 1;
                break;
            }
            case 4:
            {
                channel.m_ElementCount = 2;
                break;
            }
            case 5:
            {
                type.m_Members[1].m_Offset += sizeof(Vector4);
                break;
            }
        }
        ReloadShader();
        dmRender::RenderObject ro;
        ASSERT_FALSE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &ro));
        ASSERT_EQ(0u, m_Model->m_MaterialBuffers.Size());
        ASSERT_EQ((dmRender::HUniformBufferBinding) 0, ro.m_UniformBuffers[0]);
    }
    type.m_Members.m_Count = count;
}

// Compatible shader reloads may reorder whole channels and must repack and cache their data at the new offsets.
TEST_F(PbrShaderReloadTest, AcceptReorderedChannels)
{
    dmGraphics::ShaderDesc::ResourceMember metallic = m_PbrType->m_Members[4];
    dmGraphics::ShaderDesc::ResourceMember transmission = m_PbrType->m_Members[5];
    m_PbrType->m_Members[4] = transmission;
    m_PbrType->m_Members[4].m_Offset = 64;
    m_PbrType->m_Members[5] = metallic;
    m_PbrType->m_Members[5].m_Offset = 96;
    ReloadShader();
    dmRender::RenderObject ro;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &ro));
    const uint8_t* data = dmGraphics::TestGetUniformBufferData(ro.m_UniformBuffers[0]->m_Buffer);
    Vector4 value;
    memcpy(&value, data + 64, sizeof(value));
    ASSERT_VEC4(Vector4(0.175f, 0.0f, 0.0f, 0.0f), value);
    memcpy(&value, data + 96, sizeof(value));
    ASSERT_VEC4(Vector4(0.10f, 0.0f, 0.0f, 0.19f), value);
    dmRender::RenderObject cached;
    ASSERT_TRUE(dmGameSystem::SetModelMaterialBuffer(m_GraphicsContext, m_Model, m_Material->m_Material, 0, &cached));
    ASSERT_EQ(ro.m_UniformBuffers[0], cached.m_UniformBuffers[0]);
}

// Verifies real model draws use shared immutable buffers and never create PBR render constants on a UBO context.
TEST_F(ModelTest, PbrUniformBufferDraws)
{
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, "/model/pbr_properties.goc", dmHashString64("/first"), 0, Point3(0), Quat::identity(), Vector3(1));
    dmGameObject::HInstance second = Spawn(m_Factory, m_Collection, "/model/pbr_properties.goc", dmHashString64("/second"), 0, Point3(1, 0, 0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_NE((dmGameObject::HInstance)0, second);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_GT(dmRender::TestGetRenderObjectCount(m_RenderContext), 1u);
    uint32_t shared_pairs = 0;
    for (uint32_t i = 0; i < dmRender::TestGetRenderObjectCount(m_RenderContext); ++i)
    {
        const dmRender::RenderObject* object = dmRender::TestGetRenderObject(m_RenderContext, i);
        ASSERT_NE((dmRender::HUniformBufferBinding) 0, object->m_UniformBuffers[0]);
        ASSERT_EQ((dmRender::HNamedConstantBuffer)0, object->m_ConstantBuffer);
        ASSERT_TRUE(dmGraphics::TestWasUniformBufferUsed(object->m_UniformBuffers[0]->m_Buffer));
        for (uint32_t j = 0; j < i; ++j)
        {
            shared_pairs += object->m_UniformBuffers[0] == dmRender::TestGetRenderObject(m_RenderContext, j)->m_UniformBuffers[0];
        }
    }
    ASSERT_GT(shared_pairs, 0u);
    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(first, dmHashString64("model"), &component_type, &component, &world));
    dmGameSystem::HComponentRenderConstants constants;
    GetModelComponentRenderConstants(component, 0, &constants);
    ASSERT_EQ((dmGameSystem::HComponentRenderConstants)0, constants);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Custom layouts and older compiled metadata must keep named constants on UBO contexts, including script overrides.
TEST_F(ModelTest, PbrCustomLayoutsUseNamedConstants)
{
    ASSERT_TRUE(dmGraphics::IsContextFeatureSupported(m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/pbr_properties.goc", dmHashString64("/pbr"), 0, Point3(0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    const char* paths[] = { "/model/pbr_legacy.materialc", "/model/pbr_custom.materialc", "/model/pbr_metallic.materialc", "/model/pbr_metallic.materialc" };
    const Vector4 tint(0.2f, 0.3f, 0.4f, 1.0f);
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(paths); ++pass)
    {
        dmGameSystem::MaterialResource* material;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[pass], (void**)&material));
        dmRenderDDF::MaterialDesc::PbrParameters parameters;
        dmRender::GetMaterialPBRParameters(material->m_Material, &parameters);
        ASSERT_TRUE(parameters.m_HasParameters);
        ASSERT_TRUE(parameters.m_HasMetallicRoughness);
        ASSERT_EQ(pass >= 2, parameters.m_HasFixedLayout != 0);
        if (pass == 3)
        {
            // Resources compiled before this flag was added must also use the compatibility path.
            parameters.m_HasFixedLayout = false;
            dmRender::SetMaterialPBRParameters(material->m_Material, &parameters);
        }
        dmGameObject::PropertyOptions options;
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("model"), dmHashString64("material"), options, dmGameObject::PropertyVar(dmHashString64(paths[pass]))));
        if (pass == 1)
        {
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("model"), dmHashString64("customTint"), options, dmGameObject::PropertyVar(tint)));
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmRender::ClearRenderObjects(m_RenderContext);
        dmRender::RenderListBegin(m_RenderContext);
        ASSERT_TRUE(dmGameObject::Render(m_Collection));
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_NONE));
        uint32_t matched = 0;
        for (uint32_t i = 0; i < dmRender::TestGetRenderObjectCount(m_RenderContext); ++i)
        {
            const dmRender::RenderObject* object = dmRender::TestGetRenderObject(m_RenderContext, i);
            if (object->m_Material != material->m_Material)
            {
                continue;
            }
            ++matched;
            ASSERT_EQ(pass == 2, object->m_UniformBuffers[0] != 0);
            if (pass != 2)
            {
                ASSERT_NE((dmRender::HNamedConstantBuffer)0, object->m_ConstantBuffer);
                Vector4* values;
                uint32_t count;
                ASSERT_TRUE(dmRender::GetNamedConstant(object->m_ConstantBuffer, dmHashString64("pbrMetallicRoughness.baseColorFactor"), &values, &count));
                ASSERT_EQ(1u, count);
                ASSERT_VEC4(Vector4(0.10f, 0.0f, 0.0f, 0.19f), values[0]);
                if (pass == 1)
                {
                    ASSERT_TRUE(dmRender::GetNamedConstant(object->m_ConstantBuffer, dmHashString64("customTint"), &values, &count));
                    ASSERT_EQ(1u, count);
                    ASSERT_VEC4(tint, values[0]);
                }
            }
        }
        ASSERT_GT(matched, 0u);
        if (pass == 3)
        {
            parameters.m_HasFixedLayout = true;
            dmRender::SetMaterialPBRParameters(material->m_Material, &parameters);
        }
        dmResource::Release(m_Factory, material);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}
