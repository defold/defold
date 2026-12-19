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

#include <graphics/graphics_test.hpp>
#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <testmain/testmain.h>
#include <dlib/hash.h>
#include <dlib/math.h>
#include <script/script.h>
#include <platform/window.hpp>

#include "render/render.h"
#include "render/render_private.h"

#include <graphics/test_graphics_util.h>

#define ASSERT_EPS 0.0001f

using namespace dmVMath;

namespace dmGraphics
{
    extern const Vector4& GetConstantV4Ptr(dmGraphics::HContext context, dmGraphics::HUniformLocation base_register);
}

// Reinitialized stencil state must produce the same text batch key despite old padding bits.
TEST(StencilTestParams, StableBatchKey)
{
    dmRender::StencilTestParams first;
    dmRender::StencilTestParams second;
    memset(&first, 0x55, sizeof(first));
    memset(&second, 0xaa, sizeof(second));
    first.Init();
    second.Init();
    ASSERT_EQ(dmHashBuffer64(&first, sizeof(first)), dmHashBuffer64(&second, sizeof(second)));
    second.m_Ref = 1;
    ASSERT_NE(dmHashBuffer64(&first, sizeof(first)), dmHashBuffer64(&second, sizeof(second)));
}

class RenderProgramTestBase : public jc_test_base_class
{
public:
    HWindow                       m_Window;
    dmGraphics::HContext          m_GraphicsContext;
    dmRender::HRenderContext      m_RenderContext;
    dmRender::RenderContextParams m_Params;

    void SetUp() override
    {
        dmGraphics::InstallAdapter();

        WindowCreateParams win_params;
        WindowCreateParamsInitialize(&win_params);
        win_params.m_Width = 20;
        win_params.m_Height = 10;
        win_params.m_ContextAlphabits = 8;

        m_Window = dmPlatform::NewWindow();
        dmPlatform::OpenWindow(m_Window, win_params);

        dmGraphics::ContextParams graphics_context_params;
        graphics_context_params.m_Window = m_Window;

        m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);

        dmScript::ContextParams script_context_params = {};
        script_context_params.m_GraphicsContext = m_GraphicsContext;
        m_Params.m_ScriptContext = dmScript::NewContext(script_context_params);
        m_Params.m_MaxCharacters = 256;
        m_Params.m_MaxBatches    = 128;
        m_RenderContext          = dmRender::NewRenderContext(m_GraphicsContext, m_Params);
    }
    void TearDown() override
    {
        dmRender::DeleteRenderContext(m_RenderContext, 0);
        dmGraphics::CloseWindow(m_GraphicsContext);
        dmGraphics::DeleteContext(m_GraphicsContext);
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
        dmScript::DeleteContext(m_Params.m_ScriptContext);

    }
};

class dmRenderMaterialTest : public RenderProgramTestBase {};
class dmRenderComputeTest : public RenderProgramTestBase {};

TEST_F(dmRenderMaterialTest, TestTags)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    dmhash_t tags[] = {dmHashString64("tag1"), dmHashString64("tag2")};
    dmRender::SetMaterialTags(material, DM_ARRAY_SIZE(tags), tags);
    ASSERT_EQ(dmHashBuffer32(tags, DM_ARRAY_SIZE(tags)*sizeof(tags[0])), dmRender::GetMaterialTagListKey(material));

    dmGraphics::DeleteProgram(m_GraphicsContext, program);

    dmRender::DeleteMaterial(m_RenderContext, material);
}

