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

#ifndef DM_TEST_GAMESYS_PRIVATE_H
#define DM_TEST_GAMESYS_PRIVATE_H

#include <graphics/graphics_test.hpp>
#include "test_gamesys.h"
#include "gamesys/gamesys_context_private.h"
#include "../gamesys_private.h"

#include <particle/particle_test.hpp>
#include <render/render_test.hpp>
#include <resource/resource_test.hpp>
#include <gui/gui_test.hpp>

#include <render/font/fontmap.h>
#include <graphics/graphics_ddf.h>
#include <platform/window.hpp>

#include "gamesys/resources/res_compute.h"
#include "gamesys/resources/res_font.h"
#include "gamesys/resources/res_font_private.h"
#include "gamesys/resources/res_glyph_bank.h"
#include "gamesys/resources/res_label.h"
#include "gamesys/resources/res_material.h"
#include "gamesys/resources/res_render_target.h"
#include "gamesys/resources/res_ttf.h"
#include "gamesys/resources/res_textureset.h"

#include <stdio.h>
#include <string.h>

#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/memory.h>
#include <dlib/time.h>
#include <dlib/thread.h>
#include <dlib/path.h>
#include <dlib/sys.h>
#include <dlib/testutil.h>
#include <dlib/utf8.h>
#include <testmain/testmain.h>

#include <font/fontcollection.h>
#include <font/text_layout.h>

#include <ddf/ddf.h>
#include <gameobject/gameobject.h>
#include <gameobject/gameobject_ddf.h>
#include <gameobject/lua_ddf.h>
#include <gameobject/script.h>
#include <gameobject/gameobject_props.h>

#include <gamesys/gamesys_ddf.h>
#include <gamesys/label_ddf.h>
#include <gamesys/sprite_ddf.h>
#include "../components/comp_label.h"
#include "../components/comp_model.h"
#include "../components/comp_private.h"
#include "../components/comp_collection_proxy.h"
#include "../scripts/script_sys_gamesys.h"
#include "../scripts/script_resource.h"

#include "resource/layer_guitar_a.ogg.embed.h" // LAYER_GUITAR_A_OGG / LAYER_GUITAR_A_OGG_SIZE
#include "resource/booster_on_sfx.wav.embed.h" // BOOSTER_ON_SFX_WAV / BOOSTER_ON_SFX_WAV_SIZE

#include <dmsdk/gamesys/render_constants.h>
#include <dmsdk/gamesys/components/comp_gui.h>
#include <dmsdk/gamesys/resources/res_data.h>
#include <dmsdk/gamesys/resources/res_light.h>
#include <dmsdk/gamesys/resources/res_model.h>

#include <sound/sound.h>

// Keep the shader setup for headless gamesys tests inside the gamesys test library.
struct TestShaderDesc
{
    dmGraphics::ShaderDesc                           m_Desc;
    dmGraphics::ShaderDesc::Shader                   m_Shaders[2];
    dmArray<dmGraphics::ShaderDesc::ResourceBinding> m_Inputs;

    TestShaderDesc(const char* source)
    {
        memset(&m_Desc, 0, sizeof(m_Desc));
        memset(m_Shaders, 0, sizeof(m_Shaders));
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(m_Shaders); ++i)
        {
            m_Shaders[i].m_Source.m_Data = (uint8_t*)source;
            m_Shaders[i].m_Source.m_Count = (uint32_t)strlen(source);
            m_Shaders[i].m_Language = dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330;
            m_Shaders[i].m_ShaderType = i == 0 ? dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX : dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT;
        }
        m_Desc.m_Shaders.m_Data = m_Shaders;
        m_Desc.m_Shaders.m_Count = DM_ARRAY_SIZE(m_Shaders);
    }

    void AddInput(const char* name, uint32_t binding, dmGraphics::ShaderDesc::ShaderDataType type)
    {
        dmGraphics::ShaderDesc::ResourceBinding input = {};
        input.m_Name = name;
        input.m_NameHash = dmHashString64(name);
        input.m_Binding = binding;
        input.m_Type.m_Type.m_ShaderType = type;
        input.m_StageFlags = dmGraphics::GetShaderStageFlags(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX);
        m_Inputs.OffsetCapacity(1);
        m_Inputs.Push(input);
    }

    dmGraphics::ShaderDesc* Get()
    {
        m_Desc.m_Reflection.m_Inputs.m_Data = m_Inputs.Begin();
        m_Desc.m_Reflection.m_Inputs.m_Count = m_Inputs.Size();
        return &m_Desc;
    }
};

