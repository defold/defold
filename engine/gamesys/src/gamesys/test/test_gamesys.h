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

#ifndef DM_TEST_GAMESYS_H
#define DM_TEST_GAMESYS_H

#include <graphics/graphics_test.hpp>
#include <resource/resource.h>

#include <dlib/buffer.h>
#include <dlib/configfile.h>
#include <dlib/context_registry.h>
#include <dlib/dstrings.h>
#include <dlib/testutil.h>
#include <hid/hid.h>
#include <platform/window.hpp>

#include <sound/sound.h>
#include <gameobject/component.h>
#include <extension/extension.h>
#include <extension/extension.hpp>
#include <physics/physics.h>
#include <rig/rig.h>

#include "gamesys/gamesys.h"
#include "gamesys/scripts/script_buffer.h"
#include "../components/comp_gui_private.h" // BoxVertex

#include <dmsdk/dlib/configfile.h>
#include <dmsdk/dlib/jobsystem.h>
#include <dmsdk/graphics/graphics.h>
#include <dmsdk/render/render.h>
#include <dmsdk/script/script.h>
#include <dmsdk/gamesys/script.h>

#include <testmain/testmain.h>

#include <jc_test/jc_test.h>

#include <string.h>

static inline dmGameObject::HInstance Spawn(dmResource::HFactory factory, dmGameObject::HCollection collection, const char* prototype_name, dmhash_t id, dmGameObject::HPropertyContainer properties,
                                            const dmVMath::Point3& position, const dmVMath::Quat& rotation, const dmVMath::Vector3& scale)
{
    dmGameObject::HPrototype prototype = 0x0;
    if (dmResource::Get(factory, prototype_name, (void**)&prototype) == dmResource::RESULT_OK)
    {
        dmGameObject::HInstance result = dmGameObject::Spawn(collection, prototype, prototype_name, id, properties, position, rotation, scale);
        dmResource::Release(factory, prototype);
        return result;
    }
    return 0x0;
}

static inline dmGameObject::HInstance Spawn(dmResource::HFactory factory, dmGameObject::HCollection collection, const char* prototype_name, dmhash_t id)
{
    return Spawn(factory, collection, prototype_name, id, 0, dmVMath::Point3(0, 0, 0), dmVMath::Quat(0, 0, 0, 1), dmVMath::Vector3(1, 1, 1));
}

struct Params
{
    const char* m_ValidResource;
    const char* m_InvalidResource;
    const char* m_TempResource;
};

struct ProjectOptions
{
    uint32_t m_MaxCollisionCount;
    uint32_t m_MaxCollisionObjectCount;
    uint32_t m_MaxContactPointCount;
    uint32_t m_MaxInstances;
    uint32_t m_TriggerOverlapCapacity;
    uint32_t m_PhysicsWorkerCount;
    float    m_Scale;
    float    m_VelocityThreshold;
    uint8_t  m_3D : 1;
};

static inline const char* GamesysContentFolderFromResourcePath(const char* path)
{
    static char folder[64];
    if (!path || path[0] != '/') {
        return "";
    }

    const char* start = path + 1;
    const char* end = strchr(start, '/');
    if (!end || end == start) {
        return "";
    }

    size_t len = end - start;
    if (len >= sizeof(folder)) {
        len = sizeof(folder) - 1;
    }
    memcpy(folder, start, len);
    folder[len] = 0;
    return folder;
}

static inline bool GamesysHasCurrentTestParam()
{
    const jc_test_fixture* fixture = jc_test_get_fixture();
    return fixture && fixture->parent != 0;
}

template<typename T>
class CustomizableGamesysTest : public jc_test_params_class<T>
{
public:
    CustomizableGamesysTest() {
      memset(&m_projectOptions, 0, sizeof(m_projectOptions));
      m_ContentFolder = "input";
    }

    ProjectOptions m_projectOptions;
    virtual const char* GetContentFolder() const { return m_ContentFolder; }
protected:
    void SetContentFolder(const char* folder) { m_ContentFolder = folder; }

    void SetUp(ProjectOptions& options) {
        m_projectOptions = options;
    }

    void SetUp() override = 0;

    const char* m_ContentFolder;
};

template<typename T>
class GamesysTest : public CustomizableGamesysTest<T>
{
public:
    GamesysTest() {
        // Default configuration values for the engine. Subclass GamesysTest and ovewrite in constructor.
        m_ExtraConfig = "";
        m_GameSystem = 0;
        this->m_projectOptions.m_MaxCollisionCount = 0;
        this->m_projectOptions.m_MaxCollisionObjectCount = 0;
        this->m_projectOptions.m_MaxContactPointCount = 0;
        this->m_projectOptions.m_MaxInstances = 1024;
        this->m_projectOptions.m_3D = false;
        this->m_projectOptions.m_Scale = 1.0f;
        this->m_projectOptions.m_VelocityThreshold = 1.0f;
    }
protected:
    void SetUp() override;
    void TearDown() override;
    virtual void SetUpGameSystem(const dmGameSystem::ContextParams&)
    {
    }

    virtual void ConfigureFactoryParams(dmResource::NewFactoryParams*)
    {
    }

    virtual void ConfigureJobSystemParams(JobSystemCreateParams*)
    {
    }

    void SetupComponentCreateContext(dmGameObject::ComponentTypeCreateCtx& component_create_ctx, dmGameObject::ComponentTypeCreateCtxImpl& component_create_ctx_impl);