TEST_F(dmRenderMaterialTest, TestMaterialConstants)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;

    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "uniform vec4 tint;\n", 19);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    shader_desc_builder.AddTypeMember("tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddUniformBuffer("tint", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    // Constants buffer
    dmRender::HNamedConstantBuffer constants = dmRender::NewNamedConstantBuffer();
    Vector4 test_v(1.0f, 0.0f, 0.0f, 0.0f);
    dmRender::SetNamedConstant(constants, dmHashString64("tint"), &test_v, 1);

    // renderobject default setup
    dmRender::RenderObject ro;
    ro.m_Material = material;
    ro.m_ConstantBuffer = constants;

    // test setting constant
    dmGraphics::HProgram material_program = dmRender::GetMaterialProgram(material);
    dmGraphics::EnableProgram(m_GraphicsContext, material_program);

    dmGraphics::HUniformLocation tint = dmGraphics::FindUniformLocation(material_program, dmHashString64("tint"));

    ASSERT_EQ(0, tint);
    dmRender::ApplyNamedConstantBuffer(m_RenderContext, material, ro.m_ConstantBuffer, &ro);
    const Vector4& v = dmGraphics::GetConstantV4Ptr(m_GraphicsContext, tint);
    ASSERT_EQ(1.0f, v.getX());
    ASSERT_EQ(0.0f, v.getY());
    ASSERT_EQ(0.0f, v.getZ());
    ASSERT_EQ(0.0f, v.getW());

    dmRender::DeleteNamedConstantBuffer(constants);
    dmGraphics::DisableProgram(m_GraphicsContext);

    dmRender::DeleteMaterial(m_RenderContext, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Verifies normalized particle colors reduce the declaration stride while shaders retain vec4 inputs.
TEST_F(dmRenderMaterialTest, NormalizedParticleColorDeclaration)
{
    for (uint32_t paged = 0; paged < 2; ++paged)
    {
        dmGraphics::ShaderDescBuilder builder;
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "texcoord0", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
        builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "color", 2, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        if (paged)
            builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "page_index", 3, dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT);
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, builder.Get(), 0, 0);
        dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
        ASSERT_EQ(40u + paged * 4, dmGraphics::GetVertexDeclarationStride(dmRender::GetVertexDeclaration(material)));

        dmGraphics::VertexAttribute color = {};
        color.m_NameHash = dmHashString64("color");
        color.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR;
        color.m_DataType = dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE;
        color.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
        color.m_Normalize = true;
        dmRender::SetMaterialProgramAttributes(material, &color, 1);
        dmGraphics::VertexDeclaration* declaration = (dmGraphics::VertexDeclaration*) dmRender::GetVertexDeclaration(material);
        ASSERT_EQ(28u + paged * 4, dmGraphics::GetVertexDeclarationStride(declaration));
        ASSERT_EQ(dmGraphics::TYPE_UNSIGNED_BYTE, declaration->m_Streams[2].m_Type);
        ASSERT_EQ(4u, declaration->m_Streams[2].m_Size);
        ASSERT_TRUE(declaration->m_Streams[2].m_Normalize);
        dmRender::DeleteMaterial(m_RenderContext, material);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }
}

