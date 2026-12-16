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
#include "../../../../graphics/src/metal/Metal.hpp"
#include <dlib/math.h>
#include <render/render_private.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

using namespace dmVMath;

class ModelGpuTest : public ModelTest
{
    protected:
    dmGameSystem::MaterialResource* m_Resources[2];
    dmRender::HMaterial             m_OriginalMaterials[2];
    dmRender::HMaterial             m_Materials[2];
    dmGraphics::HProgram            m_Program;
    dmGraphics::HRenderTarget       m_Target;

    void SetUp() override
    {
        memset(m_Resources, 0, sizeof(m_Resources));
        memset(m_Materials, 0, sizeof(m_Materials));
        m_Program = 0;
        m_Target = 0;
        ModelTest::SetUp();
        ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_METAL, dmGraphics::GetInstalledAdapterFamily());

        dmRender::SetViewMatrix(m_RenderContext, Matrix4::identity());
        dmRender::SetProjectionMatrix(m_RenderContext, Matrix4::orthographic(-2, 2, -2, 2, -10, 10));
        dmGraphics::RenderTargetCreationParams target = {};
        target.m_ColorBufferCreationParams[0].m_Width = target.m_ColorBufferParams[0].m_Width = 64;
        target.m_ColorBufferCreationParams[0].m_Height = target.m_ColorBufferParams[0].m_Height = 64;
        target.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        target.m_ColorBufferStoreOps[0] = dmGraphics::ATTACHMENT_OP_STORE;
        target.m_DepthBufferCreationParams.m_Width = target.m_DepthBufferParams.m_Width = 64;
        target.m_DepthBufferCreationParams.m_Height = target.m_DepthBufferParams.m_Height = 64;
        target.m_DepthBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_DEPTH;
        target.m_DepthBufferCreationParams.m_UsageHintBits = dmGraphics::TEXTURE_USAGE_FLAG_MEMORYLESS;
        m_Target = dmGraphics::NewRenderTarget(m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT, target);
        ASSERT_NE((dmGraphics::HRenderTarget)0, m_Target);
    }

    void LoadProgram(const char* path, dmGraphics::HProgram* program)
    {
        dmGraphics::ShaderDesc* desc = 0;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(path, dmGraphics::ShaderDesc::m_DDFDescriptor, (void**)&desc));
        char error[512] = {};
        *program = dmGraphics::NewProgram(m_GraphicsContext, desc, error, sizeof(error));
        dmDDF::FreeMessage(desc);
        ASSERT_NE((dmGraphics::HProgram)0, *program);
    }

    dmRender::HMaterial CreateMaterial(dmGraphics::HProgram program, dmGraphics::VertexStepFunction step)
    {
        dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
        dmRender::SetMaterialVertexSpace(material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL);
        dmRender::SetMaterialTags(material, 0, 0);
        dmGraphics::VertexAttribute attribute = {};
        attribute.m_Name = (char*)"custom_world";
        attribute.m_NameHash = dmHashString64(attribute.m_Name);
        attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
        attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
        attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
        attribute.m_StepFunction = step;
        dmRender::SetMaterialProgramAttributes(material, &attribute, 1);
        dmRender::SetMaterialProgramConstantType(material, dmHashString64("view_proj"), dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ);
        Vector4 tint(1, 0.25f, 0, 1);
        dmRender::SetMaterialProgramConstant(material, dmHashString64("tint"), &tint, 1);
        return material;
    }

    void LoadMaterials(const char* path)
    {
        ASSERT_TRUE(dmRender::IsGpuIndirectSupported(m_RenderContext));
        LoadProgram(path, &m_Program);
        const char* paths[] = { "/model/dynamic_vertex_attributes.materialc", "/model/material_world_vertexspace.materialc" };
        for (uint32_t i = 0; i < 2; ++i)
        {
            ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[i], (void**)&m_Resources[i]));
            m_OriginalMaterials[i] = m_Resources[i]->m_Material;
            m_Materials[i] = CreateMaterial(m_Program, i ? dmGraphics::VERTEX_STEP_FUNCTION_VERTEX : dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
            m_Resources[i]->m_Material = m_Materials[i];
        }
    }

    void TearDown() override
    {
        if (m_Target)
        {
            dmGraphics::DeleteRenderTarget(m_GraphicsContext, m_Target);
        }

        for (uint32_t i = 0; i < 2; ++i)
        {
            if (m_Resources[i])
            {
                m_Resources[i]->m_Material = m_OriginalMaterials[i];
                dmResource::Release(m_Factory, m_Resources[i]);
            }

            if (m_Materials[i])
            {
                dmRender::DeleteMaterial(m_RenderContext, m_Materials[i]);
            }
        }

        if (m_Program)
        {
            dmGraphics::DeleteProgram(m_GraphicsContext, m_Program);
        }

        ModelTest::TearDown();
    }

    void SpawnModel(const char* shader)
    {
        LoadMaterials(shader);
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc",
                                                    dmHashString64("/model"), 0, Point3(0, 0, 0), Quat::identity(), Vector3(0.5f)));
    }

    void CheckVisibleModels(uint32_t visible, uint32_t gpu_visible, bool depth_write, dmRender::SortOrder sort_order)
    {
        uint8_t cpu[64 * 64 * 4];
        uint8_t gpu[sizeof(cpu)];
        DrawModels(false, depth_write, 0, visible, cpu, false, sort_order);
        DrawModels(true, depth_write, gpu_visible, visible - gpu_visible, gpu, false, sort_order);
        ASSERT_EQ(0, memcmp(cpu, gpu, sizeof(cpu)));
        uint32_t colored = 0;
        for (uint32_t i = 0; i < sizeof(cpu); i += 4)
        {
            colored += cpu[i + 2] != 0;
        }

        ASSERT_GT(colored, 0u);
    }

    void DrawModels(bool gpu, bool depth_write, uint32_t expected_gpu, uint32_t expected_cpu, uint8_t* pixels, bool prepass, dmRender::SortOrder sort_order)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGraphics::BeginFrame(m_GraphicsContext);
        dmGraphics::SetRenderTarget(m_GraphicsContext, m_Target, dmGraphics::RenderTargetBindingParams());
        dmGraphics::SetViewport(m_GraphicsContext, 0, 0, 64, 64);
        dmGraphics::SetColorMask(m_GraphicsContext, true, true, true, true);
        dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::SetDepthMask(m_GraphicsContext, depth_write);
        dmGraphics::SetDepthFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_LEQUAL);
        dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_BLEND);
        dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_CULL_FACE);
        dmGraphics::Clear(m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 255, 1, 0);
        dmRender::RenderListBegin(m_RenderContext);
        dmGameObject::Render(m_Collection);
        dmRender::RenderListEnd(m_RenderContext);
        dmRender::RenderContext* context = (dmRender::RenderContext*)m_RenderContext;
        dmGraphics::HProgram     culling = context->m_GpuCullingContext.m_Program;
        if (!gpu)
        {
            context->m_GpuCullingContext.m_Program = 0;
        }

        dmRender::FrustumOptions frustum;
        frustum.m_Matrix = Matrix4::orthographic(-2, 2, -2, 2, -10, 10);
        frustum.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
        if (prepass)
        {
            // Populate depth on the CPU path before compaction splits the encoder.
            context->m_GpuCullingContext.m_Program = 0;
            dmGraphics::SetColorMask(m_GraphicsContext, false, false, false, false);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, &frustum, sort_order));
            dmGraphics::SetColorMask(m_GraphicsContext, true, true, true, true);
            dmGraphics::SetDepthFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_LESS);
            context->m_GpuCullingContext.m_Program = culling;
        }

        dmRender::Result result = dmRender::DrawRenderList(m_RenderContext, 0, 0, &frustum, sort_order);
        context->m_GpuCullingContext.m_Program = culling;
        ASSERT_EQ(dmRender::RESULT_OK, result);
        uint32_t                                  gpu_batches = 0;
        uint32_t                                  cpu_instances = 0;
        dmArray<dmGraphics::HAsyncBufferReadback> snapshots;
        snapshots.SetCapacity(context->m_RenderObjects.Size());
        for (uint32_t i = 0; i < context->m_RenderObjects.Size(); ++i)
        {
            dmRender::HGpuRenderBatch batch = context->m_GpuCullingContext.GetRenderBatch(i);
            if (batch)
            {
                ++gpu_batches;
                snapshots.Push(dmGraphics::RequestStorageBufferReadback(m_GraphicsContext, batch->m_ArgumentBuffer, 0, 5 * sizeof(uint32_t)));
            }
            else
            {
                cpu_instances += dmMath::Max(1u, context->m_RenderObjects[i]->m_InstanceCount);
            }
        }

        dmGraphics::ReadPixels(m_GraphicsContext, 0, 0, 64, 64, pixels, 64 * 64 * 4);
        dmGraphics::SetRenderTarget(m_GraphicsContext, 0, dmGraphics::RenderTargetBindingParams());
        // ReadPixels completed the draw and the earlier argument snapshot.
        uint32_t gpu_instances = 0;
        for (uint32_t i = 0; i < snapshots.Size(); ++i)
        {
            uint32_t arguments[5];
            ASSERT_EQ(dmGraphics::BUFFER_READBACK_READY, dmGraphics::PollStorageBufferReadback(snapshots[i], arguments));
            gpu_instances += arguments[1];
            dmGraphics::DeleteStorageBufferReadback(snapshots[i]);
        }

        dmGraphics::Flip(m_GraphicsContext);
        dmRender::ClearRenderObjects(m_RenderContext);
        ASSERT_EQ(expected_gpu != 0, gpu_batches != 0);
        ASSERT_EQ(expected_gpu, gpu_instances);
        ASSERT_EQ(expected_cpu, cpu_instances);
    }

};