    void WaitForTestsDone(int update_count, bool render, bool* result);

    const char* m_ExtraConfig;

    dmGameSystem::HContext      m_GameSystem;
    dmGameObject::UpdateContext m_UpdateContext;
    dmGameObject::HRegister m_Register;
    dmGameObject::HCollection m_Collection;
    dmResource::HFactory m_Factory;
    dmConfigFile::HConfig m_Config;

    HWindow m_Window;
    dmScript::HContext m_ScriptContext;
    dmGraphics::HContext m_GraphicsContext;
    HJobContext m_JobContext;
    dmRender::HRenderContext m_RenderContext;
    dmGameSystem::PhysicsContextBox2D m_PhysicsContextBox2D;
    dmGameSystem::PhysicsContextBullet3D m_PhysicsContextBullet3D;
    dmGui::HContext m_GuiContext;
    dmHID::HContext m_HidContext;
    dmInput::HContext m_InputContext;
    dmInputDDF::GamepadMapsRuntime* m_GamepadMapsDDF;
    dmGameSystem::SpriteContext m_SpriteContext;
    dmGameSystem::CollectionProxyContext m_CollectionProxyContext;
    dmGameSystem::FactoryContext m_FactoryContext;
    dmGameSystem::CollectionFactoryContext m_CollectionFactoryContext;
    dmGameSystem::ModelContext m_ModelContext;
    dmGameSystem::LabelContext m_LabelContext;
    dmRig::HRigContext m_RigContext;
    dmGameObject::ModuleContext m_ModuleContext;
    dmHashTable64<void*> m_Contexts;
    ExtensionAppParams  m_AppParams;
    ExtensionParams     m_Params;
    HContextRegistry    m_ContextRegistry;
};

class ScriptBaseTest : public GamesysTest<const char*>
{
public:
    void SetUp() override
    {
        GamesysTest::SetUp();

        // A fatal assertion returns only from the base SetUp function.
        // Its remaining contexts have not been initialized in that case.
        if (jc_test_get_fixture()->fatal)
            return;

        m_Scriptlibcontext.m_Factory         = m_Factory;
        m_Scriptlibcontext.m_Register        = m_Register;
        m_Scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
        m_Scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
        m_Scriptlibcontext.m_ScriptContext   = m_ScriptContext;
        m_Scriptlibcontext.m_JobContext      = m_JobContext;

        dmGameSystem::InitializeScriptLibs(m_Scriptlibcontext);
    }

    void TearDown() override
    {
        dmGameSystem::FinalizeScriptLibs(m_Scriptlibcontext);

        GamesysTest::TearDown();
    }

    virtual ~ScriptBaseTest() { }

    dmGameSystem::ScriptLibContext m_Scriptlibcontext;
};

// sets up test context for various 2D physics/collision-object tests
class CollisionObject2DTest : public GamesysTest<const char*>
{
public:
    CollisionObject2DTest() {
      SetContentFolder("collision_object");
      // override configuration values specified in GamesysTest()
      m_projectOptions.m_MaxCollisionCount = 32;
      m_projectOptions.m_MaxContactPointCount = 64;
      m_projectOptions.m_3D = false;
    }
};

struct GroupAndMaskParams {
    const char* m_Actions;
    const bool m_CollisionExpected;
};

class GroupAndMask2DTest : public GamesysTest<GroupAndMaskParams>
{
public:
    GroupAndMask2DTest() {
      SetContentFolder("collision_object");
      // override configuration values specified in GamesysTest()
      m_projectOptions.m_MaxCollisionCount = 32;
      m_projectOptions.m_MaxContactPointCount = 64;
      m_projectOptions.m_3D = false;
    }
};

class GroupAndMask3DTest : public GamesysTest<GroupAndMaskParams>
{
public:
    GroupAndMask3DTest() {
      SetContentFolder("collision_object");
      // override configuration values specified in GamesysTest()
      m_projectOptions.m_MaxCollisionCount = 32;
      m_projectOptions.m_MaxContactPointCount = 64;
      m_projectOptions.m_MaxCollisionObjectCount = 512;
      m_projectOptions.m_3D = true;
    }
};

class Trigger2DTest : public CollisionObject2DTest
{
public:
	Trigger2DTest() {
		m_projectOptions.m_TriggerOverlapCapacity = 1;
	}
};

class VelocityThreshold2DTest : public CollisionObject2DTest
{
public:
	VelocityThreshold2DTest() {
		m_projectOptions.m_Scale = 0.1;
		m_projectOptions.m_VelocityThreshold = 20;
	}
};

class ResourceTest : public GamesysTest<const char*>
{
public:
    virtual ~ResourceTest() {}
    const char* GetContentFolder() const override { return GamesysHasCurrentTestParam() ? GamesysContentFolderFromResourcePath(GetParam()) : m_ContentFolder; }
};

struct ResourceReloadParams
{
    const char* m_FilenameEnding;
    const char* m_InitialResource;
    const char* m_SecondResource;
};

class ResourceReloadTest : public GamesysTest<ResourceReloadParams>
{
public:
    virtual ~ResourceReloadTest() {}
};

struct ResourceFailParams
{
    const char* m_ValidResource;
    const char* m_InvalidResource;
};