static inline float ReadUnalignedFloat(const void* ptr)
{
    float value;
    memcpy(&value, ptr, sizeof(value));
    return value;
}

static inline int16_t ReadUnalignedInt16(const void* ptr)
{
    int16_t value;
    memcpy(&value, ptr, sizeof(value));
    return value;
}

namespace dmGameObject
{
    HCollection GetCollectionByHash(HRegister regist, dmhash_t socket_name);
}

namespace dmGameSystem
{
    dmGameObject::Result CompCollectionProxyUnloadAsync(HCollectionProxyWorld world, HCollectionProxyComponent proxy, ProxyLoadCallback cbk, void* cbk_ctx);
}

namespace dmGameSystem
{
    void DumpResourceRefs(dmGameObject::HCollection collection);
    extern dmRender::RenderListDispatchFn GetGuiRenderDispatch();
    extern dmRender::RenderListDispatchFn GetSpriteRenderDispatch();
    extern void GetSpriteRenderBuffers(void* dispatch_data, dmRender::HBufferedRenderBuffer* vertices, dmRender::HBufferedRenderBuffer* indices);
    extern uint32_t GetSpriteVertexBufferCapacity(void* dispatch_data);
    extern const dmRender::RenderObject* GetSpriteRenderObject(void* dispatch_data, uint32_t index);
    extern uint32_t GetSpriteRenderAnimationIndex(void* dispatch_data, uint32_t item_index);
    extern const void* GetSpriteOrderScratch(void* sprite_world, uint32_t* capacity);
    extern void GetSpriteWorldDynamicAttributePool(void* sprite_world, DynamicAttributePool** pool_out);
    extern void GetSpriteComponentScale(void* sprite_component, dmVMath::Vector3* scale_out);
    extern uint16_t GetSpriteComponentAnimationIndex(void* sprite_component);
    extern void GetModelWorldRenderBuffers(void* world, dmRender::HBufferedRenderBuffer** vx_buffers, uint32_t* vx_buffers_count);
    extern void GetModelWorldInstanceRenderBuffer(void* model_world, dmRender::HBufferedRenderBuffer* instance_buffer);
    extern void GetModelWorldRenderBatchStats(void* model_world, uint8_t* world_batch_count, uint8_t* local_batch_count, uint8_t* local_instanced_batch_count);
    extern void GetModelWorldScratchConstantBuffers(void* model_world, dmGameSystem::HComponentRenderConstants** constant_buffers, uint32_t* count);
    extern void GetModelComponentRenderConstants(void* model_component, int render_item_ix, dmGameSystem::HComponentRenderConstants* render_constants);
    extern void GetModelComponentAttributeRenderData(void* model_component, int render_item_ix, dmGraphics::HVertexBuffer* vx_buffer, dmGraphics::HVertexDeclaration* vx_decl, dmGraphics::HVertexDeclaration* inst_decl);
    extern uint32_t GetModelComponentAttributeRenderDataCount(void* model_component, uint32_t* initialized_count);
    extern void SetModelWorldCurrentFrameTick(void* model_world, uint8_t current_frame_tick);
    extern void GetParticleFXWorldRenderBuffers(void* world, dmRender::HBufferedRenderBuffer* vx_buffer);
    extern void GetTileGridWorldRenderBuffers(void* world, dmRender::HBufferedRenderBuffer* vx_buffer);
}

#define EPSILON 0.0001f
#define ASSERT_VEC4(exp, act)\
    ASSERT_NEAR(exp.getX(), act.getX(), EPSILON);\
    ASSERT_NEAR(exp.getY(), act.getY(), EPSILON);\
    ASSERT_NEAR(exp.getZ(), act.getZ(), EPSILON);\
    ASSERT_NEAR(exp.getW(), act.getW(), EPSILON);

#define ASSERT_VEC3(exp, act)\
    ASSERT_NEAR(exp.getX(), act.getX(), EPSILON);\
    ASSERT_NEAR(exp.getY(), act.getY(), EPSILON);\
    ASSERT_NEAR(exp.getZ(), act.getZ(), EPSILON);

struct CollectionProxyComponentRef
{
    dmGameSystem::HCollectionProxyWorld m_World;
    dmGameSystem::HCollectionProxyComponent m_Component;
};