TEST_F(dmRenderMaterialTest, TestMaterialVertexAttributes)
{
    const char* vs_src = \
       "attribute vec4 attribute_one;\n \
        attribute vec2 attribute_two;\n \
        attribute float attribute_three;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vs_src, strlen(vs_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "attribute_one", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "attribute_two", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "attribute_three", 2, dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT);

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;

    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);

    ASSERT_NE((void*) 0x0, attributes);
    ASSERT_EQ(3, attribute_count);

    ASSERT_EQ(dmHashString64("attribute_one"), attributes[0].m_NameHash);
    ASSERT_EQ(4, attributes[0].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[0].m_DataType);

    ASSERT_EQ(dmHashString64("attribute_two"), attributes[1].m_NameHash);
    ASSERT_EQ(2, attributes[1].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[1].m_DataType);

    ASSERT_EQ(dmHashString64("attribute_three"), attributes[2].m_NameHash);
    ASSERT_EQ(1, attributes[2].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT, attributes[2].m_DataType);

    dmGraphics::VertexAttribute attribute_overrides[3] = {};

    // Reconfigure all streams and set new data
    uint8_t bytes_one[] = { 127, 32 };
    attribute_overrides[0].m_NameHash                      = dmHashString64("attribute_one");
    attribute_overrides[0].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2;
    attribute_overrides[0].m_DataType                      = dmGraphics::VertexAttribute::TYPE_BYTE;
    attribute_overrides[0].m_Values.m_BinaryValues.m_Data  = bytes_one;
    attribute_overrides[0].m_Values.m_BinaryValues.m_Count = 2;

    uint8_t bytes_two[] = { 4, 3, 2, 1 };
    attribute_overrides[1].m_NameHash                      = dmHashString64("attribute_two");
    attribute_overrides[1].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
    attribute_overrides[1].m_DataType                      = dmGraphics::VertexAttribute::TYPE_BYTE;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Data  = bytes_two;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Count = 4;

    uint8_t bytes_three[] = { 64, 32, 16 };
    attribute_overrides[2].m_NameHash                      = dmHashString64("attribute_three");
    attribute_overrides[2].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3;
    attribute_overrides[2].m_DataType                      = dmGraphics::VertexAttribute::TYPE_BYTE;
    attribute_overrides[2].m_Values.m_BinaryValues.m_Data  = bytes_three;
    attribute_overrides[2].m_Values.m_BinaryValues.m_Count = 3;

    dmRender::SetMaterialProgramAttributes(material, attribute_overrides, DM_ARRAY_SIZE(attribute_overrides));

    const uint8_t* value_ptr;
    uint32_t num_values;

    // ONE
    dmRender::GetMaterialProgramAttributeValues(material, 0, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[0].m_Values.m_BinaryValues.m_Count, num_values);
    ASSERT_EQ(0, memcmp(attribute_overrides[0].m_Values.m_BinaryValues.m_Data, value_ptr, num_values));

    // TWO
    dmRender::GetMaterialProgramAttributeValues(material, 1, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[1].m_Values.m_BinaryValues.m_Count, num_values);
    ASSERT_EQ(0, memcmp(attribute_overrides[1].m_Values.m_BinaryValues.m_Data, value_ptr, num_values));

    // THREE
    dmRender::GetMaterialProgramAttributeValues(material, 2, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[2].m_Values.m_BinaryValues.m_Count, num_values);
    ASSERT_EQ(0, memcmp(attribute_overrides[2].m_Values.m_BinaryValues.m_Data, value_ptr, num_values));

    // A partial layout change must move untouched neighbors, not expose stale or uninitialized bytes.
    float expanded_values[] = { 9.0f, 8.0f, 7.0f, 6.0f };
    attribute_overrides[1].m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Data = (uint8_t*)expanded_values;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Count = sizeof(expanded_values);
    dmRender::SetMaterialProgramAttributes(material, &attribute_overrides[1], 1);
    dmRender::GetMaterialProgramAttributeValues(material, 0, &value_ptr, &num_values);
    ASSERT_EQ(sizeof(bytes_one), num_values);
    ASSERT_EQ(0, memcmp(bytes_one, value_ptr, num_values));
    dmRender::GetMaterialProgramAttributeValues(material, 2, &value_ptr, &num_values);
    ASSERT_EQ(sizeof(bytes_three), num_values);
    ASSERT_EQ(0, memcmp(bytes_three, value_ptr, num_values));

    // Metadata-only updates preserve existing values and initialize added components.
    attribute_overrides[1].m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Data = 0;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Count = 0;
    dmRender::SetMaterialProgramAttributes(material, &attribute_overrides[1], 1);
    dmRender::GetMaterialProgramAttributeValues(material, 1, &value_ptr, &num_values);
    ASSERT_EQ(sizeof(expanded_values), num_values);
    ASSERT_EQ(0, memcmp(expanded_values, value_ptr, num_values));
    attribute_overrides[1].m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3;
    dmRender::SetMaterialProgramAttributes(material, &attribute_overrides[1], 1);
    dmRender::GetMaterialProgramAttributeValues(material, 1, &value_ptr, &num_values);
    ASSERT_EQ(9u * sizeof(float), num_values);
    ASSERT_EQ(0, memcmp(expanded_values, value_ptr, sizeof(expanded_values)));
    for (uint32_t i = 4; i < 9; ++i)
        ASSERT_EQ(0.0f, dmGraphics::VertexAttributeDataTypeToFloat(dmGraphics::VertexAttribute::TYPE_FLOAT, value_ptr + i * sizeof(float)));
    dmRender::GetMaterialProgramAttributeValues(material, 2, &value_ptr, &num_values);
    ASSERT_EQ(sizeof(bytes_three), num_values);
    ASSERT_EQ(0, memcmp(bytes_three, value_ptr, num_values));

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::DeleteMaterial(m_RenderContext, material);
}