class ResourceFailTest : public GamesysTest<ResourceFailParams>
{
public:
    ~ResourceFailTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_ValidResource); }
};

class InvalidVertexSpaceTest : public GamesysTest<const char*>
{
public:
    ~InvalidVertexSpaceTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam()); }
};

class ComponentTest : public ScriptBaseTest
{
public:
    ComponentTest() { SetContentFolder("collision_object"); }
    ~ComponentTest() override = default;
    const char* GetContentFolder() const override { return GamesysHasCurrentTestParam() ? GamesysContentFolderFromResourcePath(GetParam()) : m_ContentFolder; }
};

class Bullet3DComponentTest : public ScriptBaseTest
{
    public:
    Bullet3DComponentTest()
    {
        SetContentFolder("collision_object");
        m_projectOptions.m_3D = true;
        m_projectOptions.m_Scale = 0.1f;
    }
    ~Bullet3DComponentTest() override = default;
};

class ComponentFailTest : public GamesysTest<const char*>
{
public:
    ~ComponentFailTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam()); }
};

class BufferMetadataTest : public GamesysTest<const char*>
{
public:
    BufferMetadataTest() { SetContentFolder("buffer"); }
    ~BufferMetadataTest() override = default;
};

struct FactoryTestParams
{
    const char* m_GOPath;
    const char* m_PrototypePath; // If set, then it uses "Dynamic Prototype"
    bool m_IsDynamic;
    bool m_IsPreloaded;
};

class FactoryTest : public GamesysTest<FactoryTestParams>
{
public:
    ~FactoryTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

class FactoryRecursivePrototypeTest : public GamesysTest<FactoryTestParams>
{
public:
    ~FactoryRecursivePrototypeTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

struct CollectionFactoryTestParams
{
    const char* m_GOPath;
    const char* m_PrototypePath; // If set, then it uses "Dynamic Prototype"
    bool m_IsDynamic;
    bool m_IsPreloaded;
};

class CollectionFactoryTest : public GamesysTest<CollectionFactoryTestParams>
{
public:
    ~CollectionFactoryTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

class CollectionFactoryRecursivePrototypeTest : public GamesysTest<CollectionFactoryTestParams>
{
public:
    ~CollectionFactoryRecursivePrototypeTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

// Use the engine's inline setup for tests that draw captured components alongside
// components that still submit directly to the render list.
template <typename Base>
class InlineRenderTest : public Base
{
protected:
    void SetUpGameSystem(const dmGameSystem::ContextParams& params) override
    {
        this->m_GameSystem = dmGameSystem::NewContext(params, dmRender::RENDER_FRAME_PREPARATION_LEGACY);
        ASSERT_NE((dmGameSystem::HContext)0, this->m_GameSystem);
    }
};

class SpriteTest : public InlineRenderTest<ScriptBaseTest>
{
public:
    SpriteTest() { SetContentFolder("sprite"); }
    ~SpriteTest() override = default;
};

class ParticleFxTest : public ScriptBaseTest
{
public:
    ParticleFxTest() { SetContentFolder("particlefx"); }
    ~ParticleFxTest() override = default;
};


class WindowTest : public GamesysTest<const char*>
{
public:
    WindowTest() { SetContentFolder("window"); }
    ~WindowTest() override = default;
};

struct DrawCountParams
{
    const char* m_GOPath;
    uint64_t m_ExpectedDrawCount;
};

class DrawCountTest : public InlineRenderTest<GamesysTest<DrawCountParams> >
{
public:
    ~DrawCountTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

struct BoxRenderParams
{
    const static uint8_t MAX_VERTICES_IN_9_SLICED_QUAD = 16;
    const static uint8_t MAX_INDICES_IN_9_SLICED_QUAD = 3 * 2 * 9;