// Real model components must choose indirect draws only for eligible layouts,
// refresh that choice after material changes, and match CPU-culling pixels.
TEST_F(ModelGpuTest, MaterialChangesAndCpuFallback)
{
    LoadMaterials(MODEL_GPU_SHADER_DIR "/gpu_culling.spc");
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instances[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        char id[16];
        dmSnPrintf(id, sizeof(id), "/model_%u", i);
        instances[i] = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc", dmHashString64(id), 0, Point3(i == 2 ? 100.0f : i - 0.5f, 0, 0), Quat::identity(), Vector3(0.3f));
        ASSERT_NE((dmGameObject::HInstance)0, instances[i]);
    }

    for (uint32_t phase = 0; phase < 4; ++phase)
    {
        if (phase == 1 || phase == 2)
        {
            const char*                   path = phase == 1 ? "/model/material_world_vertexspace.materialc" : "/model/dynamic_vertex_attributes.materialc";
            dmGameObject::PropertyOptions options;
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instances[1], dmHashString64("model"), dmHashString64("material"), options, dmGameObject::PropertyVar(dmHashString64(path))));
        }

        uint32_t gpu_visible = phase == 1 ? 1 : 2;
        CheckVisibleModels(2, gpu_visible, phase != 3, dmRender::SORT_NONE);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A render-script override must select its own program and instance layout,