// Preserve declared instance ownership when hardware fallback converts attributes
// to per-vertex data, including explicit overrides of default attribute settings.
TEST_F(dmRenderMaterialTest, TestMaterialInstanceNotSupported)
{
    const char* vs_src = \
       "attribute vec4 position;\n \
        attribute vec2 normal;\n \
        attribute mat3 mtx_normal;\n \
        attribute mat4 mtx_world;\n \
        attribute vec4 instance_color;\n";


    dmGraphics::HContext null_context = m_GraphicsContext;
    // Turn off all context features manually
    dmGraphics::TestSetContextFeatures(null_context, 0);

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vs_src, strlen(vs_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position",       0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "normal",         1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "mtx_normal",     2, dmGraphics::ShaderDesc::SHADER_TYPE_MAT3);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "mtx_world",      5, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "instance_color", 9, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;
    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
    ASSERT_EQ(5u, attribute_count);
    for (uint32_t i = 0; i < attribute_count; ++i)
    {
        ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, attributes[i].m_StepFunction);
        dmGraphics::VertexStepFunction requested = i == 2 || i == 3 ? dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE : dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
        ASSERT_EQ(requested, attributes[i].m_RequestedStepFunction);
    }

    dmGraphics::VertexAttribute overrides[2] = {};
    const float color[] = { 0.25f, 0.5f, 0.75f, 1.0f };
    const Matrix4 world_matrix = Matrix4::identity();
    overrides[0].m_NameHash = dmHashString64("instance_color");
    overrides[0].m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
    overrides[0].m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    overrides[0].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
    overrides[0].m_Values.m_BinaryValues.m_Data = (uint8_t*)color;
    overrides[0].m_Values.m_BinaryValues.m_Count = sizeof(color);
    overrides[1].m_NameHash = dmHashString64("mtx_world");
    overrides[1].m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
    overrides[1].m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    overrides[1].m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
    overrides[1].m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
    overrides[1].m_Values.m_BinaryValues.m_Data = (uint8_t*)&world_matrix;
    overrides[1].m_Values.m_BinaryValues.m_Count = sizeof(world_matrix);
    dmRender::SetMaterialProgramAttributes(material, overrides, DM_ARRAY_SIZE(overrides));

    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, attributes[3].m_RequestedStepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attributes[4].m_RequestedStepFunction);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, attributes[4].m_StepFunction);

    dmGraphics::HVertexDeclaration vx_decl_shared = dmRender::GetVertexDeclaration(material);
    dmGraphics::HVertexDeclaration vx_decl_vert = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    dmGraphics::HVertexDeclaration vx_decl_inst = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

    ASSERT_EQ(vx_decl_shared, vx_decl_vert);
    ASSERT_EQ((void*) 0, vx_decl_inst);

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::DeleteMaterial(m_RenderContext, material);
}