    const char* m_GOPath;
    dmGameSystem::BoxVertex m_ExpectedVertices[MAX_VERTICES_IN_9_SLICED_QUAD];
    uint8_t m_ExpectedVerticesCount;
    int m_ExpectedIndices[MAX_INDICES_IN_9_SLICED_QUAD];
};

class BoxRenderTest : public InlineRenderTest<GamesysTest<BoxRenderParams> >
{
public:
    ~BoxRenderTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

class GamepadConnectedTest : public GamesysTest<const char*>
{
public:
    ~GamepadConnectedTest() override = default;
};

struct ResourcePropParams {
    const char* m_PropertyName;
    const char* m_ResourcePath;
    const char* m_ResourcePathNotFound;
    const char* m_ResourcePathInvExt;
    const char* m_Component0;
    const char* m_Component1;
    const char* m_Component2;
    const char* m_Component3;
    const char* m_Component4;
    const char* m_Component5;
};

class ResourcePropTest : public GamesysTest<ResourcePropParams>
{
protected:
    void SetUp() override
    {
        GamesysTest::SetUp();
    }
public:
    ~ResourcePropTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_ResourcePath); }
};

class FlipbookTest : public GamesysTest<const char*>
{
public:
    ~FlipbookTest() override = default;
};

struct CursorTestParams
{
    const char* m_AnimationId;
    float m_CursorStart;
    float m_PlaybackRate;
    float m_Expected[16];
    uint8_t m_ExpectedCount;
};

class CursorTest : public GamesysTest<CursorTestParams>
{
public:
    CursorTest() { SetContentFolder("gui"); }
    ~CursorTest() override = default;
    const char* GetContentFolder() const override { return GamesysHasCurrentTestParam() ? "sprite" : m_ContentFolder; }
};

class FontTest : public GamesysTest<const char*>
{
public:
    FontTest() { SetContentFolder("font"); }
    ~FontTest() override = default;
};

class GuiTest : public InlineRenderTest<ScriptBaseTest>
{
public:
    GuiTest() { SetContentFolder("gui"); }
    ~GuiTest() override = default;
};

struct ScriptComponentTestParams
{
    const char* m_GOPath;
    const char* m_ComponentType; // E.g. "modelc"
    const char* m_ComponentName; // E.g. "model"
};

class ScriptComponentTest : public GamesysTest<ScriptComponentTestParams>
{
public:
    ~ScriptComponentTest() override = default;
    const char* GetContentFolder() const override { return GamesysContentFolderFromResourcePath(GetParam().m_GOPath); }
};

class SoundTest : public GamesysTest<const char*>
{
public:
    SoundTest()
    {
        SetContentFolder("sound");
        m_ExtraConfig = "[sound]\nmax_sound_instances = 1\n";
    }
    ~SoundTest() override = default;
};

class RenderConstantsTest : public GamesysTest<const char*>
{
public:
    RenderConstantsTest() { SetContentFolder("material"); }
    virtual ~RenderConstantsTest() {}
};

class MaterialTest : public ScriptBaseTest
{
public:
    MaterialTest() { SetContentFolder("material"); }
    ~MaterialTest() override = default;
};

class ModelTest : public ScriptBaseTest
{
public:
    ModelTest() { SetContentFolder("model"); }
    ~ModelTest() override = default;
};

class MiscTests : public ScriptBaseTest
{
public:
    MiscTests() { SetContentFolder("misc"); }
    virtual ~MiscTests() {}
};

class ShaderTest : public GamesysTest<const char*>
{
public:
    ShaderTest() { SetContentFolder("shader"); }
    ~ShaderTest() override = default;
};

class SysTest : public ScriptBaseTest
{
public:
    SysTest() { SetContentFolder("sys"); }
    ~SysTest() override = default;
};

bool CopyResource(const char* content_folder, const char* src, const char* dst);
bool UnlinkResource(const char* content_folder, const char* name);

template<typename T>
void GamesysTest<T>::SetupComponentCreateContext(dmGameObject::ComponentTypeCreateCtx& component_create_ctx, dmGameObject::ComponentTypeCreateCtxImpl& component_create_ctx_impl)
{
    component_create_ctx_impl.m_ContextRegistry = m_ContextRegistry;
    component_create_ctx.m_Impl = &component_create_ctx_impl;
    component_create_ctx.m_Script = m_ScriptContext;
    component_create_ctx.m_Register = m_Register;
    component_create_ctx.m_Factory = m_Factory;
    component_create_ctx.m_Config = m_Config;
    ContextRegistrySet(m_ContextRegistry, GRAPHICS_CONTEXT_NAME, m_GraphicsContext);
    ContextRegistrySet(m_ContextRegistry, RENDER_CONTEXT_NAME, m_RenderContext);
    ContextRegistrySet(m_ContextRegistry, "guic", m_GuiContext);
    ContextRegistrySet(m_ContextRegistry, "gui_scriptc", m_ScriptContext);
    component_create_ctx.m_Contexts.SetCapacity(3, 8);
    component_create_ctx.m_Contexts.Put(dmHashString64(GRAPHICS_CONTEXT_NAME), m_GraphicsContext);
    component_create_ctx.m_Contexts.Put(dmHashString64(RENDER_CONTEXT_NAME), m_RenderContext);
    component_create_ctx.m_Contexts.Put(dmHashString64("guic"), m_GuiContext);
    component_create_ctx.m_Contexts.Put(dmHashString64("gui_scriptc"), m_ScriptContext);
}

template<typename T>
void GamesysTest<T>::SetUp()
{
    dmSound::Initialize(0x0, 0x0);

    m_UpdateContext.m_DT = 1.0f / 60.0f;

    JobSystemCreateParams job_thread_create_param = {0};
    job_thread_create_param.m_ThreadCount = 1;
    ConfigureJobSystemParams(&job_thread_create_param);
    m_JobContext = JobSystemCreate(&job_thread_create_param);

    dmResource::NewFactoryParams params;
    params.m_MaxResources = 64;
    params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
    params.m_JobThreadContext = m_JobContext;
    ConfigureFactoryParams(&params);

    char path[1024];
    m_Factory = dmResource::NewFactory(&params, dmTestUtil::MakeHostPathf(path, sizeof(path), "build/src/gamesys/test/%s", this->GetContentFolder()));
    ASSERT_NE((dmResource::HFactory)0, m_Factory); // Probably a sign that the previous test wasn't properly shut down

    WindowCreateParams win_params;
    WindowCreateParamsInitialize(&win_params);
#if defined(DM_TEST_GAMESYS_METAL)
    win_params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
    win_params.m_Width = 64;
    win_params.m_Height = 64;
    win_params.m_Hidden = true;
    win_params.m_FocusOnShow = false;
#endif
    m_Window = dmPlatform::NewWindow();
    dmPlatform::OpenWindow(m_Window, win_params);

    m_HidContext = dmHID::NewContext(dmHID::NewContextParams());
    dmHID::Init(m_HidContext);
    dmHID::SetWindow(m_HidContext, m_Window);


    dmGraphics::InstallAdapter();
    dmGraphics::ResetDrawCount(); // for the unit test

    dmGraphics::ContextParams graphics_context_params;
    graphics_context_params.m_Window = m_Window;
    graphics_context_params.m_JobContext = m_JobContext;
#if defined(DM_TEST_GAMESYS_METAL)
    graphics_context_params.m_VerifyGraphicsCalls = true;
    graphics_context_params.m_Width = 64;
    graphics_context_params.m_Height = 64;
#endif

    m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);