// even when the candidate list is shared with the preceding material.
TEST_F(ModelGpuTest, RenderScriptMaterialOverride)
{
    SpawnModel(MODEL_GPU_SHADER_DIR "/gpu_normal.spc");
    dmGraphics::HProgram program = 0;
    LoadProgram(MODEL_GPU_SHADER_DIR "/gpu_culling.spc", &program);
    dmRender::HMaterial material = CreateMaterial(program, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
    dmRender::GpuCullingContext& gpu = m_RenderContext->m_GpuCullingContext;

    CheckVisibleModels(1, 1, true, dmRender::SORT_NONE);
    ASSERT_EQ(1u, gpu.m_Batches.Size());
    ASSERT_EQ((dmGraphics::HProgram)0, gpu.m_Batches[0]->m_VisibleInstanceProgram);
    uint64_t generation = gpu.m_DrawCaches[0]->m_Generation;

    m_RenderContext->m_Material = material;
    uint8_t actual[64 * 64 * 4], expected[64 * 64 * 4];
    DrawModels(true, true, 1, 0, actual, false, dmRender::SORT_NONE);
    ASSERT_EQ(generation, gpu.m_DrawCaches[0]->m_Generation);
    ASSERT_NE((dmGraphics::HProgram)0, gpu.m_Batches[0]->m_VisibleInstanceProgram);
    ASSERT_EQ(sizeof(uint32_t), gpu.m_Batches[0]->m_Layout.m_Stride);
    DrawModels(false, true, 0, 1, expected, false, dmRender::SORT_NONE);
    ASSERT_EQ(0, memcmp(expected, actual, sizeof(actual)));

    // A draw constant that depends on the first visible model needs CPU culling.
    dmRender::SetMaterialProgramConstantType(material, dmHashString64("view_proj"), dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ);
    CheckVisibleModels(1, 0, true, dmRender::SORT_NONE);
    m_RenderContext->m_Material = 0;
    CheckVisibleModels(1, 1, true, dmRender::SORT_NONE);
    ASSERT_EQ((dmGraphics::HProgram)0, gpu.m_Batches[0]->m_VisibleInstanceProgram);

    dmRender::DeleteMaterial(m_RenderContext, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A draw's world-view-projection must come from the first visible model even
// when the shader also takes an instanced normal matrix.
TEST_F(ModelGpuTest, CulledFirstWorldConstant)
{
    LoadMaterials(MODEL_GPU_SHADER_DIR "/gpu_normal.spc");
    dmRender::SetMaterialProgramConstantType(m_Materials[0], dmHashString64("view_proj"), dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc",
                                                dmHashString64("/hidden"), 0, Point3(100, 0, 0), Quat::identity(), Vector3(0.5f)));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc",
                                                dmHashString64("/visible"), 0, Point3(0, 0, 0), Quat::identity(), Vector3(0.5f)));
    CheckVisibleModels(1, 0, true, dmRender::SORT_NONE);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Culling the differently tinted middle model must leave the two visible
// models in one draw so the second model retains gl_InstanceIndex == 1.
TEST_F(ModelGpuTest, HiddenBatchPreservesInstanceIndex)
{
    LoadMaterials(MODEL_GPU_SHADER_DIR "/gpu_culling.spc");
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* names[] = { "/left", "/hidden", "/right" };
    const float positions[] = { -0.5f, 100.0f, 0.5f };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(positions); ++i)
    {
        dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/model/static_vertex_attributes.goc",
                                                 dmHashString64(names[i]), 0, Point3(positions[i], 0, 0), Quat::identity(), Vector3(0.3f));
        ASSERT_NE((dmGameObject::HInstance)0, instance);
        if (i == 1)
        {
            dmGameObject::PropertyOptions options;
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("model"), dmHashString64("tint"),
                                                                                  options, dmGameObject::PropertyVar(Vector4(0.5f, 0.25f, 0, 1))));
        }
    }

    CheckVisibleModels(2, 0, true, dmRender::SORT_NONE);
    CheckVisibleModels(2, 2, true, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A native normal-only stream still reads its matrix after the unused world matrix.
TEST_F(ModelGpuTest, NativeNormalOnly)
{
    SpawnModel(MODEL_GPU_SHADER_DIR "/gpu_normal.spc");
    CheckVisibleModels(1, 1, true, dmRender::SORT_NONE);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Static meshes still need a defined zero animation vector from the CPU writer.
TEST_F(ModelGpuTest, AnimationDataFallback)
{
    SpawnModel(MODEL_GPU_SHADER_DIR "/gpu_animation.spc");
    CheckVisibleModels(1, 0, true, dmRender::SORT_NONE);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A memoryless depth request must preserve the prepass when compute splits Metal's encoder.
TEST_F(ModelGpuTest, DepthPrepass)
{
    SpawnModel(MODEL_GPU_SHADER_DIR "/gpu_culling.spc");
    uint8_t pixels[64 * 64 * 4];
    DrawModels(true, true, 1, 0, pixels, true, dmRender::SORT_NONE);
    for (uint32_t i = 0; i < sizeof(pixels); i += 4)
    {
        ASSERT_EQ(0u, pixels[i + 2]);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

extern "C" void dmExportedSymbols();

int main(int argc, char** argv)
{
    MTL::Device* device = MTL::CreateSystemDefaultDevice();
    if (!device)
    {
        printf("Skipping native GPU culling tests. No Metal device available.\n");
        return 0;
    }

    device->release();
    dmExportedSymbols();
    TestMainPlatformInit();
    dmDDF::RegisterAllTypes();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