TEST_F(dmRenderMaterialTest, TestMaterialInstanceAttributes)
{
    const char* vs_src = \
       "attribute vec4 position;\n \
        attribute vec2 normal;\n \
        attribute mat3 mtx_normal;\n \
        attribute mat4 mtx_world;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vs_src, strlen(vs_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position",   0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "normal",     1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "mtx_normal", 2, dmGraphics::ShaderDesc::SHADER_TYPE_MAT3);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "mtx_world",  3, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    const dmGraphics::VertexAttributeInfo* attributes;
    uint32_t attribute_count;

    dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);

    ASSERT_NE((void*) 0x0, attributes);
    ASSERT_EQ(4, attribute_count);

    ASSERT_EQ(dmHashString64("position"),                    attributes[0].m_NameHash);
    ASSERT_EQ(4,                                             attributes[0].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, attributes[0].m_VectorType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT,       attributes[0].m_DataType);

    ASSERT_EQ(dmHashString64("normal"),                      attributes[1].m_NameHash);
    ASSERT_EQ(2,                                             attributes[1].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, attributes[1].m_VectorType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT,       attributes[1].m_DataType);

    ASSERT_EQ(dmHashString64("mtx_normal"),                  attributes[2].m_NameHash);
    ASSERT_EQ(9,                                             attributes[2].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3, attributes[2].m_VectorType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT,       attributes[2].m_DataType);

    ASSERT_EQ(dmHashString64("mtx_world"),                   attributes[3].m_NameHash);
    ASSERT_EQ(16,                                            attributes[3].m_ElementCount);
    ASSERT_EQ(dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4, attributes[3].m_VectorType);
    ASSERT_EQ(dmGraphics::VertexAttribute::TYPE_FLOAT,       attributes[3].m_DataType);

    dmGraphics::HVertexDeclaration vx_decl_shared = dmRender::GetVertexDeclaration(material);
    dmGraphics::HVertexDeclaration vx_decl        = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    ASSERT_NE((void*) 0x0, vx_decl);
    ASSERT_NE(vx_decl_shared, vx_decl);

    ASSERT_EQ(2,                                       vx_decl->m_StreamCount);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, vx_decl->m_StepFunction);

    ASSERT_EQ(dmHashString64("position"), vx_decl->m_Streams[0].m_NameHash);
    ASSERT_EQ(4,                          vx_decl->m_Streams[0].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT,     vx_decl->m_Streams[0].m_Type);

    ASSERT_EQ(dmHashString64("normal"),   vx_decl->m_Streams[1].m_NameHash);
    ASSERT_EQ(2,                          vx_decl->m_Streams[1].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT,     vx_decl->m_Streams[1].m_Type);

    dmGraphics::HVertexDeclaration inst_decl = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
    ASSERT_NE((void*) 0x0, inst_decl);

    ASSERT_EQ(2,                                         inst_decl->m_StreamCount);
    ASSERT_EQ(dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, inst_decl->m_StepFunction);

    ASSERT_EQ(dmHashString64("mtx_normal"), inst_decl->m_Streams[0].m_NameHash);
    ASSERT_EQ(9,                            inst_decl->m_Streams[0].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT,       inst_decl->m_Streams[0].m_Type);

    ASSERT_EQ(dmHashString64("mtx_world"), inst_decl->m_Streams[1].m_NameHash);
    ASSERT_EQ(16,                          inst_decl->m_Streams[1].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT,      inst_decl->m_Streams[1].m_Type);

    // Override the attributes with custom values and settings
    dmGraphics::VertexAttribute attribute_overrides[4] = {};

    uint8_t bytes_position[] = { 127, 32 };
    attribute_overrides[0].m_NameHash                      = dmHashString64("position");
    attribute_overrides[0].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2;
    attribute_overrides[0].m_DataType                      = dmGraphics::VertexAttribute::TYPE_BYTE;
    attribute_overrides[0].m_Values.m_BinaryValues.m_Data  = bytes_position;
    attribute_overrides[0].m_Values.m_BinaryValues.m_Count = sizeof(bytes_position);

    uint8_t bytes_normal[] = { 4, 3, 2, 1 };
    attribute_overrides[1].m_NameHash                      = dmHashString64("normal");
    attribute_overrides[1].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
    attribute_overrides[1].m_DataType                      = dmGraphics::VertexAttribute::TYPE_BYTE;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Data  = bytes_normal;
    attribute_overrides[1].m_Values.m_BinaryValues.m_Count = sizeof(bytes_normal);

    float bytes_mtx_normal_2x2[2][2] = { { 1.0f, 2.0f }, { 3.0f, 4.0f } };
    attribute_overrides[2].m_NameHash                      = dmHashString64("mtx_normal");
    attribute_overrides[2].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2;
    attribute_overrides[2].m_DataType                      = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute_overrides[2].m_Values.m_BinaryValues.m_Data  = (uint8_t*) bytes_mtx_normal_2x2;
    attribute_overrides[2].m_Values.m_BinaryValues.m_Count = sizeof(bytes_mtx_normal_2x2);

    float bytes_mtx_world_3x3[3][3] = { { 1.0f, 2.0f, 3.0f }, { 4.0f, 5.0f, 6.0f }, { 7.0f, 8.0f, 9.0f } };
    attribute_overrides[3].m_NameHash                      = dmHashString64("mtx_world");
    attribute_overrides[3].m_VectorType                    = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3;
    attribute_overrides[3].m_DataType                      = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute_overrides[3].m_Values.m_BinaryValues.m_Data  = (uint8_t*) bytes_mtx_world_3x3;
    attribute_overrides[3].m_Values.m_BinaryValues.m_Count = sizeof(bytes_mtx_world_3x3);

    dmRender::SetMaterialProgramAttributes(material, attribute_overrides, DM_ARRAY_SIZE(attribute_overrides));

    const uint8_t* value_ptr;
    uint32_t num_values;

    // position
    dmRender::GetMaterialProgramAttributeValues(material, 0, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[0].m_Values.m_BinaryValues.m_Count, num_values);
    ASSERT_EQ(0, memcmp(attribute_overrides[0].m_Values.m_BinaryValues.m_Data, value_ptr, num_values));

    // normal
    dmRender::GetMaterialProgramAttributeValues(material, 1, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[1].m_Values.m_BinaryValues.m_Count, num_values);
    ASSERT_EQ(0, memcmp(attribute_overrides[1].m_Values.m_BinaryValues.m_Data, value_ptr, num_values));

    // mtx_normal
    dmRender::GetMaterialProgramAttributeValues(material, 2, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[2].m_Values.m_BinaryValues.m_Count, num_values);
    {
        for (int i = 0; i < num_values / sizeof(float); ++i)
        {
            float f_value;
            float f_exp;
            memcpy(&f_value, value_ptr + i * sizeof(float), sizeof(float));
            memcpy(&f_exp, attribute_overrides[2].m_Values.m_BinaryValues.m_Data + i * sizeof(float), sizeof(float));
            ASSERT_NEAR(f_exp, f_value, ASSERT_EPS);
        }
    }

    // mtx_world
    dmRender::GetMaterialProgramAttributeValues(material, 3, &value_ptr, &num_values);
    ASSERT_EQ(attribute_overrides[3].m_Values.m_BinaryValues.m_Count, num_values);
    {
        for (int i = 0; i < num_values / sizeof(float); ++i)
        {
            float f_value;
            float f_exp;
            memcpy(&f_value, value_ptr + i * sizeof(float), sizeof(float));
            memcpy(&f_exp, attribute_overrides[3].m_Values.m_BinaryValues.m_Data + i * sizeof(float), sizeof(float));
            ASSERT_NEAR(f_exp, f_value, ASSERT_EPS);
        }
    }

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::DeleteMaterial(m_RenderContext, material);
}

