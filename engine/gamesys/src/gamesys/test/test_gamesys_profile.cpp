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
#include <gamesys/resources/res_mesh.h>
#include <gamesys/resources/res_material.h>
#include <dlib/memprofile.h>
#include <dlib/profile/profile.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

using namespace dmVMath;

struct Counter
{
    const char* m_Name;
    uint32_t    m_Value;
    uint32_t    m_AddCount;
};

static Counter g_Counters[PROFILER_MAX_NUM_PROPERTIES];

// Use the profiler listener interface, as in dlib's profiler tests, so calls
// through the real component code are observable without elapsed-time checks.
static void* CreateListener()
{
    return g_Counters;
}

static void CreateU32(void* ctx, const char* name, const char*, uint32_t, uint32_t, ProfileIdx idx, ProfileIdx)
{
    ((Counter*)ctx)[idx].m_Name = name;
}

static void CreateF32(void* ctx, const char* name, const char*, float, uint32_t, ProfileIdx idx, ProfileIdx)
{
    ((Counter*)ctx)[idx].m_Name = name;
}

static void AddU32(void* ctx, ProfileIdx idx, uint32_t value)
{
    Counter& counter = ((Counter*)ctx)[idx];
    counter.m_Value += value;
    ++counter.m_AddCount;
}

static ProfileResult BeginFrame(void* ctx)
{
    Counter* counters = (Counter*)ctx;
    for (uint32_t i = 0; i < PROFILER_MAX_NUM_PROPERTIES; ++i)
    {
        counters[i].m_Value = 0;
        counters[i].m_AddCount = 0;
    }
    return PROFILE_RESULT_OK;
}

static const Counter* FindCounter(const char* name)
{
    for (uint32_t i = 0; i < PROFILER_MAX_NUM_PROPERTIES; ++i)
    {
        if (g_Counters[i].m_Name && strcmp(g_Counters[i].m_Name, name) == 0)
        {
            return &g_Counters[i];
        }
    }

    return 0;
}

static void CheckCounter(const char* name, uint32_t value, uint32_t max_calls)
{
    const Counter* counter = FindCounter(name);
    ASSERT_NE((const Counter*)0, counter);
    ASSERT_EQ(value, counter->m_Value);
    ASSERT_LE(counter->m_AddCount, max_calls);
}

class ComponentCounterTest : public InlineRenderTest<GamesysTest<const char*> >
{
    public:
    void Run(bool sprite, uint32_t enabled_count, bool world_space = false)
    {
        const uint32_t count = 16;
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        for (uint32_t i = 0; i < count; ++i)
        {
            const char* prototype = sprite ? "/sprite/texture_transform_sprite.goc" : "/mesh/profile_counts.goc";
            dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, prototype, dmHashBuffer64(&i, sizeof(i)));
            ASSERT_NE((dmGameObject::HInstance)0, instance);
            if (i >= enabled_count)
            {
                dmMessage::URL receiver;
                receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
                receiver.m_Path = dmGameObject::GetIdentifier(instance);
                receiver.m_Fragment = dmHashString64(sprite ? "sprite" : "mesh");
                ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameObjectDDF::Disable::m_DDFDescriptor, 0, 0, 0));
            }
        }
        if (world_space)
        {
            dmGameSystem::MeshResource* mesh;
            ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.meshc", (void**)&mesh));
            dmRender::SetMaterialVertexSpace(mesh->m_Material->m_Material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
            dmResource::Release(m_Factory, mesh);
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            dmGraphics::ResetDrawCount();
            HProfile profile = ProfileFrameBegin();
            ASSERT_TRUE(dmGameSystem::BeginFrame(m_GameSystem));
            dmGameSystem::BeginRender(m_GameSystem, 0, m_UpdateContext.m_DT, false);
            ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
            ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
            ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
            dmGameSystem::EndRender(m_GameSystem);
            ProfileFrameEnd(profile);

            ASSERT_EQ(enabled_count, dmRender::TestGetSortedRenderListCount(m_RenderContext));
            CheckCounter(sprite ? "rmtp_Sprite" : "rmtp_Mesh", enabled_count, 1);
            if (!sprite)
            {
                uint32_t batches = enabled_count ? 1 : 0;
                CheckCounter("rmtp_MeshVertexCount", enabled_count * 3, batches);
                CheckCounter("rmtp_MeshVertexSize", enabled_count * 36, batches);
            }
            uint64_t draws = enabled_count ? (sprite || world_space ? 1 : enabled_count) : 0;
            ASSERT_EQ(draws, dmGraphics::GetDrawCount());
        }
        ASSERT_TRUE(dmGameObject::Final(m_Collection));
    }
};

class SpriteCounterTest : public ComponentCounterTest
{
    public:
    SpriteCounterTest() { SetContentFolder("sprite"); }
};