    dmScript::ContextParams script_context_params = {};
    script_context_params.m_Factory = m_Factory;
    script_context_params.m_GraphicsContext = m_GraphicsContext;
    m_ScriptContext = dmScript::NewContext(script_context_params);
    dmScript::Initialize(m_ScriptContext);

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    if (this->m_projectOptions.m_3D)
    {
        lua_pushstring(L, "bullet3d");
    }
#ifdef DM_PHYSICS_BOX2D_V3
    else
    {
        lua_pushstring(L, "box2dv3");
    }
#else
    else
    {
        lua_pushstring(L, "box2dv2");
    }
#endif
    lua_setglobal(L, "PHYSICS");

    dmGui::NewContextParams gui_params;
    gui_params.m_ScriptContext = m_ScriptContext;
    gui_params.m_HidContext = m_HidContext;
    m_GuiContext = dmGui::NewContext(&gui_params);

    m_Register = dmGameObject::NewRegister();
    dmGameObject::Initialize(m_Register, m_ScriptContext);

    char config_buffer[128];
    dmSnPrintf(config_buffer, sizeof(config_buffer), "[physics]\nscale = %.9g\n[box2d]\nworker_count = %u\n%s", this->m_projectOptions.m_Scale, this->m_projectOptions.m_PhysicsWorkerCount, m_ExtraConfig);
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config_buffer, strlen(config_buffer), 0, 0, &m_Config));

    ExtensionAppParamsInitialize(&m_AppParams);
    ExtensionParamsInitialize(&m_Params);
    m_ContextRegistry = ContextRegistryCreate();
    dmGameObject::SetContextRegistry(m_Register, m_ContextRegistry);
    ExtensionAppParamsSetContextRegistry(&m_AppParams, m_ContextRegistry);
    ExtensionParamsSetContextRegistry(&m_Params, m_ContextRegistry);

    m_Params.m_L = dmScript::GetLuaState(m_ScriptContext);
    m_Params.m_ResourceFactory = m_Factory;
    m_Params.m_ConfigFile = m_Config;
    ContextRegistrySet(m_ContextRegistry, LUA_CONTEXT_NAME, dmScript::GetLuaState(m_ScriptContext));
    ContextRegistrySet(m_ContextRegistry, CONFIGFILE_CONTEXT_NAME, m_Config);
    ContextRegistrySet(m_ContextRegistry, JOB_SYSTEM_CONTEXT_NAME, m_JobContext);

    dmExtension::AppInitialize(&m_AppParams);
    dmExtension::Initialize(&m_Params);

    dmRender::RenderContextParams render_params;
    render_params.m_MaxRenderTypes = 10;
    render_params.m_MaxInstances = 1000;
    render_params.m_MaxRenderTargets = 10;
    render_params.m_ScriptContext = m_ScriptContext;
    render_params.m_MaxCharacters = 256;
    render_params.m_MaxBatches = 128;
    m_RenderContext = dmRender::NewRenderContext(m_GraphicsContext, render_params);

    dmInput::NewContextParams input_params;
    input_params.m_HidContext = m_HidContext;
    input_params.m_RepeatDelay = 0.3f;
    input_params.m_RepeatInterval = 0.1f;
    input_params.m_GamepadDeadZone = 0.2f;
    m_InputContext = dmInput::NewContext(input_params);

    dmGameSystem::PhysicsContext* physics_context = 0;

    memset(&m_PhysicsContextBox2D, 0, sizeof(m_PhysicsContextBox2D));
    memset(&m_PhysicsContextBullet3D, 0, sizeof(m_PhysicsContextBullet3D));