TEST_F(dmRenderMaterialTest, TestMaterialConstantsOverride)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "uniform vec4 tint;\n", 19);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    shader_desc_builder.AddTypeMember("tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddTypeMember("dummy", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddUniformBuffer("tint", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);

    dmGraphics::ShaderDescBuilder shader_desc_builder_ovr;
    shader_desc_builder_ovr.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "uniform vec4 tint;\n", 19);
    shader_desc_builder_ovr.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder_ovr.AddTypeMember("tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder_ovr.AddTypeMember("dummy", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder_ovr.AddUniformBuffer("tint", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));

    // create override material which contains tint, but at a different location
    dmGraphics::HProgram program_ovr = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder_ovr.Get(), 0, 0);
    dmRender::HMaterial material_ovr = dmRender::NewMaterial(m_RenderContext, program_ovr);

    // Constants
    dmRender::HNamedConstantBuffer constants = dmRender::NewNamedConstantBuffer();
    Vector4 test_v(1.0f, 0.0f, 0.0f, 0.0f);
    dmRender::SetNamedConstant(constants, dmHashString64("tint"), &test_v, 1);

    // renderobject default setup
    dmRender::RenderObject ro;
    ro.m_Material = material;
    ro.m_ConstantBuffer = constants;

    // using the null graphics device, constant locations are assumed to be in declaration order.
    // test setting constant, no override material
    dmGraphics::HUniformLocation tint = dmGraphics::FindUniformLocation(program, dmHashString64("tint"));

    ASSERT_EQ(0, tint);
    dmGraphics::EnableProgram(m_GraphicsContext, program);
    dmRender::ApplyNamedConstantBuffer(m_RenderContext, material, ro.m_ConstantBuffer, &ro);
    const Vector4& v = dmGraphics::GetConstantV4Ptr(m_GraphicsContext, tint);
    ASSERT_EQ(1.0f, v.getX());
    ASSERT_EQ(0.0f, v.getY());
    ASSERT_EQ(0.0f, v.getZ());
    ASSERT_EQ(0.0f, v.getW());

    // test setting constant, override material
    test_v = Vector4(2.0f, 1.0f, 1.0f, 1.0f);
    dmRender::ClearNamedConstantBuffer(constants);
    dmRender::SetNamedConstant(constants, dmHashString64("tint"), &test_v, 1);
    dmGraphics::HUniformLocation tint_ovr = dmGraphics::FindUniformLocation(program_ovr, dmHashString64("tint"));

    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, tint_ovr);
    dmGraphics::EnableProgram(m_GraphicsContext, program_ovr);
    dmRender::ApplyNamedConstantBuffer(m_RenderContext, material_ovr, ro.m_ConstantBuffer, &ro);

    const Vector4& v_ovr = dmGraphics::GetConstantV4Ptr(m_GraphicsContext, tint_ovr);
    ASSERT_EQ(2.0f, v_ovr.getX());
    ASSERT_EQ(1.0f, v_ovr.getY());
    ASSERT_EQ(1.0f, v_ovr.getZ());
    ASSERT_EQ(1.0f, v_ovr.getW());

    dmRender::DeleteNamedConstantBuffer(constants);
    dmGraphics::DisableProgram(m_GraphicsContext);

    dmRender::DeleteMaterial(m_RenderContext, material_ovr);
    dmRender::DeleteMaterial(m_RenderContext, material);

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmGraphics::DeleteProgram(m_GraphicsContext, program_ovr);
}