class TextureSetResourceTest : public ResourceTest { public: TextureSetResourceTest() { SetContentFolder("textureset"); } };
class RenderResourceTest : public ResourceTest { public: RenderResourceTest() { SetContentFolder("render"); } };
class DataResourceTest : public ResourceTest { public: DataResourceTest() { SetContentFolder("data"); } };
class LightResourceTest : public ResourceTest { public: LightResourceTest() { SetContentFolder("light"); } };
class ResourceFolderTest : public ResourceTest { public: ResourceFolderTest() { SetContentFolder("resource"); } };
class GuiResourceTest : public InlineRenderTest<ResourceTest> { public: GuiResourceTest() { SetContentFolder("gui"); } };
class MaterialResourceTest : public ResourceTest { public: MaterialResourceTest() { SetContentFolder("material"); } };

class CameraComponentTest : public ComponentTest { public: CameraComponentTest() { SetContentFolder("camera"); } };
class MaterialComponentTest : public ComponentTest { public: MaterialComponentTest() { SetContentFolder("material"); } };
class CollectionProxyComponentTest : public ComponentTest { public: CollectionProxyComponentTest() { SetContentFolder("collection_proxy"); } };
class ResourceComponentTest : public ComponentTest { public: ResourceComponentTest() { SetContentFolder("resource"); } };
class GuiComponentTest : public InlineRenderTest<ComponentTest> { public: GuiComponentTest() { SetContentFolder("gui"); } };
class LabelComponentTest : public InlineRenderTest<ComponentTest> { public: LabelComponentTest() { SetContentFolder("label"); } };
class MiscComponentTest : public ComponentTest { public: MiscComponentTest() { SetContentFolder("misc"); } };
class ParticleFxComponentTest : public ComponentTest { public: ParticleFxComponentTest() { SetContentFolder("particlefx"); } };

bool RunString(lua_State* L, const char* script);
void DeleteInstance(dmGameObject::HCollection collection, dmGameObject::HInstance instance);
CollectionProxyComponentRef GetCollectionProxyComponentRef(dmGameObject::HInstance instance, dmhash_t component_id);
dmGameObject::HCollection GetCollectionByName(dmGameObject::HRegister regist, const char* name);
void ConfigureCollectionProxy(CollectionProxyComponentRef proxy, const char* collection_path, dmGameObject::Result expected_load_result = dmGameObject::RESULT_OK);
void UpdateAndPostUpdateCollection(dmGameObject::HCollection collection, dmGameObject::UpdateContext* update_context, dmGameObject::HRegister regist);
bool UpdateAndWaitUntilDone(dmGameSystem::ScriptLibContext& scriptlibcontext, dmGameObject::HCollection collection,
                           dmGameObject::UpdateContext* update_context, bool ignore_script_update_fail,
                           const char* tests_done_key, uint32_t timeout_seconds = 1);
void GetResourceProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t* out_val);
dmGameObject::PropertyResult SetResourceProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t in_val);
dmhash_t GetHashProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, const dmGameObject::PropertyOptions* options = 0);
dmGameObject::PropertyResult SetHashProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t in_val, const dmGameObject::PropertyOptions* options = 0);
void RenderCollection(dmRender::HRenderContext render_context, dmGameObject::HCollection collection);

typedef InlineRenderTest<MaterialComponentTest> InlineMaterialTest;
typedef InlineRenderTest<MiscComponentTest> InlineDispatchTest;

void DrawInlineCollection(dmGameSystem::HContext context, dmGameObject::HCollection collection, const dmRender::FrustumOptions* frustum, uint32_t passes,
                          dmRender::SortOrder sort_order = dmRender::SORT_BACK_TO_FRONT);
void BeginInlineCollection(dmGameSystem::HContext context, dmGameObject::HCollection collection);
void DrawAndInspectInlineCollection(dmGameSystem::HContext context, dmGameObject::HCollection collection);
void EndInlineCollection(dmGameSystem::HContext context);
dmDDF::Result MakeRenderTargetBuffer(uint32_t color_count, uint32_t size, bool depth, dmArray<uint8_t>& buffer);
dmGameSystem::GuiRenderState* GetGuiRenderState(dmRender::HRenderContext context);
void* GetSpriteRenderState(dmRender::HRenderContext context);

// Keep capture and submission separate so tests can change or delete game
// data after capture, before any render callbacks read the frame.
template <typename Base>
class CapturedComponentTest : public Base
{
    protected:
    void SetUpGameSystem(const dmGameSystem::ContextParams& params) override
    {
        this->m_GameSystem = dmGameSystem::NewContext(params, dmRender::RENDER_FRAME_PREPARATION_CONSUMER);
        ASSERT_NE((dmGameSystem::HContext)0, this->m_GameSystem);
        m_Queue = dmGameSystem::GetComponentRenderQueue(this->m_GameSystem->m_ComponentRenderContext);
    }