    if (this->m_projectOptions.m_3D)
    {
        m_PhysicsContextBullet3D.m_BaseContext.m_MaxCollisionCount = this->m_projectOptions.m_MaxCollisionCount;
        m_PhysicsContextBullet3D.m_BaseContext.m_MaxContactPointCount = this->m_projectOptions.m_MaxContactPointCount;
        m_PhysicsContextBullet3D.m_BaseContext.m_MaxCollisionObjectCount = this->m_projectOptions.m_MaxCollisionObjectCount;

        m_PhysicsContextBullet3D.m_BaseContext.m_MaxCollisionCount = 64;
        m_PhysicsContextBullet3D.m_BaseContext.m_MaxContactPointCount = 128;
        m_PhysicsContextBullet3D.m_BaseContext.m_MaxCollisionObjectCount = 512;
        m_PhysicsContextBullet3D.m_BaseContext.m_PhysicsType = dmGameSystem::PHYSICS_ENGINE_BULLET3D;

        dmPhysics::NewContextParams context3DParams = dmPhysics::NewContextParams();
        context3DParams.m_Scale = this->m_projectOptions.m_Scale;
        context3DParams.m_VelocityThreshold = this->m_projectOptions.m_VelocityThreshold;
        context3DParams.m_TriggerOverlapCapacity = this->m_projectOptions.m_TriggerOverlapCapacity;
        m_PhysicsContextBullet3D.m_Context = dmPhysics::NewContext3D(context3DParams);

        physics_context = &m_PhysicsContextBullet3D.m_BaseContext;
    }
    else
    {
        m_PhysicsContextBox2D.m_BaseContext.m_MaxCollisionCount = this->m_projectOptions.m_MaxCollisionCount;
        m_PhysicsContextBox2D.m_BaseContext.m_MaxContactPointCount = this->m_projectOptions.m_MaxContactPointCount;
        m_PhysicsContextBox2D.m_BaseContext.m_MaxCollisionObjectCount = this->m_projectOptions.m_MaxCollisionObjectCount;

        m_PhysicsContextBox2D.m_BaseContext.m_MaxCollisionCount = 64;
        m_PhysicsContextBox2D.m_BaseContext.m_MaxContactPointCount = 128;
        m_PhysicsContextBox2D.m_BaseContext.m_MaxCollisionObjectCount = 512;
        m_PhysicsContextBox2D.m_BaseContext.m_PhysicsType = dmGameSystem::PHYSICS_ENGINE_BOX2D;
        m_PhysicsContextBox2D.m_BaseContext.m_Box2DVelocityIterations = 10;
        m_PhysicsContextBox2D.m_BaseContext.m_Box2DPositionIterations = 10;
        m_PhysicsContextBox2D.m_BaseContext.m_Box2DSubStepCount = 4;

        dmPhysics::NewContextParams context2DParams = dmPhysics::NewContextParams();
        context2DParams.m_Config = m_Config;
        context2DParams.m_Scale = this->m_projectOptions.m_Scale;
        context2DParams.m_VelocityThreshold = this->m_projectOptions.m_VelocityThreshold;
        context2DParams.m_TriggerOverlapCapacity = this->m_projectOptions.m_TriggerOverlapCapacity;
        m_PhysicsContextBox2D.m_Context = dmPhysics::NewContext2D(context2DParams);

        physics_context = &m_PhysicsContextBox2D.m_BaseContext;
    }

    m_SpriteContext.m_RenderContext = m_RenderContext;
    m_SpriteContext.m_MaxSpriteCount = 32;
    m_SpriteContext.m_Factory = m_Factory;

    m_CollectionProxyContext.m_Factory = m_Factory;
    m_CollectionProxyContext.m_MaxCollectionProxyCount = 8;

    m_FactoryContext.m_MaxFactoryCount = 128;
    m_FactoryContext.m_ScriptContext = m_ScriptContext;
    m_FactoryContext.m_Factory = m_Factory;
    m_CollectionFactoryContext.m_MaxCollectionFactoryCount = 128;
    m_CollectionFactoryContext.m_ScriptContext = m_ScriptContext;
    m_CollectionFactoryContext.m_Factory = m_Factory;

    m_LabelContext.m_RenderContext = m_RenderContext;
    m_LabelContext.m_MaxLabelCount = 32;
    m_LabelContext.m_Subpixels     = 0;

    m_ModelContext.m_RenderContext = m_RenderContext;
    m_ModelContext.m_Factory = m_Factory;
    m_ModelContext.m_MaxModelCount = 128;
    m_ModelContext.m_MaxBoneMatrixTextureWidth = 1024;
    m_ModelContext.m_MaxBoneMatrixTextureHeight = 1024;

    dmBuffer::NewContext(); // ???

    m_Contexts.OffsetCapacity(16);
    m_Contexts.Put(dmHashString64("goc"), m_Register);
    m_Contexts.Put(dmHashString64("collectionc"), m_Register);
    m_Contexts.Put(dmHashString64("scriptc"), m_ScriptContext);
    m_Contexts.Put(dmHashString64("luac"), &m_ModuleContext);
    m_Contexts.Put(dmHashString64("guic"), m_GuiContext);
    m_Contexts.Put(dmHashString64("gui_scriptc"), m_ScriptContext);
    m_Contexts.Put(dmHashString64("fontc"), m_RenderContext);
    m_Contexts.Put(dmHashString64("lightc"), m_RenderContext);
    m_Contexts.Put(dmHashString64("tilemapc"), &m_PhysicsContextBox2D);

    dmResource::RegisterTypes(m_Factory, &m_Contexts);

    // Capture tests use the engine registration path. Other fixtures provide
    // individual component contexts so they can configure each one directly.
    dmGameSystem::ContextParams game_params;
    game_params.m_Factory = m_Factory;
    game_params.m_Register = m_Register;
    game_params.m_RenderContext = m_RenderContext;
    SetUpGameSystem(game_params);
    if (jc_test_get_fixture()->fatal)
    {
        return;
    }