class MeshCounterTest : public ComponentCounterTest
{
    public:
    MeshCounterTest() { SetContentFolder("mesh"); }
};

// Guard the sprite count's single update per world when all components render.
TEST_F(SpriteCounterTest, AllEnabled)
{
    Run(true, 16);
}

// Guard batching and the exclusion of disabled sprites from the total.
TEST_F(SpriteCounterTest, HalfEnabled)
{
    Run(true, 8);
}

// Guard the zero total when a populated sprite world has no enabled components.
TEST_F(SpriteCounterTest, AllDisabled)
{
    Run(true, 0);
}

// Guard the mesh count and both vertex statistics against per-mesh updates.
TEST_F(MeshCounterTest, AllEnabled)
{
    Run(false, 16);
}

// Guard disabled-mesh filtering in the component and vertex totals.
TEST_F(MeshCounterTest, HalfEnabled)
{
    Run(false, 8);
}

// Guard zero totals without vertex-statistic updates when no meshes render.
TEST_F(MeshCounterTest, AllDisabled)
{
    Run(false, 0);
}

// Keep the existing world-space batching's totals and update count covered.
TEST_F(MeshCounterTest, WorldSpace)
{
    Run(false, 16, true);
}

// Disabled meshes must release their local buffers after an in-place material change.
TEST_F(MeshCounterTest, WorldSpaceAllDisabled)
{
    Run(false, 0, true);
}

// Keep component counts available in both builds without registering duplicate memory properties.
TEST(ComponentProperties, TextureAndParticleCounts)
{
    EXPECT_NE((const Counter*)0, FindCounter("rmtp_GuiDynamicTextures"));
    EXPECT_NE((const Counter*)0, FindCounter("rmtp_ParticleVertexCount"));
    EXPECT_EQ((const Counter*)0, FindCounter("rmtp_GuiDynamicTexturesSizeMb"));
    EXPECT_EQ((const Counter*)0, FindCounter("rmtp_ParticleVertexSize"));
    EXPECT_EQ((const Counter*)0, FindCounter("rmtp_ParticleVertexSizeGPU"));
}

#if defined(DM_MEMORY_SCOPES)
class ParticleMemoryTest : public ParticleFxTest
{
    public:
    void SetUp() override
    {
        dmMemProfile::Initialize();
        const HMemoryScope component = MemoryScopeRegister(MemoryScopeRegister(0, "Component"), "particlefxc");
        m_VertexBuffer = MemoryScopeRegister(component, "VertexBuffer");
        ParticleFxTest::SetUp();
    }

    void TearDown() override
    {
        ParticleFxTest::TearDown();
        dmMemProfile::GetScopeStats(m_Stats);
        EXPECT_EQ(0u, m_Stats[m_VertexBuffer].m_LiveBytes);
        dmMemProfile::Finalize();
    }

    dmMemProfile::ScopeStats m_Stats[dmMemProfile::MAX_SCOPES];
    HMemoryScope             m_VertexBuffer;
};

// Deferred draws reuse one CPU buffer owned by the particle component until its world is deleted.
TEST_F(ParticleMemoryTest, VertexBuffer)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/particlefx/valid_particlefx.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmGameObject::GetIdentifier(instance);
    receiver.m_Fragment = dmHashString64("particlefx");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash, (uintptr_t)instance, (uintptr_t)dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor, 0, 0, 0));
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    HProfile profile = ProfileFrameBegin();
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    for (uint32_t i = 0; i < 2; ++i)
    {
        DM_MEMORY_SCOPE("Draw");
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        dmMemProfile::GetScopeStats(m_Stats);
        EXPECT_GT(m_Stats[m_VertexBuffer].m_LiveBytes, 0u);
        EXPECT_EQ(1u, m_Stats[m_VertexBuffer].m_TotalCount);
    }

    ProfileFrameEnd(profile);
    const Counter* vertices = FindCounter("rmtp_ParticleVertexCount");
    ASSERT_NE((const Counter*)0, vertices);
    EXPECT_GT(vertices->m_Value, 0u);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}
#endif

extern "C" void dmExportedSymbols();

int main(int argc, char** argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    dmDDF::RegisterAllTypes();
    ProfileListener listener = {};
    listener.m_Create = CreateListener;
    listener.m_CreatePropertyU32 = CreateU32;
    listener.m_CreatePropertyF32 = CreateF32;
    listener.m_PropertyAddU32 = AddU32;
    listener.m_FrameBegin = BeginFrame;
    ProfileRegisterProfiler("CounterTest", &listener);
    ProfileInitialize();
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    ProfileFinalize();
    ProfileUnregisterProfiler("CounterTest");
    return result;
}