TEST_F(dmRenderMaterialTest, MatchMaterialTags)
{
    dmhash_t material_tags[] = { 1, 2, 3, 4, 5 };

    dmhash_t tags_a[] = { 1 };
    ASSERT_TRUE(dmRender::MatchMaterialTags(DM_ARRAY_SIZE(material_tags), material_tags, DM_ARRAY_SIZE(tags_a), tags_a));

    dmhash_t tags_b[] = { 0 };
    ASSERT_FALSE(dmRender::MatchMaterialTags(DM_ARRAY_SIZE(material_tags), material_tags, DM_ARRAY_SIZE(tags_b), tags_b));

    dmhash_t tags_c[] = { 2, 3 };
    ASSERT_TRUE(dmRender::MatchMaterialTags(DM_ARRAY_SIZE(material_tags), material_tags, DM_ARRAY_SIZE(tags_c), tags_c));

    // This list is unsorted, and will fail!
    dmhash_t tags_d[] = { 2, 3, 1 };
    ASSERT_FALSE(dmRender::MatchMaterialTags(DM_ARRAY_SIZE(material_tags), material_tags, DM_ARRAY_SIZE(tags_d), tags_d));

    dmhash_t tags_e[] = { 3, 4, 6 };
    ASSERT_FALSE(dmRender::MatchMaterialTags(DM_ARRAY_SIZE(material_tags), material_tags, DM_ARRAY_SIZE(tags_e), tags_e));
}

TEST_F(dmRenderComputeTest, TestComputeConstants)
{
    const char* shader_src =
        "#version 430\n"
        "uniform vec4 tint_a;\n"
        "uniform vec4 tint_b;\n"
        "uniform sampler2D texture_sampler;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430, shader_src, strlen(shader_src));
    shader_desc_builder.AddTypeMember("tint_a", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddTypeMember("tint_b", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    shader_desc_builder.AddUniformBuffer("tint_a", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));
    shader_desc_builder.AddUniformBuffer("tint_b", 1, 1, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));
    shader_desc_builder.AddTexture("texture_sampler", 2, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HComputeProgram compute_program = dmRender::NewComputeProgram(m_RenderContext, program);
    ASSERT_NE((dmRender::HComputeProgram) 0, compute_program);

    // Constants buffer
    dmRender::HNamedConstantBuffer constants = dmRender::NewNamedConstantBuffer();
    Vector4 test_v(1.0f, 0.0f, 0.0f, 1.0f);
    dmRender::SetNamedConstant(constants, dmHashString64("tint_a"), &test_v, 1);
    test_v.setX(0.0f);
    test_v.setY(1.0f);
    dmRender::SetNamedConstant(constants, dmHashString64("tint_b"), &test_v, 1);

    dmGraphics::EnableProgram(m_GraphicsContext, program);

    dmGraphics::HUniformLocation tint_loc_a = dmGraphics::FindUniformLocation(program, dmHashString64("tint_a"));
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, tint_loc_a);

    dmGraphics::HUniformLocation tint_loc_b = dmGraphics::FindUniformLocation(program, dmHashString64("tint_b"));
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, tint_loc_b);

    dmRender::ApplyNamedConstantBuffer(m_RenderContext, compute_program, constants);

    {
        const Vector4& v = dmGraphics::GetConstantV4Ptr(m_GraphicsContext, tint_loc_a);
        ASSERT_EQ(1.0f, v.getX());
        ASSERT_EQ(0.0f, v.getY());
        ASSERT_EQ(0.0f, v.getZ());
        ASSERT_EQ(1.0f, v.getW());
    }

    {
        const Vector4& v = dmGraphics::GetConstantV4Ptr(m_GraphicsContext, tint_loc_b);
        ASSERT_EQ(0.0f, v.getX());
        ASSERT_EQ(1.0f, v.getY());
        ASSERT_EQ(0.0f, v.getZ());
        ASSERT_EQ(1.0f, v.getW());
    }
    dmGraphics::DisableProgram(m_GraphicsContext);

    dmRender::DeleteNamedConstantBuffer(constants);
    dmRender::DeleteComputeProgram(m_RenderContext, compute_program);

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    dmHashEnableReverseHash(true);
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