    bool Capture()
    {
        if (!dmGameSystem::BeginFrame(this->m_GameSystem) || !dmGameObject::Update(this->m_Collection, &this->m_UpdateContext))
        {
            return false;
        }

        dmGameSystem::BeginRender(this->m_GameSystem, 0.0f, this->m_UpdateContext.m_DT, false);
        return dmGameSystem::Render(this->m_GameSystem, this->m_Collection);
    }

    bool Draw()
    {
        dmGraphics::ResetDrawCount();
        bool submitted = dmGameSystem::SubmitRender(this->m_GameSystem, 0, this->m_UpdateContext.m_DT, 0);
        if (submitted)
        {
            // Inline submission has already finished. On a worker, wait for
            // consumption before inspecting draw results or retiring the frame.
            dmRender::RenderFrameQueueStatus status = dmRender::GetRenderFrameQueueStatus(m_Queue);
            while (status.m_Consumed < status.m_Published)
            {
                dmRender::WaitForRenderFrameProgress(m_Queue, status.m_Revision);
                status = dmRender::GetRenderFrameQueueStatus(m_Queue);
            }
        }

        bool retired = dmGameSystem::PostUpdate(this->m_GameSystem, this->m_Collection);
        dmGameSystem::EndRender(this->m_GameSystem);
        return submitted && retired;
    }

    dmRender::RenderFrameUsage CaptureUsage()
    {
        return dmRender::GetRenderFrameUsage(dmGameSystem::GetComponentRenderFrame(this->m_GameSystem->m_ComponentRenderContext));
    }

    dmRender::HRenderFrameQueue m_Queue;
};

#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING && defined(DM_HAS_THREADS)
// Use the test executor only on native threaded builds. The engine still consumes
// captured frames inline until platform executors are enabled.
template <typename Base>
class ThreadedComponentTest : public CapturedComponentTest<Base>
{
    protected:
    void SetUpGameSystem(const dmGameSystem::ContextParams& params) override
    {
        dmRender::ExecutionSelection selection;
        m_Execution = dmRender::NewRenderExecution(dmRender::EXECUTION_MODE_THREADED, true, &selection);
        ASSERT_NE((dmRender::HRenderExecution)0, m_Execution);
        dmRender::RenderFrameLimits limits;
        limits.m_PayloadBytes = 64 * 1024;
        limits.m_MaxTables = 128;
        limits.m_MaxReferences = 128;
        this->m_GameSystem = dmGameSystem::NewContext(params, m_Execution, limits, dmRender::RENDER_FRAME_PREPARATION_CONSUMER);
        ASSERT_NE((dmGameSystem::HContext)0, this->m_GameSystem);

        this->m_Queue = dmGameSystem::GetComponentRenderQueue(this->m_GameSystem->m_ComponentRenderContext);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SetRenderFrameExecutorShutdown(this->m_Queue, Join, this));
        m_Thread = dmThread::New(Consume, 0x80000, this, "component-draw");
    }

    static void Consume(void* data)
    {
        ThreadedComponentTest* test = (ThreadedComponentTest*)data;
        bool bound = dmRender::BindRenderExecutionOwner(test->m_Execution);
        assert(bound);
        (void)bound;
        for (;;)
        {
            dmRender::RenderFramePumpResult result = dmRender::PumpRenderFrameQueue(test->m_Queue, true);
            if (result == dmRender::RENDER_FRAME_PUMP_DRAINED)
            {
                break;
            }

            if (result == dmRender::RENDER_FRAME_PUMP_IDLE || result == dmRender::RENDER_FRAME_PUMP_BUSY)
            {
                dmRender::WaitForRenderFrameWork(test->m_Queue);
            }
        }

        dmRender::ReleaseRenderExecutionOwner(test->m_Execution);
    }

    static void Join(void* data)
    {
        dmThread::Join(((ThreadedComponentTest*)data)->m_Thread);
    }

    void TearDown() override
    {
        CapturedComponentTest<Base>::TearDown();
        dmRender::DeleteRenderExecution(m_Execution);
    }

    dmRender::HRenderExecution  m_Execution;
    dmThread::Thread            m_Thread;
};
#endif

#endif // DM_TEST_GAMESYS_PRIVATE_H