    if (m_GameSystem)
    {
        dmGameSystem::InitializeParams init;
        init.m_Config = m_Config;
        init.m_ScriptContext = m_ScriptContext;
        init.m_InputContext = m_InputContext;
        init.m_PhysicsContext = physics_context;
        ASSERT_TRUE(dmGameSystem::Initialize(m_GameSystem, init));
    }
    else
    {
        dmResource::Result r = dmGameSystem::RegisterResourceTypes(m_Factory, m_RenderContext, m_InputContext, physics_context, &m_ModelContext);
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    dmResource::Get(m_Factory, "/input/valid.gamepadsc", (void**)&m_GamepadMapsDDF);
    ASSERT_NE((void*)0, m_GamepadMapsDDF);
    dmInput::RegisterGamepads(m_InputContext, m_GamepadMapsDDF);

    dmGameObject::ComponentTypeCreateCtxImpl component_create_ctx_impl;
    dmGameObject::ComponentTypeCreateCtx component_create_ctx;
    SetupComponentCreateContext(component_create_ctx, component_create_ctx_impl);
    dmGameObject::CreateRegisteredComponentTypes(&component_create_ctx);

    if (!m_GameSystem)
    {
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::RegisterComponentTypes(m_Factory, m_Register, m_RenderContext, physics_context, &m_SpriteContext,
                                                                                &m_CollectionProxyContext, &m_FactoryContext, &m_CollectionFactoryContext, &m_ModelContext, &m_LabelContext));
    }

    dmRender::SetLightBufferCount(m_RenderContext, 32);

    dmGameObject::SortComponentTypes(m_Register);

    // TODO: Investigate why the ConsumeInputInCollectionProxy test fails if the components are actually sorted (the way they're supposed to)
    //dmGameObject::SortComponentTypes(m_Register);

    m_Collection = dmGameObject::NewCollection("collection", m_Factory, m_Register, this->m_projectOptions.m_MaxInstances, 0x0);
}

template<typename T>
void GamesysTest<T>::TearDown()
{
    dmGameObject::PostUpdate(m_Register);
    dmGameObject::DeleteCollections(m_Register);
    if (m_GameSystem)
    {
        EXPECT_TRUE(dmGameSystem::Finalize(m_GameSystem));
    }

    m_Collection = 0;

    dmResource::Release(m_Factory, m_GamepadMapsDDF);

    dmResource::DeregisterTypes(m_Factory, &m_Contexts);

    dmGameObject::ComponentTypeCreateCtxImpl component_create_ctx_impl;
    dmGameObject::ComponentTypeCreateCtx component_create_ctx;
    SetupComponentCreateContext(component_create_ctx, component_create_ctx_impl);
    dmGameObject::DestroyRegisteredComponentTypes(&component_create_ctx);

    dmGameObject::DeleteRegister(m_Register);

    dmSound::Finalize();
    dmInput::DeleteContext(m_InputContext);
    dmRender::DeleteRenderContext(m_RenderContext, m_ScriptContext);
    dmHID::Final(m_HidContext);
    dmHID::DeleteContext(m_HidContext);
    dmGui::DeleteContext(m_GuiContext, m_ScriptContext);

    dmExtension::Finalize(&m_Params);

    ExtensionParamsFinalize(&m_Params);

    dmScript::Finalize(m_ScriptContext);
    dmScript::DeleteContext(m_ScriptContext);
    dmResource::DeleteFactory(m_Factory);
    if (m_GameSystem)
    {
        dmGameSystem::DeleteContext(m_GameSystem);
    }

    JobSystemDestroy(m_JobContext);
    dmGraphics::CloseWindow(m_GraphicsContext);
    dmGraphics::DeleteContext(m_GraphicsContext);
    dmPlatform::CloseWindow(m_Window);
    dmPlatform::DeleteWindow(m_Window);

    if (m_PhysicsContextBullet3D.m_Context)
    {
        dmPhysics::DeleteContext3D(m_PhysicsContextBullet3D.m_Context);
    }

    if (m_PhysicsContextBox2D.m_Context)
    {
        dmPhysics::DeleteContext2D(m_PhysicsContextBox2D.m_Context);
    }

    dmExtension::AppFinalize(&m_AppParams);
    ExtensionAppParamsFinalize(&m_AppParams);
    ContextRegistryDestroy(m_ContextRegistry);

    dmBuffer::DeleteContext();
    dmConfigFile::Delete(m_Config);
}

template<typename T>
void GamesysTest<T>::WaitForTestsDone(int update_count, bool render, bool* result)
{
    if (result)
        *result = false;

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    bool tests_done = false;
    int count = update_count;
    while (!tests_done && --count > 0)
    {
        if (render && m_GameSystem)
        {
            ASSERT_TRUE(dmGameSystem::BeginFrame(m_GameSystem));
        }

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        if (render && m_GameSystem)
        {
            dmGameSystem::BeginRender(m_GameSystem, 0, m_UpdateContext.m_DT, false);
            ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
            ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
            ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
            dmGameSystem::EndRender(m_GameSystem);
        }
        else
        {
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            if (render)
            {
                dmRender::RenderListBegin(m_RenderContext);
                ASSERT_TRUE(dmGameObject::Render(m_Collection));
                dmRender::RenderListEnd(m_RenderContext);
                ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
            }
        }

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    if (count <= 0)
    {
        dmLogError("Waited %d frames for test to finish. Aborting.", update_count);
    }
    ASSERT_LT(0, count);

    if (!result)
    {
        ASSERT_TRUE(tests_done);
    }
    else
    {
        *result = tests_done;
    }
}

class ScriptImageTest : public GamesysTest<const char*>
{
public:
    ScriptImageTest() { SetContentFolder("image"); }
protected:
    void SetUp() override
    {
        GamesysTest::SetUp();

        m_ScriptLibContext.m_Factory         = m_Factory;
        m_ScriptLibContext.m_Register        = m_Register;
        m_ScriptLibContext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
        m_ScriptLibContext.m_GraphicsContext = m_GraphicsContext;
        m_ScriptLibContext.m_ScriptContext   = m_ScriptContext;
        dmGameSystem::InitializeScriptLibs(m_ScriptLibContext);

        L = dmScript::GetLuaState(m_ScriptContext);
    }
    void TearDown() override
    {
        dmGameSystem::FinalizeScriptLibs(m_ScriptLibContext);
        GamesysTest::TearDown();
    }

    lua_State* L;
    dmGameSystem::ScriptLibContext m_ScriptLibContext;
};

// Specific test class for testing dmBuffers in scripts
class ScriptBufferTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        dmBuffer::NewContext();

        dmScript::ContextParams script_context_params = {};
        m_Context = dmScript::NewContext(script_context_params);
        dmScript::Initialize(m_Context);

        m_ScriptLibContext.m_Factory = 0x0;
        m_ScriptLibContext.m_Register = 0x0;
        m_ScriptLibContext.m_LuaState = dmScript::GetLuaState(m_Context);
        m_ScriptLibContext.m_ScriptContext = m_Context;
        dmGameSystem::InitializeScriptLibs(m_ScriptLibContext);

        L = dmScript::GetLuaState(m_Context);

        const dmBuffer::StreamDeclaration streams_decl[] = {
            {dmHashString64("rgb"), dmBuffer::VALUE_TYPE_UINT16, 3},
            {dmHashString64("a"), dmBuffer::VALUE_TYPE_FLOAT32, 1},
        };

        m_Count = 256;
        dmBuffer::Create(m_Count, streams_decl, 2, &m_Buffer);
    }

    void TearDown() override
    {
        if( m_Buffer )
            dmBuffer::Destroy(m_Buffer);

        dmGameSystem::FinalizeScriptLibs(m_ScriptLibContext);
        dmScript::Finalize(m_Context);
        dmScript::DeleteContext(m_Context);

        dmBuffer::DeleteContext();
    }

    dmGameSystem::ScriptLibContext m_ScriptLibContext;
    dmScript::HContext m_Context;
    lua_State* L;
    dmBuffer::HBuffer m_Buffer;
    uint32_t m_Count;
};

struct CopyBufferTestParams
{
    uint32_t m_Count;
    uint32_t m_DstOffset;
    uint32_t m_SrcOffset;
    uint32_t m_CopyCount;
    bool m_ExpectedOk;
};

class ScriptBufferCopyTest : public jc_test_params_class<CopyBufferTestParams>
{
protected:
    void SetUp() override
    {
        dmBuffer::NewContext();
        dmScript::ContextParams script_context_params = {};
        m_Context = dmScript::NewContext(script_context_params);

        m_ScriptLibContext.m_Factory = 0x0;
        m_ScriptLibContext.m_Register = 0x0;
        m_ScriptLibContext.m_LuaState = dmScript::GetLuaState(m_Context);
        m_ScriptLibContext.m_ScriptContext = m_Context;
        dmGameSystem::InitializeScriptLibs(m_ScriptLibContext);

        dmScript::Initialize(m_Context);
        L = dmScript::GetLuaState(m_Context);


        const dmBuffer::StreamDeclaration streams_decl[] = {
            {dmHashString64("rgb"), dmBuffer::VALUE_TYPE_UINT16, 3},
            {dmHashString64("a"), dmBuffer::VALUE_TYPE_FLOAT32, 1},
        };

        const CopyBufferTestParams& p = GetParam();
        dmBuffer::Create(p.m_Count, streams_decl, 2, &m_Buffer);
    }

    void TearDown() override
    {
        dmBuffer::Destroy(m_Buffer);

        dmGameSystem::FinalizeScriptLibs(m_ScriptLibContext);

        dmScript::Finalize(m_Context);
        dmScript::DeleteContext(m_Context);

        dmBuffer::DeleteContext();
    }

    dmGameSystem::ScriptLibContext m_ScriptLibContext;
    dmScript::HContext m_Context;
    lua_State* L;
    dmBuffer::HBuffer m_Buffer;
};

class LabelTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_Position = dmVMath::Point3(0.0);
        m_Size = dmVMath::Vector3(2.0, 2.0, 0.0);
        m_Scale = dmVMath::Vector3(1.0, 1.0, 0.0);

        m_BottomLeft = dmVMath::Point3(0.0, 0.0, 0.0);
        m_TopLeft = dmVMath::Point3(0.0, m_Size.getY(), 0.0);
        m_TopRight = dmVMath::Point3(m_Size.getX(), m_Size.getY(), 0.0);
        m_BottomRight = dmVMath::Point3(m_Size.getX(), 0.0, 0.0);

        m_Rotation = dmVMath::EulerToQuat(dmVMath::Vector3(0, 0, -180));
        m_Rotation = normalize(m_Rotation);
    }

    dmVMath::Quat m_Rotation;
    dmVMath::Point3 m_Position;
    dmVMath::Point3 m_BottomLeft;
    dmVMath::Point3 m_TopLeft;
    dmVMath::Point3 m_TopRight;
    dmVMath::Point3 m_BottomRight;
    dmVMath::Vector3 m_Size;
    dmVMath::Vector3 m_Scale;
};

#endif // DM_TEST_GAMESYS_H
