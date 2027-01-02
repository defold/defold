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
#include "gamesys/gamesys_context_private.h"
#include <render/render_command.h>
#include <dlib/thread.h>
#include <render/render_ddf.h>
#include <render/render_target_ddf.h>
#include <gameobject/gameobject_script.h>
#include "gamesys/resources/res_buffer.h"
#include "gamesys/resources/res_mesh.h"
#include "gamesys/resources/res_meshset.h"
#include "gamesys/resources/res_texture.h"

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

using namespace dmVMath;

#if !defined(DM_TEST_EXTERN_INIT_FUNCTIONS)
    bool GameSystemTest_PlatformInit()
    {
        return true;
    }
    void GameSystemTest_PlatformExit()
    {
    }
#endif

// Reloading these resources needs an update to clear any dirty data and get to a good state.
static const char* update_after_reload[] = {"/tile/valid.tilemapc", "/tile/valid_tilegrid_collisionobject.goc"};

bool RunString(lua_State* L, const char* script)
{
    if (luaL_dostring(L, script) != 0)
    {
        dmLogError("%s", lua_tolstring(L, -1, 0));
        return false;
    }
    return true;
}

bool CopyResource(const char* content_folder, const char* src, const char* dst)
{
    char src_path[128];
    dmTestUtil::MakeHostPathf(src_path, sizeof(src_path), "build/src/gamesys/test/%s/%s", content_folder, src);
    FILE* src_f = fopen(src_path, "rb");
    if (src_f == 0x0)
        return false;
    char dst_path[128];
    dmTestUtil::MakeHostPathf(dst_path, sizeof(dst_path), "build/src/gamesys/test/%s/%s", content_folder, dst);
    FILE* dst_f = fopen(dst_path, "wb");
    if (dst_f == 0x0)
    {
        fclose(src_f);
        return false;
    }
    char buffer[1024];
    int c = fread(buffer, 1, sizeof(buffer), src_f);
    while (c > 0)
    {
        fwrite(buffer, 1, c, dst_f);
        c = fread(buffer, 1, sizeof(buffer), src_f);
    }

    fclose(src_f);
    fclose(dst_f);

    return true;
}

bool UnlinkResource(const char* content_folder, const char* name)
{
    char path[128];
    dmTestUtil::MakeHostPathf(path, sizeof(path), "build/src/gamesys/test/%s/%s", content_folder, name);
    return dmSys::Unlink(path) == 0;
}

void DeleteInstance(dmGameObject::HCollection collection, dmGameObject::HInstance instance) {
    dmGameObject::UpdateContext ctx;
    dmGameObject::Update(collection, &ctx);
    dmGameObject::Delete(collection, instance, false);
    dmGameObject::PostUpdate(collection);
}

CollectionProxyComponentRef GetCollectionProxyComponentRef(dmGameObject::HInstance instance, dmhash_t component_id)
{
    uint32_t component_type = 0;
    dmGameObject::HComponent component = 0;
    dmGameObject::HComponentWorld world = 0;
    EXPECT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, component_id, &component_type, &component, &world));
    EXPECT_NE((void*)0, component);
    EXPECT_NE((void*)0, world);

    CollectionProxyComponentRef proxy_ref;
    proxy_ref.m_World = (dmGameSystem::HCollectionProxyWorld) world;
    proxy_ref.m_Component = (dmGameSystem::HCollectionProxyComponent) component;
    return proxy_ref;
}

dmGameObject::HCollection GetCollectionByName(dmGameObject::HRegister regist, const char* name)
{
    dmGameObject::HCollection collection = dmGameObject::GetCollectionByHash(regist, dmHashString64(name));
    EXPECT_NE(0, collection);
    return collection;
}

void ConfigureCollectionProxy(CollectionProxyComponentRef proxy, const char* collection_path, dmGameObject::Result expected_load_result)
{
    ASSERT_EQ(dmGameSystem::SET_COLLECTION_PATH_RESULT_OK, dmGameSystem::CollectionProxySetCollectionPath(proxy.m_World, proxy.m_Component, collection_path));
    ASSERT_EQ(expected_load_result, dmGameSystem::CompCollectionProxyLoad(proxy.m_World, proxy.m_Component, 0, 0));
    if (expected_load_result != dmGameObject::RESULT_OK)
        return;

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyInitialize(proxy.m_World, proxy.m_Component));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyEnable(proxy.m_World, proxy.m_Component));
}

void UpdateAndPostUpdateCollection(dmGameObject::HCollection collection, dmGameObject::UpdateContext* update_context, dmGameObject::HRegister regist)
{
    ASSERT_TRUE(dmGameObject::Update(collection, update_context));
    ASSERT_TRUE(dmGameObject::PostUpdate(collection));
    dmGameObject::PostUpdate(regist);
}

// Reload preserves the resource handle held by existing users, including display profiles.
TEST_P(ResourceTest, Test)
{
    const char* resource_name = GetParam();
    void* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, resource_name, &resource));
    ASSERT_NE((void*)0, resource);

    HResourceDescriptor descriptor = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, resource_name, &descriptor));
    ASSERT_EQ(resource, dmResource::GetResource(descriptor));
    dmResource::Release(m_Factory, resource);
}

TEST_P(ResourceTest, TestPreload)
{
    const char* resource_name = GetParam();
    void* resource;
    dmResource::HPreloader pr = dmResource::NewPreloader(m_Factory, resource_name);
    dmResource::Result r;

    uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
    while (dmTime::GetMonotonicTime() < stop_time)
    {
        // Simulate running at 30fps
        r = dmResource::UpdatePreloader(pr, 0, 0, 33*1000);
        if (r != dmResource::RESULT_PENDING)
            break;
        dmTime::Sleep(33*1000);
    }

    ASSERT_EQ(dmResource::RESULT_OK, r);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, resource_name, &resource));

    dmResource::DeletePreloader(pr);
    dmResource::Release(m_Factory, resource);
}

TEST_P(ResourceTest, TestPreloadAsync)
{
    const char* resource_name = GetParam();
    void* resource;
    dmResource::HPreloader pr = dmResource::NewPreloader(m_Factory, resource_name);
    dmResource::Result r;

    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetAsyncTextureLoad(null_context, true);

    uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
    while (dmTime::GetMonotonicTime() < stop_time)
    {
        // Simulate running at 30fps
        r = dmResource::UpdatePreloader(pr, 0, 0, 33*1000);
        if (r != dmResource::RESULT_PENDING)
            break;
        dmTime::Sleep(33*1000);
    }

    ASSERT_EQ(dmResource::RESULT_OK, r);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, resource_name, &resource));

    dmResource::DeletePreloader(pr);
    dmResource::Release(m_Factory, resource);
}

class TextureResourceTest : public ResourceTest { public: TextureResourceTest() { SetContentFolder("texture"); } };
class RenderTargetResourceTest : public ResourceTest { public: RenderTargetResourceTest() { SetContentFolder("render_target"); } };
class TileGrid3DResourceTest : public ResourceTest
{
public:
    TileGrid3DResourceTest()
    {
        SetContentFolder("tile");
        m_projectOptions.m_3D = true;
    }
};

TEST_F(TileGrid3DResourceTest, LoadTileGrid)
{
    void* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/tile/valid.tilemapc", &resource));
    ASSERT_NE((void*) 0, resource);
    dmResource::Release(m_Factory, resource);
}

static dmDDF::Result MakeRenderTargetBuffer(uint32_t color_count, uint32_t size, bool depth, dmArray<uint8_t>& buffer)
{
    dmRenderDDF::RenderTargetDesc desc = {};
    desc.m_Type = dmGraphics::TextureImage::TYPE_2D;
    dmRenderDDF::RenderTargetDesc::ColorAttachment attachments[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    desc.m_ColorAttachments.m_Data = attachments;
    desc.m_ColorAttachments.m_Count = color_count;
    for (uint32_t i = 0; i < color_count; ++i)
    {
        attachments[i].m_Width = size;
        attachments[i].m_Height = size;
        attachments[i].m_Format = dmGraphics::TextureImage::TEXTURE_FORMAT_RGBA;
    }

    if (depth)
    {
        desc.m_DepthStencilAttachment.m_Width = size;
        desc.m_DepthStencilAttachment.m_Height = size;
        desc.m_DepthStencilAttachment.m_TextureStorage = true;
    }

    return dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderTargetDesc::m_DDFDescriptor, buffer);
}

static dmResource::Result FillResourceFactory(dmResource::HFactory factory, dmArray<void*>& resources)
{
    dmGraphics::TextureImage image = {};
    dmArray<uint8_t> buffer;
    dmGameSystem::FillTextureResourceBuffer(&image, buffer);
    resources.SetCapacity(64);
    while (!resources.Full())
    {
        char path[64];
        dmSnPrintf(path, sizeof(path), "/capacity_%u.texturec", resources.Size());
        void* resource = 0;
        dmResource::Result result = dmResource::CreateResource(factory, path, buffer.Begin(), buffer.Size(), &resource);
        if (result != dmResource::RESULT_OK)
        {
            return result;
        }

        resources.Push(resource);
    }

    return dmResource::RESULT_OK;
}

// Reload updates existing named wrappers, including references held outside the target.
TEST_F(RenderTargetResourceTest, ReloadPreservesSharedAttachmentWrappers)
{
    const char* path = "/transaction.render_targetc";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(2, 4, true, buffer));
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**) &resource));

    dmGameSystem::TextureResource* color = 0;
    dmGameSystem::TextureResource* depth = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/transaction.render_targetc_color_0.texturec", (void**) &color));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/transaction.render_targetc_depth.texturec", (void**) &depth));
    dmGraphics::HRenderTarget previous_target = resource->m_RenderTarget;
    dmGraphics::HTexture previous_color = color->m_Texture;
    dmGraphics::HTexture previous_depth = depth->m_Texture;
    uint32_t asset_count = dmGraphics::TestGetAssetCount(m_GraphicsContext);

    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(2, 8, true, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

    ASSERT_EQ(color, resource->m_ColorAttachmentResources[0]);
    ASSERT_EQ(depth, resource->m_DepthAttachmentResource);
    ASSERT_NE(previous_target, resource->m_RenderTarget);
    ASSERT_NE(previous_color, color->m_Texture);
    ASSERT_NE(previous_depth, depth->m_Texture);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_target));
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_color));
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_depth));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, color->m_Texture));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, depth->m_Texture));
    ASSERT_EQ(8u, dmGraphics::GetTextureWidth(m_GraphicsContext, color->m_Texture));
    ASSERT_EQ(8u, (uint32_t) color->m_OriginalWidth);
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, color));
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, depth));
    ASSERT_EQ(asset_count, dmGraphics::TestGetAssetCount(m_GraphicsContext));

    dmResource::Release(m_Factory, resource);
    ASSERT_EQ((dmGraphics::HTexture) 0, color->m_Texture);
    ASSERT_EQ((dmGraphics::HTexture) 0, depth->m_Texture);
    dmResource::Release(m_Factory, color);
    dmResource::Release(m_Factory, depth);
}

// Removing an attachment empties retained wrappers; adding it again reuses the same path and wrapper.
TEST_F(RenderTargetResourceTest, RemovedAttachmentsCanBeAddedAgain)
{
    const char* path = "/attachments.render_targetc";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(2, 4, true, buffer));
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**) &resource));

    dmGameSystem::TextureResource* color = resource->m_ColorAttachmentResources[1];
    dmGameSystem::TextureResource* depth = resource->m_DepthAttachmentResource;
    dmResource::IncRef(m_Factory, color);
    dmResource::IncRef(m_Factory, depth);
    dmhash_t color_path = resource->m_ColorAttachmentPaths[1];
    dmhash_t depth_path = resource->m_DepthAttachmentPath;
    dmGraphics::HTexture previous_color = color->m_Texture;
    dmGraphics::HTexture previous_depth = depth->m_Texture;

    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(1, 8, false, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

    ASSERT_EQ((dmGameSystem::TextureResource*) 0, resource->m_ColorAttachmentResources[1]);
    ASSERT_EQ((dmGameSystem::TextureResource*) 0, resource->m_DepthAttachmentResource);
    ASSERT_EQ((dmhash_t) 0, resource->m_ColorAttachmentPaths[1]);
    ASSERT_EQ((dmhash_t) 0, resource->m_DepthAttachmentPath);
    ASSERT_EQ((dmGraphics::HTexture) 0, color->m_Texture);
    ASSERT_EQ((dmGraphics::HTexture) 0, depth->m_Texture);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_color));
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_depth));

    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(2, 16, true, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

    ASSERT_EQ(color, resource->m_ColorAttachmentResources[1]);
    ASSERT_EQ(depth, resource->m_DepthAttachmentResource);
    ASSERT_EQ(color_path, resource->m_ColorAttachmentPaths[1]);
    ASSERT_EQ(depth_path, resource->m_DepthAttachmentPath);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, color->m_Texture));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, depth->m_Texture));
    ASSERT_EQ(16u, dmGraphics::GetTextureWidth(m_GraphicsContext, color->m_Texture));
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, color));

    dmResource::Release(m_Factory, color);
    dmResource::Release(m_Factory, depth);
    dmResource::Release(m_Factory, resource);
}

// Exhaustion after one new attachment must roll back only staged resources, not the published target.
TEST_F(RenderTargetResourceTest, AttachmentReloadFailurePreservesPublishedTarget)
{
    const char* path = "/failure.render_targetc";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(1, 4, false, buffer));
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**) &resource));
    dmGameSystem::TextureResource* color = resource->m_ColorAttachmentResources[0];
    dmResource::IncRef(m_Factory, color);
    dmGraphics::HRenderTarget previous_target = resource->m_RenderTarget;
    dmGraphics::HTexture previous_color = color->m_Texture;
    uint32_t asset_count = dmGraphics::TestGetAssetCount(m_GraphicsContext);

    dmArray<void*> filler;
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, FillResourceFactory(m_Factory, filler));
    ASSERT_GT(filler.Size(), 0u);
    dmResource::Release(m_Factory, filler.Back());
    filler.Pop();

    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(3, 8, false, buffer));
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

    ASSERT_EQ(previous_target, resource->m_RenderTarget);
    ASSERT_EQ(previous_color, color->m_Texture);
    ASSERT_EQ(color, resource->m_ColorAttachmentResources[0]);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_target));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, previous_color));
    ASSERT_EQ(4u, dmGraphics::GetTextureWidth(m_GraphicsContext, previous_color));
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, color));
    ASSERT_EQ(asset_count, dmGraphics::TestGetAssetCount(m_GraphicsContext));
    ASSERT_EQ((HResourceDescriptor) 0, dmResource::FindByHash(m_Factory, dmHashString64("/failure.render_targetc_color_1.texturec")));

    for (uint32_t i = 0; i < filler.Size(); ++i)
    {
        dmResource::Release(m_Factory, filler[i]);
    }

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    ASSERT_EQ(color, resource->m_ColorAttachmentResources[0]);
    ASSERT_EQ(8u, dmGraphics::GetTextureWidth(m_GraphicsContext, color->m_Texture));
    dmResource::Release(m_Factory, color);
    dmResource::Release(m_Factory, resource);
}

// Partial initial creation releases each attachment and native target exactly once.
TEST_F(RenderTargetResourceTest, AttachmentCreateFailureCleansUp)
{
    dmArray<void*> filler;
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, FillResourceFactory(m_Factory, filler));
    ASSERT_GT(filler.Size(), 0u);
    dmResource::Release(m_Factory, filler.Back());
    filler.Pop();
    uint32_t asset_count = dmGraphics::TestGetAssetCount(m_GraphicsContext);

    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(3, 8, false, buffer));
    void* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, dmResource::CreateResource(m_Factory, "/failed_create.render_targetc", buffer.Begin(), buffer.Size(), &resource));

    ASSERT_EQ((void*) 0, resource);
    ASSERT_EQ(asset_count, dmGraphics::TestGetAssetCount(m_GraphicsContext));
    ASSERT_EQ((HResourceDescriptor) 0, dmResource::FindByHash(m_Factory, dmHashString64("/failed_create.render_targetc_color_0.texturec")));
    ASSERT_EQ((HResourceDescriptor) 0, dmResource::FindByHash(m_Factory, dmHashString64("/failed_create.render_targetc")));
    for (uint32_t i = 0; i < filler.Size(); ++i)
    {
        dmResource::Release(m_Factory, filler[i]);
    }
}

// Preserve every resource-created color attachment between passes, matching OpenGL (#13603).
TEST_F(RenderTargetResourceTest, PreservesColorAttachments)
{
    dmRenderDDF::RenderTargetDesc desc = {};
    desc.m_Type = dmGraphics::TextureImage::TYPE_2D;
    dmRenderDDF::RenderTargetDesc::ColorAttachment attachments[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    desc.m_ColorAttachments.m_Data = attachments;
    desc.m_ColorAttachments.m_Count = dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS;
    for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        attachments[i].m_Width = 4;
        attachments[i].m_Height = 4;
        attachments[i].m_Format = dmGraphics::TextureImage::TEXTURE_FORMAT_RGBA;
    }
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderTargetDesc::m_DDFDescriptor, buffer));
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/preserve.render_targetc", buffer.Begin(), buffer.Size(), (void**) &resource));
    for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        dmGraphics::AttachmentOp load_op, store_op;
        dmGraphics::TestGetRenderTargetColorAttachmentOps(m_GraphicsContext, resource->m_RenderTarget, i, &load_op, &store_op);
        ASSERT_EQ(dmGraphics::ATTACHMENT_OP_LOAD, load_op);
        ASSERT_EQ(dmGraphics::ATTACHMENT_OP_STORE, store_op);
    }
    dmResource::Release(m_Factory, resource);
}

// Reject empty and zero-sized serialized attachments before creating a framebuffer.
TEST_F(RenderTargetResourceTest, InvalidAttachmentsFailToCreate)
{
    dmRenderDDF::RenderTargetDesc desc = {};
    desc.m_Type = dmGraphics::TextureImage::TYPE_2D;
    const uint32_t dimensions[][2] = {{0, 0}, {0, 32}, {64, 0}};
    dmRenderDDF::RenderTargetDesc::ColorAttachment attachments[2] = {};
    attachments[0].m_Width = 64;
    attachments[0].m_Height = 32;
    attachments[0].m_Format = attachments[1].m_Format = dmGraphics::TextureImage::TEXTURE_FORMAT_RGBA;
    // Cover an empty target, then invalid first and second color attachments.
    for (uint32_t i = 0; i < 1 + 2 * DM_ARRAY_SIZE(dimensions); ++i)
    {
        if (i > 0)
        {
            attachments[1].m_Width = dimensions[(i - 1) % DM_ARRAY_SIZE(dimensions)][0];
            attachments[1].m_Height = dimensions[(i - 1) % DM_ARRAY_SIZE(dimensions)][1];
            desc.m_ColorAttachments.m_Data = i <= DM_ARRAY_SIZE(dimensions) ? &attachments[1] : attachments;
            desc.m_ColorAttachments.m_Count = i <= DM_ARRAY_SIZE(dimensions) ? 1 : 2;
        }
        dmArray<uint8_t> buffer;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderTargetDesc::m_DDFDescriptor, buffer));
        void* resource = 0;
        ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, dmResource::CreateResource(m_Factory, "/invalid.render_targetc", buffer.Begin(), buffer.Size(), &resource));
        ASSERT_EQ((void*) 0, resource);
    }
}

// Invalid attachments on hot reload must preserve the existing render target.
TEST_F(RenderTargetResourceTest, InvalidAttachmentsFailToReload)
{
    const char* path = "/render_target/valid.render_targetc";
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**) &resource));
    dmGraphics::HRenderTarget original = resource->m_RenderTarget;
    dmRenderDDF::RenderTargetDesc desc = {};
    desc.m_Type = dmGraphics::TextureImage::TYPE_2D;
    const uint32_t dimensions[][2] = {{0, 0}, {0, 32}, {64, 0}};
    dmRenderDDF::RenderTargetDesc::ColorAttachment attachments[2] = {};
    attachments[0].m_Width = 64;
    attachments[0].m_Height = 32;
    attachments[0].m_Format = attachments[1].m_Format = dmGraphics::TextureImage::TEXTURE_FORMAT_RGBA;
    // Cover an empty target, then invalid first and second color attachments.
    for (uint32_t i = 0; i < 1 + 2 * DM_ARRAY_SIZE(dimensions); ++i)
    {
        if (i > 0)
        {
            attachments[1].m_Width = dimensions[(i - 1) % DM_ARRAY_SIZE(dimensions)][0];
            attachments[1].m_Height = dimensions[(i - 1) % DM_ARRAY_SIZE(dimensions)][1];
            desc.m_ColorAttachments.m_Data = i <= DM_ARRAY_SIZE(dimensions) ? &attachments[1] : attachments;
            desc.m_ColorAttachments.m_Count = i <= DM_ARRAY_SIZE(dimensions) ? 1 : 2;
        }
        dmArray<uint8_t> buffer;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderTargetDesc::m_DDFDescriptor, buffer));
        ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
        ASSERT_EQ(original, resource->m_RenderTarget);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, original));
    }
    dmResource::Release(m_Factory, resource);
}

TEST_F(RenderTargetResourceTest, InvalidCubemapFailsToLoad)
{
    void* resource = 0;
    ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, dmResource::Get(m_Factory, "/render_target/invalid_cubemap.render_targetc", &resource));
    ASSERT_EQ((void*) 0, resource);
}

TEST_F(RenderTargetResourceTest, InvalidCubemapFailsToReload)
{
    const char* valid_path = "/render_target/valid.render_targetc";
    dmGameSystem::RenderTargetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, valid_path, (void**) &resource));
    ASSERT_NE((void*) 0, resource);

    dmGraphics::HRenderTarget original_render_target = resource->m_RenderTarget;
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, original_render_target));

    char invalid_host_path[256];
    dmTestUtil::MakeHostPathf(invalid_host_path, sizeof(invalid_host_path), "build/src/gamesys/test/%s/render_target/invalid_cubemap.render_targetc", GetContentFolder());
    uint32_t invalid_data_size = 0;
    uint8_t* invalid_data = dmTestUtil::ReadFile(invalid_host_path, &invalid_data_size);
    ASSERT_NE((uint8_t*) 0, invalid_data);

    ASSERT_EQ(dmResource::RESULT_FORMAT_ERROR, dmResource::SetResource(m_Factory, dmHashString64(valid_path), invalid_data, invalid_data_size));
    AlignedFree(invalid_data);

    ASSERT_EQ(original_render_target, resource->m_RenderTarget);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, resource->m_RenderTarget));
    dmResource::Release(m_Factory, resource);
}

// Float texture resources preserve their formats, dimensions, and mip counts.
TEST_F(TextureResourceTest, FloatTextureResources)
{
    ASSERT_EQ(64u, dmGraphics::GetTextureFormatBitsPerPixel(dmGraphics::TEXTURE_FORMAT_RGBA16F));
    ASSERT_EQ(128u, dmGraphics::GetTextureFormatBitsPerPixel(dmGraphics::TEXTURE_FORMAT_RGBA32F));

    dmGameSystem::TextureResource* texture_16f = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/texture/hdr_rgba16f.texturec", (void**)&texture_16f));
    ASSERT_NE((dmGameSystem::TextureResource*)0, texture_16f);

    dmGraphics::HTexture texture_16f_base = texture_16f->m_Texture;
    ASSERT_NE((dmGraphics::HTexture)0, texture_16f_base);
    ASSERT_EQ(dmGraphics::TEXTURE_FORMAT_RGBA16F, dmGraphics::TestGetTextureFormat(m_GraphicsContext, texture_16f_base));
    ASSERT_EQ(2u, dmGraphics::GetTextureWidth(m_GraphicsContext, texture_16f->m_Texture));
    ASSERT_EQ(2u, dmGraphics::GetTextureHeight(m_GraphicsContext, texture_16f->m_Texture));
    ASSERT_EQ(2u, dmGraphics::GetTextureMipmapCount(m_GraphicsContext, texture_16f->m_Texture));
    dmResource::Release(m_Factory, texture_16f);

    dmGameSystem::TextureResource* texture_32f = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/texture/hdr_rgba32f.texturec", (void**)&texture_32f));
    ASSERT_NE((dmGameSystem::TextureResource*)0, texture_32f);

    dmGraphics::HTexture texture_32f_base = texture_32f->m_Texture;
    ASSERT_NE((dmGraphics::HTexture)0, texture_32f_base);
    ASSERT_EQ(dmGraphics::TEXTURE_FORMAT_RGBA32F, dmGraphics::TestGetTextureFormat(m_GraphicsContext, texture_32f_base));
    ASSERT_EQ(2u, dmGraphics::GetTextureWidth(m_GraphicsContext, texture_32f->m_Texture));
    ASSERT_EQ(2u, dmGraphics::GetTextureHeight(m_GraphicsContext, texture_32f->m_Texture));
    ASSERT_EQ(1u, dmGraphics::GetTextureMipmapCount(m_GraphicsContext, texture_32f->m_Texture));
    dmResource::Release(m_Factory, texture_32f);
}

// Unsupported half-float textures fall back to a supported float alternative.
TEST_F(TextureResourceTest, FloatTextureSelectsSupportedAlternative)
{
    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetTextureFormats(null_context, dmGraphics::TestGetTextureFormats(null_context) & (~(1ULL << dmGraphics::TEXTURE_FORMAT_RGBA16F)));

    dmGameSystem::TextureResource* texture = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/texture/hdr_rgba16f.texturec", (void**)&texture));
    ASSERT_NE((dmGameSystem::TextureResource*)0, texture);

    dmGraphics::HTexture texture_base = texture->m_Texture;
    ASSERT_NE((dmGraphics::HTexture)0, texture_base);
    ASSERT_EQ(dmGraphics::TEXTURE_FORMAT_RGBA32F, dmGraphics::TestGetTextureFormat(m_GraphicsContext, texture_base));
    ASSERT_EQ(2u, dmGraphics::GetTextureMipmapCount(m_GraphicsContext, texture->m_Texture));
    dmResource::Release(m_Factory, texture);
}

// A blank texture remains available when no float alternative is supported.
TEST_F(TextureResourceTest, UnsupportedFloatTextureUsesBlankFallback)
{
    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetTextureFormats(null_context, dmGraphics::TestGetTextureFormats(null_context) & (~(1ULL << dmGraphics::TEXTURE_FORMAT_RGBA16F)));
    dmGraphics::TestSetTextureFormats(null_context, dmGraphics::TestGetTextureFormats(null_context) & (~(1ULL << dmGraphics::TEXTURE_FORMAT_RGBA32F)));

    dmGameSystem::TextureResource* texture = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/texture/hdr_rgba16f.texturec", (void**)&texture));
    ASSERT_NE((dmGameSystem::TextureResource*)0, texture);

    dmGraphics::HTexture texture_base = texture->m_Texture;
    ASSERT_NE((dmGraphics::HTexture)0, texture_base);
    ASSERT_EQ(dmGraphics::TEXTURE_FORMAT_RGBA, dmGraphics::TestGetTextureFormat(m_GraphicsContext, texture_base));
    ASSERT_EQ(1u, dmGraphics::GetTextureWidth(m_GraphicsContext, texture->m_Texture));
    ASSERT_EQ(1u, dmGraphics::GetTextureHeight(m_GraphicsContext, texture->m_Texture));
    dmResource::Release(m_Factory, texture);
}

TEST_F(TextureSetResourceTest, TestReloadTextureSet)
{
    const char* texture_set_path_a   = "/textureset/valid_a.t.texturesetc";
    const char* texture_set_path_b   = "/textureset/valid_b.t.texturesetc";
    const char* texture_set_path_tmp = "/textureset/tmp.t.texturesetc";

    dmGameSystem::TextureSetResource* resource = NULL;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, texture_set_path_a, (void**) &resource));
    ASSERT_NE((void*)0, resource);

    uint32_t original_width  = dmGraphics::GetOriginalTextureWidth(m_GraphicsContext, resource->m_Texture->m_Texture);
    uint32_t original_height = dmGraphics::GetOriginalTextureHeight(m_GraphicsContext, resource->m_Texture->m_Texture);

    // Swap compiled resources to simulate an atlas update
    ASSERT_TRUE(CopyResource(GetContentFolder(), texture_set_path_a, texture_set_path_tmp));
    ASSERT_TRUE(CopyResource(GetContentFolder(), texture_set_path_b, texture_set_path_a));
    ASSERT_TRUE(CopyResource(GetContentFolder(), texture_set_path_tmp, texture_set_path_b));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, texture_set_path_a, 0));

    // If the load truly was successful, we should have a new width/height for the internal image
    ASSERT_NE(original_width,dmGraphics::GetOriginalTextureWidth(m_GraphicsContext, resource->m_Texture->m_Texture));
    ASSERT_NE(original_height,dmGraphics::GetOriginalTextureHeight(m_GraphicsContext, resource->m_Texture->m_Texture));

    dmResource::Release(m_Factory, (void**) resource);
}

TEST_F(RenderResourceTest, TestRenderPrototypeResources)
{
    dmGameSystem::RenderScriptPrototype* render_prototype = NULL;
    const char* render_path = "/render/resources.renderc";

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, render_path, (void**) &render_prototype));
    ASSERT_NE((void*)0, render_prototype);
    ASSERT_EQ(3, render_prototype->m_RenderResources.Size());

    HResourceType res_type_render_target;
    HResourceType res_type_material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetTypeFromExtension(m_Factory, "materialc", &res_type_material));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetTypeFromExtension(m_Factory, "render_targetc", &res_type_render_target));

    HResourceDescriptor rd_mat = dmResource::FindByHash(m_Factory, dmHashString64("/render/material_valid.materialc"));
    ASSERT_NE((void*)0, rd_mat);

    HResourceDescriptor rd_rt = dmResource::FindByHash(m_Factory, dmHashString64("/render/render_target_valid.render_targetc"));
    ASSERT_NE((void*)0, rd_rt);

    HResourceType types[] = { res_type_material, res_type_material, res_type_render_target };
    void* resources[] = { dmResource::GetResource(rd_mat), dmResource::GetResource(rd_mat), dmResource::GetResource(rd_rt) };

    for (int i = 0; i < render_prototype->m_RenderResources.Size(); ++i)
    {
        ASSERT_NE((void*)0, render_prototype->m_RenderResources[i]);
        HResourceType res_type;
        dmResource::GetType(m_Factory, render_prototype->m_RenderResources[i], &res_type);
        ASSERT_EQ(types[i], res_type);
        ASSERT_EQ(resources[i], render_prototype->m_RenderResources[i]);
    }

    dmGameSystem::RenderTargetResource* rt = (dmGameSystem::RenderTargetResource*) dmResource::GetResource(rd_rt);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, rt->m_RenderTarget));
    ASSERT_EQ(dmGraphics::ASSET_TYPE_RENDER_TARGET, dmGraphics::GetAssetType(rt->m_RenderTarget));

    dmGraphics::HTexture attachment_0 = dmGraphics::GetRenderTargetTexture(m_GraphicsContext, rt->m_RenderTarget, dmGraphics::BUFFER_TYPE_COLOR0_BIT);
    dmGraphics::HTexture attachment_1 = dmGraphics::GetRenderTargetTexture(m_GraphicsContext, rt->m_RenderTarget, dmGraphics::BUFFER_TYPE_COLOR1_BIT);

    ASSERT_EQ(128, dmGraphics::GetTextureWidth(m_GraphicsContext, attachment_0));
    ASSERT_EQ(128, dmGraphics::GetTextureHeight(m_GraphicsContext, attachment_0));
    ASSERT_EQ(128, dmGraphics::GetTextureWidth(m_GraphicsContext, attachment_1));
    ASSERT_EQ(128, dmGraphics::GetTextureHeight(m_GraphicsContext, attachment_1));
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D, dmGraphics::GetTextureType(m_GraphicsContext, attachment_0));
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D, dmGraphics::GetTextureType(m_GraphicsContext, attachment_1));

    dmResource::Release(m_Factory, (void**) render_prototype);
}

// Reloaded dependencies refresh every named alias and inherited binding before the next frame is recorded.
TEST_F(RenderResourceTest, ReloadRefreshesNamedAndInheritedBindings)
{
    dmGameSystem::RenderScriptPrototype* prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/render/resources.renderc", (void**)&prototype));
    dmGameSystem::MaterialResource* material = (dmGameSystem::MaterialResource*)prototype->m_RenderResources[0];
    dmGameSystem::RenderTargetResource* target = (dmGameSystem::RenderTargetResource*)prototype->m_RenderResources[2];
    dmRender::HMaterial previous_material = material->m_Material;
    dmGraphics::HTexture previous_texture = target->m_ColorAttachmentResources[0]->m_Texture;
    dmRender::TestSetMaterial(m_RenderContext, previous_material);
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, previous_texture);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/render/material_valid.materialc", 0));
    ASSERT_EQ(previous_material, material->m_Material);
    ASSERT_EQ(material->m_Material, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((uint64_t)material->m_Material, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_material")));
    ASSERT_EQ((uint64_t)material->m_Material, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_material_2")));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/render/render_target_valid.render_targetc", 0));
    dmGraphics::HTexture texture = target->m_ColorAttachmentResources[0]->m_Texture;
    ASSERT_NE(previous_texture, texture);
    ASSERT_EQ(texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    ASSERT_EQ((uint64_t)target->m_RenderTarget, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_render_target")));

    dmResource::Release(m_Factory, prototype);
    ASSERT_EQ((dmRender::HMaterial)0, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
}

class RuntimeRenderResourceTest : public RenderResourceTest
{
    void ConfigureFactoryParams(dmResource::NewFactoryParams* params) override
    {
        params->m_Flags &= ~RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
    }
};

// Runtime replacement updates script names and inherited attachments, even after the declaring prototype is released.
TEST_F(RuntimeRenderResourceTest, ReplaceBoundResourcesWithoutReloadCallbacks)
{
    dmGameSystem::RenderScriptPrototype* prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/render/resources.renderc", (void**)&prototype));
    dmGameSystem::MaterialResource* material = (dmGameSystem::MaterialResource*)prototype->m_RenderResources[0];
    dmRender::TestSetMaterial(m_RenderContext, material->m_Material);
    const char* material_path = "/render/material_valid.materialc";
    void* material_bytes;
    uint32_t material_size;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, material_path, &material_bytes, &material_size));
    dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(material_path), material_bytes, material_size);
    free(material_bytes);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    ASSERT_EQ(material->m_Material, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((uint64_t)material->m_Material, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_material")));

    dmGameSystem::RenderTargetResource* target = (dmGameSystem::RenderTargetResource*)prototype->m_RenderResources[2];
    dmResource::IncRef(m_Factory, target);
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, target->m_ColorAttachmentResources[0]->m_Texture);
    dmhash_t path = dmHashString64("/render/render_target_valid.render_targetc");
    dmArray<uint8_t> bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(1, 4, false, bytes));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path, bytes.Begin(), bytes.Size()));
    ASSERT_EQ(target->m_RenderTarget, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_render_target")));
    ASSERT_EQ(target->m_ColorAttachmentResources[0]->m_Texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));

    dmResource::Release(m_Factory, prototype);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path, bytes.Begin(), bytes.Size()));
    ASSERT_EQ(target->m_ColorAttachmentResources[0]->m_Texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    dmResource::Release(m_Factory, target);
    ASSERT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
}

// Reloading or releasing an unused prototype must preserve shared bindings in the active renderer.
TEST_F(RenderResourceTest, ReloadAndDestroySharedPrototypePreserveBindings)
{
    dmGameSystem::RenderScriptPrototype* active = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/render/resources.renderc", (void**)&active));
    dmGameSystem::MaterialResource* material = (dmGameSystem::MaterialResource*)active->m_RenderResources[0];
    dmGameSystem::RenderTargetResource* target = (dmGameSystem::RenderTargetResource*)active->m_RenderResources[2];
    dmRenderDDF::RenderPrototypeDesc desc = {};
    desc.m_Script = "/render/render_script_valid.render_scriptc";
    dmRenderDDF::RenderPrototypeDesc::RenderResourceDesc resources[2] = {};
    resources[0].m_Name = "material";
    resources[0].m_Path = "/render/material_valid.materialc";
    resources[1].m_Name = "target";
    resources[1].m_Path = "/render/render_target_valid.render_targetc";
    desc.m_RenderResources.m_Data = resources;
    desc.m_RenderResources.m_Count = 2;
    dmArray<uint8_t> bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderPrototypeDesc::m_DDFDescriptor, bytes));
    dmGameSystem::RenderScriptPrototype* unused = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/render/unused.renderc", bytes.Begin(), bytes.Size(), (void**)&unused));
    dmRender::HMaterial expected_material = material->m_Material;
    dmGraphics::HTexture expected_texture = target->m_ColorAttachmentResources[0]->m_Texture;
    dmRender::TestSetMaterial(m_RenderContext, expected_material);
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, expected_texture);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64("/render/unused.renderc"), bytes.Begin(), bytes.Size()));
    EXPECT_EQ(expected_material, dmRender::GetContextMaterial(m_RenderContext));
    EXPECT_EQ(expected_texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    dmResource::Release(m_Factory, unused);
    EXPECT_EQ(expected_material, dmRender::GetContextMaterial(m_RenderContext));
    EXPECT_EQ(expected_texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    dmResource::Release(m_Factory, active);
    ASSERT_EQ((dmRender::HMaterial)0, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
}

struct WorkerTargetReload
{
    dmResource::HFactory m_Factory;
    const char*          m_Path;
    dmResource::Result   m_Result;
};

static void ReloadTargetOnWorker(void* data)
{
    WorkerTargetReload* reload = (WorkerTargetReload*)data;
    reload->m_Result = dmResource::ReloadResource(reload->m_Factory, reload->m_Path, 0);
}

// Worker reloads must fail before changing either bound or unbound targets and their shared wrappers.
TEST_F(RenderResourceTest, WorkerTargetReloadPreservesBindings)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    const char* path = "/render/render_target_valid.render_targetc";
    dmGameSystem::RenderTargetResource* target = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&target));
    dmGraphics::HRenderTarget original = target->m_RenderTarget;
    dmGameSystem::TextureResource* color = target->m_ColorAttachmentResources[0];
    dmGraphics::HTexture texture = color->m_Texture;
    for (uint32_t bound = 0; bound < 2; ++bound)
    {
        dmGraphics::HTexture binding = bound ? texture : 0;
        dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, binding);
        WorkerTargetReload reload = { m_Factory, path, dmResource::RESULT_OK };
        dmThread::Join(dmThread::New(ReloadTargetOnWorker, 0x20000, &reload, "ReloadTarget"));
        ASSERT_EQ(dmResource::RESULT_NOT_SUPPORTED, reload.m_Result);
        ASSERT_EQ(original, target->m_RenderTarget);
        ASSERT_EQ(color, target->m_ColorAttachmentResources[0]);
        ASSERT_EQ(texture, color->m_Texture);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture));
        ASSERT_EQ(binding, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    }

    dmResource::Release(m_Factory, target);
}

struct WorkerResourceRelease
{
    dmResource::HFactory m_Factory;
    void*                m_Resource;
};

static void ReleaseResourceOnWorker(void* data)
{
    WorkerResourceRelease* release = (WorkerResourceRelease*)data;
    dmResource::Release(release->m_Factory, release->m_Resource);
}

struct WorkerResourceLoad
{
    dmResource::HFactory m_Factory;
    const char*          m_Path;
    dmResource::Result   m_Result;
};

static void LoadResourceOnWorker(void* data)
{
    WorkerResourceLoad* load = (WorkerResourceLoad*)data;
    void* resource = 0;
    load->m_Result = dmResource::Get(load->m_Factory, load->m_Path, &resource);
}

// A shader can take the last factory slot. Its unpublished material must be destroyed on the owner.
TEST_F(RenderResourceTest, WorkerMaterialInsertionFailure)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    const char* path = "/render/material_valid.materialc";
    void* bytes = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, path, &bytes, &size));
    dmRenderDDF::MaterialDesc* desc = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage<dmRenderDDF::MaterialDesc>(bytes, size, &desc));
    dmhash_t program = dmHashString64(desc->m_Program);
    dmDDF::FreeMessage(desc);
    free(bytes);

    dmArray<void*> filler;
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, FillResourceFactory(m_Factory, filler));
    ASSERT_GT(filler.Size(), 0u);
    dmResource::Release(m_Factory, filler.Back());
    filler.Pop();

    WorkerResourceLoad load = { m_Factory, path, dmResource::RESULT_OK };
    dmThread::Join(dmThread::New(LoadResourceOnWorker, 0x20000, &load, "LoadMaterial"));
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, load.m_Result);
    ASSERT_EQ(0u, dmResource::GetRefCount(m_Factory, dmHashString64(path)));
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, program));
    dmResource::UpdateFactory(m_Factory);
    ASSERT_EQ(0u, dmResource::GetRefCount(m_Factory, program));
    for (uint32_t i = 0; i < filler.Size(); ++i)
    {
        dmResource::Release(m_Factory, filler[i]);
    }
}

// A failed worker load must not clear a retry's shared attachments during deferred destruction.
TEST_F(RenderResourceTest, WorkerTargetInsertionFailureThenRetry)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    const char* path = "/render/render_target_valid.render_targetc";
    uint32_t asset_count = dmGraphics::TestGetAssetCount(m_GraphicsContext);
    dmArray<void*> filler;
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, FillResourceFactory(m_Factory, filler));
    ASSERT_GE(filler.Size(), 4u);
    // The two color textures and depth texture consume the last three slots.
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmResource::Release(m_Factory, filler.Back());
        filler.Pop();
    }

    WorkerResourceLoad load = { m_Factory, path, dmResource::RESULT_OK };
    dmThread::Join(dmThread::New(LoadResourceOnWorker, 0x20000, &load, "LoadTarget"));
    ASSERT_EQ(dmResource::RESULT_OUT_OF_RESOURCES, load.m_Result);
    ASSERT_EQ(0u, dmResource::GetRefCount(m_Factory, dmHashString64(path)));
    for (uint32_t i = 0; i < filler.Size(); ++i)
    {
        dmResource::Release(m_Factory, filler[i]);
    }

    dmGameSystem::RenderTargetResource* target = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&target));
    dmGameSystem::TextureResource* color = target->m_ColorAttachmentResources[0];
    dmGameSystem::TextureResource* second = target->m_ColorAttachmentResources[1];
    dmGameSystem::TextureResource* depth = target->m_DepthAttachmentResource;
    dmGraphics::HTexture color_texture = color->m_Texture;
    dmGraphics::HTexture second_texture = second->m_Texture;
    dmGraphics::HTexture depth_texture = depth->m_Texture;
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, color));
    ASSERT_NE((dmGraphics::HTexture)0, color_texture);
    ASSERT_NE((dmGraphics::HTexture)0, second_texture);
    ASSERT_NE((dmGraphics::HTexture)0, depth_texture);
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, color_texture);
    dmResource::UpdateFactory(m_Factory);
    EXPECT_EQ(1u, dmResource::GetRefCount(m_Factory, color));
    EXPECT_EQ(color_texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    EXPECT_EQ(color_texture, color->m_Texture);
    EXPECT_EQ(second_texture, second->m_Texture);
    EXPECT_EQ(depth_texture, depth->m_Texture);
    EXPECT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, color_texture));
    EXPECT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, depth_texture));

    dmResource::Release(m_Factory, target);
    EXPECT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    EXPECT_EQ(asset_count, dmGraphics::TestGetAssetCount(m_GraphicsContext));
}

// A worker can drop the last material reference without touching bindings or deleting the program off-owner.
TEST_F(RenderResourceTest, WorkerFinalMaterialRelease)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    const char* path = "/render/material_valid.materialc";
    for (uint32_t bound = 0; bound < 2; ++bound)
    {
        dmGameSystem::MaterialResource* material = 0;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
        void* program = (void*)dmRender::GetMaterialProgram(material->m_Material);
        dmResource::IncRef(m_Factory, program);
        dmRender::HMaterial binding = bound ? material->m_Material : 0;
        dmRender::TestSetMaterial(m_RenderContext, binding);
        WorkerResourceRelease release = { m_Factory, material };
        dmThread::Join(dmThread::New(ReleaseResourceOnWorker, 0x20000, &release, "ReleaseMaterial"));
        ASSERT_EQ(binding, dmRender::GetContextMaterial(m_RenderContext));
        ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, program));
        dmResource::UpdateFactory(m_Factory);
        ASSERT_EQ((dmRender::HMaterial)0, dmRender::GetContextMaterial(m_RenderContext));
        ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, program));
        ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64(path)));
        dmResource::Release(m_Factory, program);
    }
}

// Reacquiring a target before owner cleanup keeps its attachment bindings and wrappers alive.
TEST_F(RenderResourceTest, ReacquireTargetAfterWorkerRelease)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    const char* path = "/render/render_target_valid.render_targetc";
    dmGameSystem::RenderTargetResource* target = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&target));
    dmGraphics::HTexture texture = target->m_ColorAttachmentResources[0]->m_Texture;
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, texture);
    WorkerResourceRelease release = { m_Factory, target };
    dmThread::Join(dmThread::New(ReleaseResourceOnWorker, 0x20000, &release, "ReleaseTarget"));
    void* retained = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, &retained));
    ASSERT_EQ((void*)target, retained);
    dmResource::UpdateFactory(m_Factory);
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, retained));
    ASSERT_EQ(texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    dmResource::Release(m_Factory, retained);
    ASSERT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
}

// Bindings survive prototype destruction while dependencies have other owners, then clear on final release.
TEST_F(RenderResourceTest, RetainedDependenciesClearBindingsOnFinalRelease)
{
    dmGameSystem::RenderScriptPrototype* prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/render/resources.renderc", (void**)&prototype));
    dmGameSystem::MaterialResource* material = (dmGameSystem::MaterialResource*)prototype->m_RenderResources[0];
    dmGameSystem::RenderTargetResource* target = (dmGameSystem::RenderTargetResource*)prototype->m_RenderResources[2];
    dmResource::IncRef(m_Factory, material);
    dmResource::IncRef(m_Factory, target);
    dmRender::HMaterial expected_material = material->m_Material;
    dmGraphics::HTexture expected_texture = target->m_ColorAttachmentResources[0]->m_Texture;
    dmRender::TestSetMaterial(m_RenderContext, expected_material);
    dmRender::TestSetTextureBindingByUnit(m_RenderContext, 0, expected_texture);

    dmResource::Release(m_Factory, prototype);
    ASSERT_EQ(expected_material, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ(expected_texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));

    dmResource::Release(m_Factory, material);
    ASSERT_EQ((dmRender::HMaterial)0, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ(expected_texture, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
    dmResource::Release(m_Factory, target);
    ASSERT_EQ((dmGraphics::HTexture)0, dmRender::TestGetTextureBindingByUnit(m_RenderContext, 0));
}

// Failed prototype acquisition keeps the old script and registry; successful replacement preserves bindings to surviving resources.
TEST_F(RenderResourceTest, FailedPrototypeReplacementPreservesBindings)
{
    dmGameSystem::RenderScriptPrototype* prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/render/resources.renderc", (void**)&prototype));
    dmGameSystem::MaterialResource* material = (dmGameSystem::MaterialResource*)prototype->m_RenderResources[0];
    dmRender::HRenderScript script = prototype->m_Script;
    dmRender::HMaterial handle = material->m_Material;
    uint32_t references = dmResource::GetRefCount(m_Factory, material);
    dmRender::TestSetMaterial(m_RenderContext, handle);

    dmRenderDDF::RenderPrototypeDesc desc = {};
    desc.m_Script = "/render/render_script_valid.render_scriptc";
    dmRenderDDF::RenderPrototypeDesc::RenderResourceDesc resources[2] = {};
    resources[0].m_Name = "replacement";
    resources[0].m_Path = "/render/material_valid.materialc";
    resources[1].m_Name = "missing";
    resources[1].m_Path = "/render/missing.materialc";
    desc.m_RenderResources.m_Data = resources;
    desc.m_RenderResources.m_Count = DM_ARRAY_SIZE(resources);
    dmArray<uint8_t> bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmRenderDDF::RenderPrototypeDesc::m_DDFDescriptor, bytes));
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::SetResource(m_Factory, dmHashString64("/render/resources.renderc"), bytes.Begin(), bytes.Size()));
    ASSERT_EQ(script, prototype->m_Script);
    ASSERT_EQ(script, dmRender::TestGetRenderScriptInstanceScript(prototype->m_Instance));
    ASSERT_EQ(handle, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((uint64_t)handle, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_material")));
    ASSERT_EQ((uint64_t)0, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("replacement")));
    ASSERT_EQ(references, dmResource::GetRefCount(m_Factory, material));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/render/resources.renderc", 0));
    ASSERT_EQ(handle, dmRender::GetContextMaterial(m_RenderContext));
    ASSERT_EQ((uint64_t)handle, dmRender::TestGetRenderScriptInstanceResource(prototype->m_Instance, dmHashString64("test_material")));
    dmResource::Release(m_Factory, prototype);
}

TEST_F(DataResourceTest, DataResourceContents)
{
    dmGameSystem::DataResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/data/valid.datac", (void**)&resource));
    ASSERT_NE((void*)0, resource);

    const dmGameSystemDDF::Data* ddf = dmGameSystem::GetDDFData(resource);
    ASSERT_NE((void*)0, ddf);

    ASSERT_EQ(2u, ddf->m_Tags.m_Count);
    EXPECT_STREQ("tag-one", ddf->m_Tags[0]);
    EXPECT_STREQ("tag-two", ddf->m_Tags[1]);

    EXPECT_STREQ("hello", ddf->m_Data.m_Kind.m_String);

    dmResource::Release(m_Factory, (void*)resource);
}

TEST_F(DataResourceTest, PrebuiltData)
{
    dmGameSystem::DataResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/data/prebuilt.datac", (void**)&resource));
    ASSERT_NE((void*)0, resource);

    const dmGameSystemDDF::Data* ddf = dmGameSystem::GetDDFData(resource);
    ASSERT_NE((void*)0, ddf);

    ASSERT_EQ(2u, ddf->m_Tags.m_Count);
    EXPECT_STREQ("tag-one", ddf->m_Tags[0]);
    EXPECT_STREQ("tag-two", ddf->m_Tags[1]);

    EXPECT_STREQ("hello", ddf->m_Data.m_Kind.m_String);

    dmResource::Release(m_Factory, (void*)resource);
}

TEST_F(LightResourceTest, LightResourcePrototype)
{
    /////////////////////////////////
    // Test point light
    /////////////////////////////////
    dmGameSystem::LightResource* res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/light/valid_point.point_light.lightc", (void**)&res));
    ASSERT_NE((void*)0, res); 

    dmRender::HLightPrototype light_prototype = dmGameSystem::GetLightPrototype(res);
    ASSERT_NE((dmRender::HLightPrototype)0, light_prototype);

    dmRender::LightPrototypeParams proto;
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, light_prototype, &proto));

    ASSERT_EQ(dmRender::LIGHT_TYPE_POINT, proto.m_Type);
    ASSERT_VEC4(dmVMath::Vector4(1.0f, 0.5f, 0.25f, 1.0f), proto.m_Color);
    ASSERT_NEAR(2.0f, proto.m_Intensity, EPSILON);
    ASSERT_NEAR(10.0f, proto.m_Range, EPSILON);

    dmResource::Release(m_Factory, (void*)res);

    /////////////////////////////////
    // Test directional light
    /////////////////////////////////
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/light/valid_directional_light.directional_light.lightc", (void**)&res));
    ASSERT_NE((void*)0, res);

    light_prototype = dmGameSystem::GetLightPrototype(res);
    ASSERT_NE((dmRender::HLightPrototype)0, light_prototype);
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, light_prototype, &proto));

    ASSERT_EQ(dmRender::LIGHT_TYPE_DIRECTIONAL, proto.m_Type);
    ASSERT_VEC4(dmVMath::Vector4(1.0f, 0.0f, 0.0f, 1.0f), proto.m_Color);
    ASSERT_NEAR(3.0f, proto.m_Intensity, EPSILON);

    dmResource::Release(m_Factory, (void*)res);

    /////////////////////////////////
    // Test ambient light
    /////////////////////////////////
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/light/valid_ambient_light.ambient_light.lightc", (void**)&res));
    ASSERT_NE((void*)0, res);

    light_prototype = dmGameSystem::GetLightPrototype(res);
    ASSERT_NE((dmRender::HLightPrototype)0, light_prototype);
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, light_prototype, &proto));

    ASSERT_EQ(dmRender::LIGHT_TYPE_AMBIENT, proto.m_Type);
    ASSERT_VEC4(dmVMath::Vector4(0.1f, 0.2f, 0.3f, 1.0f), proto.m_Color);
    ASSERT_NEAR(5.0f, proto.m_Intensity, EPSILON);

    dmResource::Release(m_Factory, (void*)res);

    /////////////////////////////////
    // Test spot light
    /////////////////////////////////
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/light/valid_spot_light.spot_light.lightc", (void**)&res));
    ASSERT_NE((void*)0, res);

    light_prototype = dmGameSystem::GetLightPrototype(res);
    ASSERT_NE((dmRender::HLightPrototype)0, light_prototype);
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, light_prototype, &proto));

    ASSERT_EQ(dmRender::LIGHT_TYPE_SPOT, proto.m_Type);
    ASSERT_VEC4(dmVMath::Vector4(0.2f, 0.8f, 0.1f, 1.0f), proto.m_Color);
    ASSERT_NEAR(4.0f, proto.m_Intensity, EPSILON);
    ASSERT_NEAR(20.0f, proto.m_Range, EPSILON);
    ASSERT_NEAR(dmMath::DegToRad(15.0f), proto.m_InnerConeAngle, EPSILON);
    ASSERT_NEAR(dmMath::DegToRad(30.0f), proto.m_OuterConeAngle, EPSILON);

    dmResource::Release(m_Factory, (void*)res);
}

TEST_F(LightResourceTest, LightComponentUpdatesLightBuffer)
{
    // CompLightLateUpdate calls dmRender::SetLightInstance, which commits into m_LightBufferScratch
    // (same data ApplyMaterialProgramLightBuffers uploads to the GPU light uniform buffer).
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);
    ASSERT_GE(dmRender::TestGetLightState(render_ctx).m_MaxLightCount, 3u);

    const Quat rot_id(0.0f, 0.0f, 0.0f, 1.0f);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const Point3 pos_point(4.0f, 5.0f, 6.0f);
    const Point3 pos_dir(10.0f, 11.0f, 12.0f);
    const Point3 pos_spot(-1.0f, 2.0f, -3.0f);

    dmGameObject::HInstance go_ambient = Spawn(m_Factory, m_Collection, "/light/valid_ambient_light.goc", dmHashString64("/light_ambient"), 0, Point3(0.0f, 0.0f, 0.0f), rot_id, Vector3(1, 1, 1));
    dmGameObject::HInstance go_point = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64("/light_point"), 0, pos_point, rot_id, Vector3(1, 1, 1));
    dmGameObject::HInstance go_dir = Spawn(m_Factory, m_Collection, "/light/valid_directional_light.goc", dmHashString64("/light_dir"), 0, pos_dir, rot_id, Vector3(1, 1, 1));
    dmGameObject::HInstance go_spot = Spawn(m_Factory, m_Collection, "/light/valid_spot_light.goc", dmHashString64("/light_spot"), 0, pos_spot, rot_id, Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go_ambient);
    ASSERT_NE((dmGameObject::HInstance)0, go_point);
    ASSERT_NE((dmGameObject::HInstance)0, go_dir);
    ASSERT_NE((dmGameObject::HInstance)0, go_spot);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(4u, dmRender::TestGetLightState(render_ctx).m_ScratchCount);

    // Ambient lights now retain the same per-instance source data as the other
    // types, but are folded into light_info.xyz instead of the uploaded lights[].
    const dmRender::TestLight& L_ambient = dmRender::TestGetLightScratch(render_ctx, 0);
    ASSERT_VEC4(dmVMath::Vector4(0.1f, 0.2f, 0.3f, 1.0f), L_ambient.m_Color);
    ASSERT_VEC4(dmVMath::Vector4((float) dmRender::LIGHT_TYPE_AMBIENT, 5.0f, 0.0f, 0.0f), L_ambient.m_Params);

    // Creation order matches CompLightWorld component order and light buffer indices 0..3.
    const dmRender::TestLight& L_point = dmRender::TestGetLightScratch(render_ctx, 1);
    ASSERT_VEC3(pos_point, L_point.m_Position);
    ASSERT_VEC4(dmVMath::Vector4(1.0f, 0.5f, 0.25f, 1.0f), L_point.m_Color);
    ASSERT_VEC4(dmVMath::Vector4(0.0f, 0.0f, 0.0f, 10.0f), L_point.m_DirectionRange);
    ASSERT_VEC4(dmVMath::Vector4((float) dmRender::LIGHT_TYPE_POINT, 2.0f, 0.0f, 0.0f), L_point.m_Params);

    const dmRender::TestLight& L_dir = dmRender::TestGetLightScratch(render_ctx, 2);
    ASSERT_VEC3(pos_dir, L_dir.m_Position);
    ASSERT_VEC4(dmVMath::Vector4(1.0f, 0.0f, 0.0f, 1.0f), L_dir.m_Color);
    ASSERT_VEC4(dmVMath::Vector4(0.0f, 0.0f, -1.0f, 0.0f), L_dir.m_DirectionRange);
    ASSERT_VEC4(dmVMath::Vector4((float) dmRender::LIGHT_TYPE_DIRECTIONAL, 3.0f, 0.0f, 0.0f), L_dir.m_Params);

    const dmRender::TestLight& L_spot = dmRender::TestGetLightScratch(render_ctx, 3);
    ASSERT_VEC3(pos_spot, L_spot.m_Position);
    ASSERT_VEC4(dmVMath::Vector4(0.2f, 0.8f, 0.1f, 1.0f), L_spot.m_Color);
    ASSERT_VEC4(dmVMath::Vector4(0.0f, 0.0f, -1.0f, 20.0f), L_spot.m_DirectionRange);
    ASSERT_VEC4(dmVMath::Vector4((float) dmRender::LIGHT_TYPE_SPOT, 4.0f, dmMath::DegToRad(15.0f), dmMath::DegToRad(30.0f)), L_spot.m_Params);

    const Point3 pos_point_moved(7.0f, 8.0f, 9.0f);
    dmGameObject::SetPosition(go_point, pos_point_moved);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_VEC3(pos_point_moved, dmRender::TestGetLightScratch(render_ctx, 1).m_Position);
    ASSERT_VEC3(pos_dir, dmRender::TestGetLightScratch(render_ctx, 2).m_Position);
    ASSERT_VEC3(pos_spot, dmRender::TestGetLightScratch(render_ctx, 3).m_Position);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LightResourceTest, AmbientLightsAreCompactedIntoLightInfo)
{
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);
    ASSERT_GT(dmRender::TestGetLightState(render_ctx).m_MaxLightCount, 0u);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const uint32_t ambient_count = dmRender::TestGetLightState(render_ctx).m_MaxLightCount;
    for (uint32_t i = 0; i < ambient_count; ++i)
    {
        char id_buf[32];
        dmSnPrintf(id_buf, sizeof(id_buf), "/ambient%u", i);
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/light/valid_ambient_light.goc", dmHashString64(id_buf), 0, Point3(0.0f, 0.0f, 0.0f), Quat(0.0f, 0.0f, 0.0f, 1.0f), Vector3(1, 1, 1));
        ASSERT_NE((dmGameObject::HInstance)0, go);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(ambient_count, dmRender::TestGetLightState(render_ctx).m_ScratchCount);

    dmRender::BeginFrame(m_RenderContext, 1.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);

    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/light_buffer.materialc", (void**) &material_res));
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material_res->m_Material);

    ASSERT_EQ(0u, dmRender::TestGetLightState(render_ctx).m_UploadScratchCount);
    ASSERT_VEC3(Vector3(0.5f * ambient_count, 1.0f * ambient_count, 1.5f * ambient_count), dmRender::TestGetLightState(render_ctx).m_AmbientLight);

    dmResource::Release(m_Factory, (void*) material_res);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LightResourceTest, LightComponentUsesWorldTransform)
{
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);
    ASSERT_GE(dmRender::TestGetLightState(render_ctx).m_MaxLightCount, 1u);

    const Quat rot_id(0.0f, 0.0f, 0.0f, 1.0f);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const Point3 parent_pos(100.0f, 10.0f, -5.0f);
    const Point3 local_light_pos(4.0f, 5.0f, 6.0f);

    dmGameObject::HInstance parent = Spawn(m_Factory, m_Collection, "/light/valid_ambient_light.goc", dmHashString64("/light_parent"), 0, parent_pos, rot_id, Vector3(1, 1, 1));
    dmGameObject::HInstance child_light = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64("/light_parent/light_child"), 0, local_light_pos, rot_id, Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, parent);
    ASSERT_NE((dmGameObject::HInstance)0, child_light);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child_light, parent));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(2u, dmRender::TestGetLightState(render_ctx).m_ScratchCount);
    ASSERT_VEC3(dmGameObject::GetWorldPosition(child_light), dmRender::TestGetLightScratch(render_ctx, 1).m_Position);
    ASSERT_NEAR(10.0f, dmRender::TestGetLightScratch(render_ctx, 1).m_DirectionRange.getW(), EPSILON);

    dmGameObject::SetScale(parent, Vector3(2.0f, 3.0f, 4.0f));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_VEC3(dmGameObject::GetWorldPosition(child_light), dmRender::TestGetLightScratch(render_ctx, 1).m_Position);
    ASSERT_NEAR(20.0f, dmRender::TestGetLightScratch(render_ctx, 1).m_DirectionRange.getW(), EPSILON);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LightResourceTest, ReloadLightResourceTest)
{
    const char* valid_light_a = "/light/valid_point.point_light.lightc";
    const char* valid_light_b = "/light/valid_directional_light.directional_light.lightc";
    const char* tmp_path      = "/light/tmp.lightc";

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/light/valid_point_light.goc", dmHashString64("/light_point"), 0, Point3(0,0,0), Quat(0,0,0,1), Vector3(1, 1, 1));

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;
    dmGameObject::Result res = dmGameObject::GetComponent(go, dmHashString64("light"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    dmGameSystem::LightResource* resource = NULL;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, valid_light_a, (void**) &resource));
    ASSERT_NE((void*)0, resource);

    dmRender::HLightPrototype valid_light_prototype_a = dmGameSystem::GetLightPrototype(resource);
    dmRender::LightPrototypeParams valid_light_prototype_data_a;
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, valid_light_prototype_a, &valid_light_prototype_data_a));

    ASSERT_VEC4(dmVMath::Vector4(1.0, 0.5, 0.25, 1.0), valid_light_prototype_data_a.m_Color);
    ASSERT_NEAR(2.0, valid_light_prototype_data_a.m_Intensity, EPSILON);
    ASSERT_NEAR(10.0, valid_light_prototype_data_a.m_Range, EPSILON);

    ASSERT_TRUE(CopyResource(GetContentFolder(), valid_light_a, tmp_path));
    ASSERT_TRUE(CopyResource(GetContentFolder(), valid_light_b, valid_light_a));
    ASSERT_TRUE(CopyResource(GetContentFolder(), tmp_path, valid_light_b));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, valid_light_a, 0));

    // A reload will keep the same prototype handle.
    dmRender::HLightPrototype valid_light_prototype_b = dmGameSystem::GetLightPrototype(resource);
    ASSERT_EQ(valid_light_prototype_a, valid_light_prototype_b);
    dmRender::LightPrototypeParams valid_light_prototype_data_b;
    ASSERT_TRUE(dmRender::TestGetLightPrototypeParams(m_RenderContext, valid_light_prototype_b, &valid_light_prototype_data_b));


    ASSERT_VEC4(dmVMath::Vector4(1.0, 0.0, 0.0, 1.0), valid_light_prototype_data_b.m_Color);
    ASSERT_NEAR(3.0, valid_light_prototype_data_b.m_Intensity, EPSILON);

    dmResource::Release(m_Factory, (void**) resource);

    ASSERT_TRUE(CopyResource(GetContentFolder(), valid_light_a, tmp_path));
    ASSERT_TRUE(CopyResource(GetContentFolder(), valid_light_b, valid_light_a));
    ASSERT_TRUE(CopyResource(GetContentFolder(), tmp_path, valid_light_b));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

bool UpdateAndWaitUntilDone(
    dmGameSystem::ScriptLibContext&    scriptlibcontext,
    dmGameObject::HCollection          collection,
    dmGameObject::UpdateContext*       update_context,
    bool                               ignore_script_update_fail,
    const char*                        tests_done_key,
    uint32_t                           timeout_seconds)
{
    uint64_t timeout = timeout_seconds * 1000000; // microseconds
    uint64_t stop_time = dmTime::GetMonotonicTime() + timeout;
    uint64_t frame_time = dmTime::GetMonotonicTime();
    bool tests_done = false;
    while (!tests_done)
    {
        uint64_t now = dmTime::GetMonotonicTime();
        if (now >= stop_time)
        {
            dmLogError("Test timed out after %f seconds", timeout / 1000000.0f);
            break;
        }

        // calculate dt and pass that via the update context
        float dt = (float)((now - frame_time) / 1000000.0);
        update_context->m_DT = dt;
        frame_time = now;

        JobSystemUpdate(scriptlibcontext.m_JobContext, 0);
        dmGameSystem::UpdateScriptLibs(scriptlibcontext);
        if (!dmGameSystem::GetScriptSysGameSysLastUpdateResult() && !ignore_script_update_fail)
        {
            dmLogError("Test failed on dmGameSystem::GetScriptSysGameSysLastUpdateResult()");
            return false;
        }
        if (!dmGameObject::Update(collection, update_context))
        {
            dmLogError("Test failed on dmGameObject::Update()");
            return false;
        }

        // check if tests are done
        lua_getglobal(scriptlibcontext.m_LuaState, tests_done_key);
        tests_done = lua_toboolean(scriptlibcontext.m_LuaState, -1);
        lua_pop(scriptlibcontext.m_LuaState, 1);

        dmTime::Sleep(30*1000);
    }

    return tests_done;
}

TEST_F(ResourceFolderTest, TestCreateTextureFromScript)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/create_texture.goc", dmHashString64("/create_texture"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 1: create a 128x128 empty texture at "/test.texturec"
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    void* resource = 0x0;
    dmhash_t res_hash = dmHashString64("/test_simple.texturec");
    HResourceDescriptor rd = dmResource::FindByHash(m_Factory, res_hash);
    ASSERT_NE((HResourceDescriptor)0, rd);
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, res_hash));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/test_simple.texturec", &resource));
    ASSERT_TRUE(resource != 0x0);

    // 1 for create 1 for get
    ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, res_hash));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 2: remove resource twice (#model has 1 ref still)
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, res_hash));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 3: fail by using use wrong extension
    //         note that we use a pcall with an inverse assert in create_texture.script
    //         so that we don't need to care about recovering after this point.
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 4: fail by trying to create a resource that already exists
    //         (same as (3) - hence the assert_true)
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 5: fail by trying to release a resource that doesn't exist
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 6: test creating with compressed basis data
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // If the transcode function failed, the texture will be 1x1

    dmGameSystem::TextureResource* texture_res;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/test_compressed.texturec", (void**) &texture_res));
    ASSERT_EQ(32, dmGraphics::GetTextureWidth(m_GraphicsContext,texture_res->m_Texture));
    ASSERT_EQ(32, dmGraphics::GetTextureHeight(m_GraphicsContext,texture_res->m_Texture));

    // Release the dmResource::Get call above
    dmResource::Release(m_Factory, texture_res);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 7: fail by using an empty buffer
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // res_texture will make an empty texture here if the test "worked", i.e coulnd't create a valid transcoded texture
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/test_compressed_fail.texturec", (void**) &texture_res));
    ASSERT_EQ(1, dmGraphics::GetTextureWidth(m_GraphicsContext, texture_res->m_Texture));
    ASSERT_EQ(1, dmGraphics::GetTextureHeight(m_GraphicsContext, texture_res->m_Texture));

    // Release the dmResource::Get call again
    dmResource::Release(m_Factory, texture_res);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 8: test getting texture info
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 9: create 0x0 texture
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 10: create 3d texture
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 11: create 2d array texture
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 12: create texture async
    ///////////////////////////////////////////////////////////////////////////////////////////
    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetAsyncTextureLoad(null_context, true);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Wait until all async operations are done
    ASSERT_TRUE(UpdateAndWaitUntilDone(scriptlibcontext, m_Collection, &m_UpdateContext, false, "async_test_done"));
    ASSERT_TRUE(UpdateAndWaitUntilDone(scriptlibcontext, m_Collection, &m_UpdateContext, false, "async_basis_test_done"));

    // cleanup
    DeleteInstance(m_Collection, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, res_hash));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

// Verify that resource.create_texture_async() keeps its callback and upload buffer alive after
// the coroutine that created the request has finished and has been garbage collected.
TEST_F(ResourceFolderTest, TestCreateTextureAsyncFromCoroutine)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetAsyncTextureLoad(null_context, true);

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/create_texture_async_from_coroutine.goc", dmHashString64("/create_texture_async_from_coroutine"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(scriptlibcontext, m_Collection, &m_UpdateContext, false, "tests_done"));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(ResourceFolderTest, TestCreateSoundDataFromScript)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    lua_pushlstring(L, (const char*)LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE);
    lua_setglobal(L, "sound_ogg");

    lua_pushlstring(L, (const char*)BOOSTER_ON_SFX_WAV, BOOSTER_ON_SFX_WAV_SIZE);
    lua_setglobal(L, "sound_wav");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/create_sound_data.goc", dmHashString64("/create_sound_data"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    int count = 0;
    bool tests_done = false;
    while (!tests_done && count++ < 100)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L,1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

struct BufferResourceSizeInfo
{
    dmhash_t m_PathHash;
    uint32_t m_Size;
    uint32_t m_Count;
};

static bool RecordBufferResourceSize(const dmResource::IteratorResource& resource, void* context)
{
    BufferResourceSizeInfo* info = (BufferResourceSizeInfo*)context;
    if (resource.m_Id == info->m_PathHash)
    {
        info->m_Size = resource.m_Size;
        ++info->m_Count;
    }
    return true;
}

static void AssertBufferResourceSize(dmResource::HFactory factory, dmhash_t path_hash, uint32_t payload_size)
{
    HResourceDescriptor descriptor;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetDescriptorByHash(factory, path_hash, &descriptor));
    uint32_t expected_size = sizeof(dmGameSystem::BufferResource) + payload_size;
    EXPECT_EQ(expected_size, ResourceDescriptorGetResourceSize(descriptor));

    BufferResourceSizeInfo info = { path_hash, 0, 0 };
    dmResource::IterateResources(factory, RecordBufferResourceSize, &info);
    ASSERT_EQ(1u, info.m_Count);
    EXPECT_EQ(expected_size, info.m_Size);
}

static int LuaAssertBufferResourceSize(lua_State* L)
{
    dmResource::HFactory factory = (dmResource::HFactory)lua_touserdata(L, lua_upvalueindex(1));
    dmhash_t path_hash = dmScript::CheckHashOrString(L, 1);
    uint32_t payload_size = luaL_checkint(L, 2);
    AssertBufferResourceSize(factory, path_hash, payload_size);
    return 0;
}

// Buffer creation and updates must report the installed payload while retaining Lua ownership behavior.
TEST_F(ResourceFolderTest, TestResourceScriptBuffer)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    lua_State* L = scriptlibcontext.m_LuaState;
    lua_pushlightuserdata(L, m_Factory);
    lua_pushcclosure(L, LuaAssertBufferResourceSize, 1);
    lua_setglobal(L, "assert_buffer_resource_size");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/script_buffer.goc", dmHashString64("/script_buffer"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Finalize temporary streams before collecting the buffer userdata they retain.
    ASSERT_TRUE(RunString(L, "collectgarbage('collect'); collectgarbage('collect')"));
    const char* released_paths[] = { "/size_buffer.bufferc", "/size_clone.bufferc" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(released_paths); ++i)
    {
        BufferResourceSizeInfo info = { dmHashString64(released_paths[i]), 0, 0 };
        dmResource::IterateResources(m_Factory, RecordBufferResourceSize, &info);
        EXPECT_EQ(0u, info.m_Count);
    }

    lua_pushnil(L);
    lua_setglobal(L, "assert_buffer_resource_size");

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(ResourceFolderTest, TestResourceScriptRenderTarget)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/script_render_target.goc", dmHashString64("/script_render_target"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(ResourceFolderTest, TestResourceScriptAtlas)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/script_atlas.goc", dmHashString64("/script_atlas"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(ResourceFolderTest, TestSetTextureFromScript)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/resource/set_texture.goc", dmHashString64("/set_texture"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmGameSystem::TextureSetResource* texture_set_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/resource/tile_valid.t.texturesetc", (void**) &texture_set_res));

    dmGraphics::HTexture backing_texture = texture_set_res->m_Texture->m_Texture;
    ASSERT_EQ(dmGraphics::GetTextureWidth(m_GraphicsContext, backing_texture), 128);
    ASSERT_EQ(dmGraphics::GetTextureHeight(m_GraphicsContext, backing_texture), 64);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 1: Update a sub-region of the texture
    //      -> set_texture.script::test_success_simple
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 2: Update the entire texture, should be 256x256 after the call
    //      -> set_texture.script::test_success_resize
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_EQ(dmGraphics::GetTextureWidth(m_GraphicsContext, backing_texture), 256);
    ASSERT_EQ(dmGraphics::GetTextureHeight(m_GraphicsContext, backing_texture), 256);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 3: Try doing a region update, but outside the texture boundaries, which should fail
    //      -> set_texture.script::test_fail_out_of_bounds
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_FALSE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 4: Try updating the texture with a mipmap that's outside of the allowed range
    //      -> set_texture.script::test_fail_wrong_mipmap
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_FALSE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 5: Set texture with compressed / transcoded data
    //      -> set_texture.script::test_success_compressed
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_EQ(dmGraphics::GetTextureWidth(m_GraphicsContext, backing_texture), 32);
    ASSERT_EQ(dmGraphics::GetTextureHeight(m_GraphicsContext, backing_texture), 32);

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Test 6: Set texture with mipmaps
    //      -> set_texture.script::test_success_mipmap
    ///////////////////////////////////////////////////////////////////////////////////////////
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Test 7: Create and resize R32UI and RGBA32UI textures from Lua.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // cleanup
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmResource::Release(m_Factory, texture_set_res);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(ResourceFailTest, Test)
{
    const ResourceFailParams& p = GetParam();
    const char* tmp_name = "tmp";

    void* resource;
    ASSERT_NE(dmResource::RESULT_OK, dmResource::Get(m_Factory, p.m_InvalidResource, &resource));

    bool exists = CopyResource(GetContentFolder(), p.m_InvalidResource, tmp_name);
    ASSERT_TRUE(CopyResource(GetContentFolder(), p.m_ValidResource, p.m_InvalidResource));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, p.m_InvalidResource, &resource));

    if (exists)
        ASSERT_TRUE(CopyResource(GetContentFolder(), tmp_name, p.m_InvalidResource));
    else
        ASSERT_TRUE(UnlinkResource(GetContentFolder(), p.m_InvalidResource));
    ASSERT_NE(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, p.m_InvalidResource, 0));

    dmResource::Release(m_Factory, resource);

    UnlinkResource(GetContentFolder(), tmp_name);
}

TEST_P(ComponentTest, Test)
{
    const char* go_name = GetParam();
    dmGameObjectDDF::PrototypeDesc* go_ddf;
    char path[128];
    dmTestUtil::MakeHostPathf(path, sizeof(path), "build/src/gamesys/test/%s/%s", GetContentFolder(), go_name);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(path, dmGameObjectDDF::PrototypeDesc::m_DDFDescriptor, (void**)&go_ddf));
    ASSERT_LT(0u, go_ddf->m_Components.m_Count);
    const char* component_name = go_ddf->m_Components[0].m_Component;

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_name);
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction input_action;
    input_action.m_ActionId = dmHashString64("test_action");
    input_action.m_Value = 1.0f;
    input_action.m_Pressed = 1;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, component_name, 0));

    for (size_t i = 0; i < sizeof(update_after_reload)/sizeof(update_after_reload[0]); ++i)
    {
        if(strcmp(update_after_reload[i], component_name) == 0)
        {
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            break;
        }
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmDDF::FreeMessage(go_ddf);
}

TEST_P(ComponentTest, TestReloadFail)
{
    const char* go_name = GetParam();
    dmGameObjectDDF::PrototypeDesc* go_ddf;
    char path[128];
    dmTestUtil::MakeHostPathf(path, sizeof(path), "build/src/gamesys/test/%s/%s", GetContentFolder(), go_name);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(path, dmGameObjectDDF::PrototypeDesc::m_DDFDescriptor, (void**)&go_ddf));
    ASSERT_LT(0u, go_ddf->m_Components.m_Count);
    const char* component_name = go_ddf->m_Components[0].m_Component;
    const char* temp_name = "tmp";

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_name);
    ASSERT_NE(0, go);

    ASSERT_TRUE(CopyResource(GetContentFolder(), component_name, temp_name));
    ASSERT_TRUE(UnlinkResource(GetContentFolder(), component_name));

    ASSERT_NE(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, component_name, 0));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction input_action;
    input_action.m_ActionId = dmHashString64("test_action");
    input_action.m_Value = 1.0f;
    input_action.m_Pressed = 1;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_TRUE(CopyResource(GetContentFolder(), temp_name, component_name));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmDDF::FreeMessage(go_ddf);
}

TEST_F(CameraComponentTest, CameraTest)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/camera/camera_info.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Test that tries to reload shaders with errors in them.
TEST_F(MaterialComponentTest, ReloadInvalidMaterial)
{
    const char path_material[] = "/material/valid.materialc";
    void* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_material, &resource));

    char path[1024];
    dmTestUtil::MakeHostPathf(path, sizeof(path), "build/src/gamesys/test/%s%s", GetContentFolder(), path_material);

    dmRenderDDF::MaterialDesc* ddf = 0;
    dmDDF::Result res = dmDDF::LoadMessageFromFile(path, dmRenderDDF::MaterialDesc::m_DDFDescriptor, (void**) &ddf);
    ASSERT_EQ(dmDDF::RESULT_OK, res);

    const char* program = ddf->m_Program;

    // Modify resource with simulated syntax error
    dmGraphics::SetForceVertexReloadFail(true);

    // Reload, validate fail
    ASSERT_NE(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, program, 0));

    // Modify resource with correction
    dmGraphics::SetForceVertexReloadFail(false);

    // Reload, validate success
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, program, 0));

    // Same as above but for fragment shader
    dmGraphics::SetForceFragmentReloadFail(true);
    ASSERT_NE(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, program, 0));
    dmGraphics::SetForceFragmentReloadFail(false);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, program, 0));

    dmDDF::FreeMessage(ddf);
    dmResource::Release(m_Factory, resource);
}

TEST_P(InvalidVertexSpaceTest, InvalidVertexSpace)
{
    const char* resource_name = GetParam();
    void* resource;
    ASSERT_NE(dmResource::RESULT_OK, dmResource::Get(m_Factory, resource_name, &resource));
}

// A zero proxy limit must avoid null memory operations and preserve the world callback lifecycle.
TEST(CollectionProxy, ZeroCapacityWorld)
{
    const uint32_t limits[][2] = { { 0, 8 }, { 8, 0 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(limits); ++i)
    {
        dmGameSystem::CollectionProxyContext context = {};
        context.m_MaxCollectionProxyCount = limits[i][0];

        void* world = 0;
        dmGameObject::ComponentNewWorldParams new_params = {};
        new_params.m_Context = &context;
        new_params.m_MaxComponentInstances = limits[i][1];
        new_params.m_World = &world;
        ASSERT_EQ(dmGameObject::CREATE_RESULT_OK, dmGameSystem::CompCollectionProxyNewWorld(new_params));
        ASSERT_NE((void*)0, world);

        dmGameObject::ComponentsUpdateParams update_params = {};
        dmGameObject::ComponentsUpdateResult update_result = {};
        update_params.m_Context = &context;
        update_params.m_World = world;
        ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameSystem::CompCollectionProxyUpdate(update_params, update_result));

        dmGameObject::ComponentsRenderParams render_params = {};
        render_params.m_World = world;
        ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameSystem::CompCollectionProxyRender(render_params));

        dmGameObject::ComponentsPostUpdateParams post_update_params = {};
        post_update_params.m_World = world;
        ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameSystem::CompCollectionProxyPostUpdate(post_update_params));

        dmGameObject::ComponentDeleteWorldParams delete_params = {};
        delete_params.m_Context = &context;
        delete_params.m_World = world;
        ASSERT_EQ(dmGameObject::CREATE_RESULT_OK, dmGameSystem::CompCollectionProxyDeleteWorld(delete_params));
    }
}

// Test for input consuming in collection proxy
TEST_F(CollectionProxyComponentTest, ConsumeInputInCollectionProxy)
{
    /* Setup:
    ** go_consume_no
    ** - [script] input_consume_sink.script
    ** go_consume_yes
    ** - collection_proxy
    ** -- go_consume_yes_proxy
    ** ---- [script] input_consume.script
    */

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    #define ASSERT_INPUT_OBJECT_EQUALS(hash) \
    { \
        lua_getglobal(L, "last_input_object"); \
        dmhash_t go_hash = dmScript::CheckHash(L, -1); \
        lua_pop(L,1); \
        ASSERT_EQ(hash,go_hash); \
    }

    const char* path_consume_yes = "/collection_proxy/input_consume_yes.goc";
    const char* path_consume_no  = "/collection_proxy/input_consume_no.goc";

    dmhash_t hash_go_consume_yes   = dmHashString64("/go_consume_yes");
    dmhash_t hash_go_consume_no    = dmHashString64("/go_consume_no");
    dmhash_t hash_go_consume_proxy = dmHashString64("/go_consume_proxy");

    dmGameObject::HInstance go_consume_yes = Spawn(m_Factory, m_Collection, path_consume_yes, hash_go_consume_yes, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_consume_yes);

    dmGameObject::HInstance go_consume_no = Spawn(m_Factory, m_Collection, path_consume_no, hash_go_consume_no, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_consume_no);

    // Iteration 1: Let script send the "enable" message
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Iteration 2: Handle proxy enable and input acquire messages from input_consume_sink.script
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Test 1: input consume in proxy with 1 input action
    dmGameObject::InputAction test_input_action;
    test_input_action.m_ActionId = dmHashString64("test_action_consume");
    test_input_action.m_Pressed  = 1;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &test_input_action, 1));
    ASSERT_EQ(1,test_input_action.m_Consumed);
    ASSERT_INPUT_OBJECT_EQUALS(hash_go_consume_proxy)

    // Test 2: no consuming in proxy collection
    dmGameObject::InputAction test_input_action_consume_no;
    test_input_action_consume_no.m_ActionId = dmHashString64("test_action_consume");
    test_input_action_consume_no.m_Pressed  = 0;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &test_input_action_consume_no, 1));
    ASSERT_EQ(0,test_input_action_consume_no.m_Consumed);
    ASSERT_INPUT_OBJECT_EQUALS(hash_go_consume_no)

    // Test 3: dispatch input queue with more than one input actions that are consumed
    dmGameObject::InputAction test_input_action_queue[2];
    test_input_action_queue[0].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue[0].m_Pressed  = 1;
    test_input_action_queue[1].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue[1].m_Pressed  = 1;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, test_input_action_queue, 2));
    ASSERT_EQ(1,test_input_action_queue[0].m_Consumed);
    ASSERT_EQ(1,test_input_action_queue[1].m_Consumed);
    ASSERT_INPUT_OBJECT_EQUALS(hash_go_consume_proxy)

    // Test 4: dispatch input queue with more than one input actions where one action is consumed and one isn't
    dmGameObject::InputAction test_input_action_queue_2[2];
    test_input_action_queue_2[0].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue_2[0].m_Pressed  = 1;
    test_input_action_queue_2[1].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue_2[1].m_Pressed  = 0;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, test_input_action_queue_2, 2));
    ASSERT_EQ(1,test_input_action_queue_2[0].m_Consumed);
    ASSERT_EQ(0,test_input_action_queue_2[1].m_Consumed);
    ASSERT_INPUT_OBJECT_EQUALS(hash_go_consume_no)

    // Test 5: Same as above, but with the action consume order swapped
    dmGameObject::InputAction test_input_action_queue_3[2];
    test_input_action_queue_3[0].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue_3[0].m_Pressed  = 0;
    test_input_action_queue_3[1].m_ActionId = dmHashString64("test_action_consume");
    test_input_action_queue_3[1].m_Pressed  = 1;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, test_input_action_queue_3, 2));
    ASSERT_EQ(0,test_input_action_queue_3[0].m_Consumed);
    ASSERT_EQ(1,test_input_action_queue_3[1].m_Consumed);
    ASSERT_INPUT_OBJECT_EQUALS(hash_go_consume_proxy)

    #undef ASSERT_INPUT_OBJECT_EQUALS
}

TEST_F(CollectionProxyComponentTest, CollectionProxySetCollectionLoadInitialize)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    const char* go_path = "/collection_proxy/set_collection_single_root.goc";
    dmhash_t go_hash = dmHashString64("/go");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    for (;;)
    {
        lua_getglobal(L, "cp_single_target_initialized");
        bool ready = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (ready)
            break;

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    lua_getglobal(L, "cp_single_root_set_ok");
    ASSERT_TRUE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    lua_getglobal(L, "cp_single_root_proxy_loaded");
    ASSERT_TRUE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    lua_getglobal(L, "cp_single_target_update_count");
    ASSERT_GE((int)lua_tointeger(L, -1), 1);
    lua_pop(L, 1);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    lua_getglobal(L, "cp_single_root_finalized");
    ASSERT_TRUE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    lua_getglobal(L, "cp_single_target_finalized");
    ASSERT_TRUE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
}

TEST_F(CollectionProxyComponentTest, AmbientLightAccumulatesAcrossCollectionProxy)
{
    dmRender::HRenderContext render_ctx = (dmRender::HRenderContext) m_RenderContext;
    ASSERT_NE((void*)0, render_ctx);

    dmGameSystem::MaterialResource* material_res = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/material/light_buffer.materialc", (void**) &material_res));
    ASSERT_NE((void*)0, material_res);

    dmGameObject::HInstance proxy_go = Spawn(m_Factory, m_Collection, "/collection_proxy/ambient_light_root.goc", dmHashString64("/proxy"), 0,
                                              Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, proxy_go);

    CollectionProxyComponentRef proxy = GetCollectionProxyComponentRef(proxy_go, dmHashString64("collectionproxy"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyLoad(proxy.m_World, proxy.m_Component, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyInitialize(proxy.m_World, proxy.m_Component));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyEnable(proxy.m_World, proxy.m_Component));

    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    dmRender::BeginFrame(m_RenderContext, 1.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material_res->m_Material);

    // The enabled proxy renders its child collection, which submits the ambient
    // and point instances before the light buffer snapshot is compacted.
    ASSERT_VEC3(Vector3(0.5f, 1.0f, 1.5f), dmRender::TestGetLightState(render_ctx).m_AmbientLight);
    ASSERT_EQ(1u, dmRender::TestGetLightState(render_ctx).m_UploadScratchCount);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyDisable(proxy.m_World, proxy.m_Component));
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    dmRender::BeginFrame(m_RenderContext, 2.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material_res->m_Material);

    // The light instance still owns its latest data, but the disabled child is
    // not rendered and therefore does not submit the instance for this frame.
    ASSERT_VEC3(Vector3(0.0f, 0.0f, 0.0f), dmRender::TestGetLightState(render_ctx).m_AmbientLight);
    ASSERT_EQ(0u, dmRender::TestGetLightState(render_ctx).m_UploadScratchCount);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompCollectionProxyEnable(proxy.m_World, proxy.m_Component));
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    dmRender::BeginFrame(m_RenderContext, 3.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material_res->m_Material);

    ASSERT_VEC3(Vector3(0.5f, 1.0f, 1.5f), dmRender::TestGetLightState(render_ctx).m_AmbientLight);
    ASSERT_EQ(1u, dmRender::TestGetLightState(render_ctx).m_UploadScratchCount);

    dmGameObject::Delete(m_Collection, proxy_go, true);
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    dmRender::BeginFrame(m_RenderContext, 4.0f, m_UpdateContext.m_DT);
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::ApplyMaterialProgramLightBuffers(m_RenderContext, material_res->m_Material);

    ASSERT_VEC3(Vector3(0.0f, 0.0f, 0.0f), dmRender::TestGetLightState(render_ctx).m_AmbientLight);
    ASSERT_EQ(0u, dmRender::TestGetLightState(render_ctx).m_UploadScratchCount);

    dmResource::Release(m_Factory, (void*) material_res);
}

TEST_F(CollectionProxyComponentTest, ReleaseDynamicResourceFromAnotherCollection)
{
    // The proxy collection creates the resource, while this parent collection
    // releases it. Unloading the proxy must not leave stale resource bookkeeping.
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/collection_proxy/release_dynamic_resource_root.goc", dmHashString64("/go"), 0,
                                       Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool proxy_unloaded = false;
    for (uint32_t i = 0; i < 64 && !proxy_unloaded; ++i)
    {
        UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

        lua_getglobal(L, "issue_13002_proxy_unloaded");
        proxy_unloaded = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }

    ASSERT_TRUE(proxy_unloaded);
}

// Wait for the load callbacks and legacy message without assuming worker progress per update.
TEST_F(CollectionProxyComponentTest, CollectionProxyScriptLoadApi)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    const char* go_path = "/collection_proxy/script_load_api.goc";
    dmhash_t go_hash = dmHashString64("/go");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool callback1_ready = false;
    bool callback2_error = false;
    bool legacy_posted = false;
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!(callback1_ready && callback2_error && legacy_posted) && dmTime::GetMonotonicTime() < deadline)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);

        lua_getglobal(L, "cp_script_load1_ready");
        callback1_ready = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        
        lua_getglobal(L, "cp_script_load2_error");
        callback2_error = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);

        lua_getglobal(L, "cp_script_load_legacy_posted");
        legacy_posted = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }

    ASSERT_TRUE(callback1_ready);
    ASSERT_TRUE(callback2_error);

    ASSERT_TRUE(legacy_posted);

    lua_getglobal(L, "cp_script_load1_error");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);

    lua_getglobal(L, "cp_script_load1_loading_count");
    ASSERT_GE((int)lua_tointeger(L, -1), 1);
    lua_pop(L, 1);

    lua_getglobal(L, "cp_script_load1_last_progress");
    ASSERT_NEAR(1.0f, (float)lua_tonumber(L, -1), 0.01f);
    lua_pop(L, 1);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);
}

// Uses script_load_cancel_requester.script
TEST_F(CollectionProxyComponentTest, CollectionProxyScriptLoadDeleteProxyWhileLoading)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameObject::HInstance proxy_go = Spawn(m_Factory, m_Collection, "/collection_proxy/script_load_cancel_proxy.goc", dmHashString64("/proxy"));
    ASSERT_NE(0, proxy_go);

    dmGameObject::HInstance requester_go = Spawn(m_Factory, m_Collection, "/collection_proxy/script_load_cancel_requester.goc", dmHashString64("/requester"));
    ASSERT_NE(0, requester_go);

    // Let the requester script start collectionproxy.load() against the proxy object.
    // The requester must stay alive after the proxy is deleted, otherwise script instance
    // cleanup would hide a leaked callback reference owned by the requester.
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    // assert that the init function of script_load_cancel_requester.script
    // has run successfully
    lua_getglobal(L, "cp_script_load_cancel_started");
    ASSERT_TRUE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    // assert that the proxy started loading
    lua_getglobal(L, "cp_script_load_cancel_loading");
    ASSERT_TRUE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    dmGameObject::Delete(m_Collection, proxy_go, true);
    // Flush the delete before another update can complete the preloader normally.
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    for (uint32_t i = 0; i < 4; ++i)
    {
        UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);
    }

    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);

    // The script stores a weak reference to the callback. If the engine still
    // holds m_AsyncLoadAndInitCallbackRef, the callback value remain reachable
    // after GC.
    lua_getglobal(L, "cp_script_load_cancel_refs");
    ASSERT_TRUE(lua_istable(L, -1));
    lua_getfield(L, -1, "callback");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);

    // assert that the proxy did not finish loading
    lua_getglobal(L, "cp_script_load_cancel_ready");
    ASSERT_FALSE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    // assert that no error occurred
    lua_getglobal(L, "cp_script_load_cancel_error");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);

    dmGameObject::Delete(m_Collection, requester_go, true);
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);
}

TEST_F(CollectionProxyComponentTest, CollectionProxySetCollectionRecursiveLoadInitialize)
{
    const char* go_path = "/collection_proxy/set_collection_cpp_cycle_proxy.goc";
    dmhash_t go_hash = dmHashString64("/go");
    dmhash_t proxy_component_hash = dmHashString64("collectionproxy");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmLogInfo("collectionproxy cpp cycle root spawned");
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    CollectionProxyComponentRef root_proxy = GetCollectionProxyComponentRef(go, proxy_component_hash);
    dmLogInfo("collectionproxy cpp cycle root set_collection /collection_proxy/set_collection_cpp_cycle_level1.collectionc");
    ConfigureCollectionProxy(root_proxy, "/collection_proxy/set_collection_cpp_cycle_level1.collectionc");
    UpdateAndPostUpdateCollection(m_Collection, &m_UpdateContext, m_Register);

    dmGameObject::HCollection level1_collection = GetCollectionByName(m_Register, "set_collection_cpp_cycle_level1");
    dmLogInfo("collectionproxy cpp cycle level1 loaded and initialized");
    dmGameObject::HInstance level1_go = dmGameObject::GetInstanceFromIdentifier(level1_collection, dmHashString64("/go"));
    ASSERT_NE(0, level1_go);
    CollectionProxyComponentRef level1_proxy = GetCollectionProxyComponentRef(level1_go, proxy_component_hash);
    dmLogInfo("collectionproxy cpp cycle level1 set_collection /collection_proxy/set_collection_cpp_cycle_level2.collectionc");
    ConfigureCollectionProxy(level1_proxy, "/collection_proxy/set_collection_cpp_cycle_level2.collectionc");
    UpdateAndPostUpdateCollection(level1_collection, &m_UpdateContext, m_Register);

    dmGameObject::HCollection level2_collection = GetCollectionByName(m_Register, "set_collection_cpp_cycle_level2");
    dmLogInfo("collectionproxy cpp cycle level2 loaded and initialized");
    dmGameObject::HInstance level2_go = dmGameObject::GetInstanceFromIdentifier(level2_collection, dmHashString64("/go"));
    ASSERT_NE(0, level2_go);
    CollectionProxyComponentRef level2_proxy = GetCollectionProxyComponentRef(level2_go, proxy_component_hash);
    dmLogInfo("collectionproxy cpp cycle level2 set_collection /collection_proxy/set_collection_cpp_cycle_level3.collectionc");
    ConfigureCollectionProxy(level2_proxy, "/collection_proxy/set_collection_cpp_cycle_level3.collectionc");
    UpdateAndPostUpdateCollection(level2_collection, &m_UpdateContext, m_Register);

    dmGameObject::HCollection level3_collection = GetCollectionByName(m_Register, "set_collection_cpp_cycle_level3");
    dmLogInfo("collectionproxy cpp cycle level3 loaded and initialized");
    dmGameObject::HInstance level3_go = dmGameObject::GetInstanceFromIdentifier(level3_collection, dmHashString64("/go"));
    ASSERT_NE(0, level3_go);
    CollectionProxyComponentRef level3_proxy = GetCollectionProxyComponentRef(level3_go, proxy_component_hash);

    // Establish the back-edge in C++ without loading it.
    // Loading/enabling this final edge is what drives the recursion scenario.
    dmLogInfo("collectionproxy cpp cycle level3 set_collection /collection_proxy/set_collection_cpp_cycle_level1.collectionc");
    // Try to create a cyclic graph
    ConfigureCollectionProxy(level3_proxy, "/collection_proxy/set_collection_cpp_cycle_level1.collectionc", dmGameObject::RESULT_ALREADY_REGISTERED);

    ASSERT_NE(0, GetCollectionByName(m_Register, "set_collection_cpp_cycle_level1"));
    ASSERT_NE(0, GetCollectionByName(m_Register, "set_collection_cpp_cycle_level2"));
    ASSERT_NE(0, GetCollectionByName(m_Register, "set_collection_cpp_cycle_level3"));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);
}

TEST_P(ComponentFailTest, Test)
{
    const char* go_name = GetParam();

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_name);
    ASSERT_EQ(0, go);
}

void GetResourceProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t* out_val) {
    dmGameObject::PropertyDesc desc;
    dmGameObject::PropertyOptions opt;
    dmGameObject::PropertyResult r = dmGameObject::GetProperty(instance, comp_name, prop_name, opt, desc);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, r);
    dmGameObject::PropertyType type = desc.m_Variant.m_Type;
    ASSERT_TRUE(dmGameObject::PROPERTY_TYPE_HASH == type);
    *out_val = desc.m_Variant.m_Hash;
}

dmGameObject::PropertyResult SetResourceProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t in_val) {
    dmGameObject::PropertyVar prop_var(in_val);
    dmGameObject::PropertyOptions opt;
    return dmGameObject::SetProperty(instance, comp_name, prop_name, opt, prop_var);
}

dmhash_t GetHashProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, const dmGameObject::PropertyOptions* options)
{
    dmGameObject::PropertyDesc desc;
    dmGameObject::PropertyOptions default_options;
    dmGameObject::PropertyResult result = dmGameObject::GetProperty(instance, comp_name, prop_name, options ? *options : default_options, desc);

    EXPECT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);
    if (result != dmGameObject::PROPERTY_RESULT_OK)
        return 0;

    EXPECT_EQ(dmGameObject::PROPERTY_TYPE_HASH, desc.m_Variant.m_Type);
    if (desc.m_Variant.m_Type != dmGameObject::PROPERTY_TYPE_HASH)
        return 0;

    return desc.m_Variant.m_Hash;
}

dmGameObject::PropertyResult SetHashProperty(dmGameObject::HInstance instance, dmhash_t comp_name, dmhash_t prop_name, dmhash_t in_val, const dmGameObject::PropertyOptions* options)
{
    dmGameObject::PropertyVar prop_var(in_val);
    dmGameObject::PropertyOptions default_options;
    return dmGameObject::SetProperty(instance, comp_name, prop_name, options ? *options : default_options, prop_var);
}

void RenderCollection(dmRender::HRenderContext render_context, dmGameObject::HCollection collection)
{
    dmRender::RenderListBegin(render_context);
    dmGameObject::Render(collection);
    dmRender::RenderListEnd(render_context);
    dmRender::DrawRenderList(render_context, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);
    dmRender::ClearRenderObjects(render_context);
}

// Record the requested passes into a single frame, so all of them share the
// same sprite inputs. Tests drive simulation and PostUpdate separately.
void DrawInlineCollection(dmGameSystem::HContext context, dmGameObject::HCollection collection, const dmRender::FrustumOptions* frustum, uint32_t passes,
                          dmRender::SortOrder sort_order)
{
    dmRender::HRenderContext renderer = context->m_Params.m_RenderContext;
    dmGameSystem::HComponentRenderContext components = context->m_ComponentRenderContext;
    ASSERT_TRUE(dmGameSystem::BeginFrame(context));
    dmGameSystem::BeginRender(context, 0, 0, false);
    ASSERT_TRUE(dmGameSystem::Render(context, collection));

    dmRender::HRenderFrameStorage frame = dmGameSystem::GetComponentRenderFrame(components);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(renderer)));
    dmRender::Command draw(dmRender::COMMAND_TYPE_DRAW, 0, 0, (uint64_t)frustum, sort_order);
    dmRender::Command recorded(dmRender::COMMAND_TYPE_DRAW);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderCommand(renderer, frame, draw, &recorded, 0, false, false));
    for (uint32_t i = 0; i < passes; ++i)
    {
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::AppendRenderCommands(frame, &recorded, 1));
    }
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmGameSystem::SubmitComponentRenderFrame(components));
    dmGameSystem::EndComponentRenderFrame(components);
    dmGameSystem::EndRender(context);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmGameSystem::GetComponentRenderResult(components));
}

void* GetSpriteRenderState(dmRender::HRenderContext context)
{
    for (uint32_t i = 0; i < dmRender::TestGetRenderListDispatchCount(context); ++i)
    {
        dmRender::TestRenderListDispatch dispatch = dmRender::TestGetRenderListDispatch(context, i);
        if (dispatch.m_DispatchFn == dmGameSystem::GetSpriteRenderDispatch())
        {
            return dispatch.m_UserData;
        }
    }
    return 0;
}

/* Camera */

const char* valid_camera_resources[] = {"/camera/valid.camerac"};
INSTANTIATE_TEST_CASE_P(Camera, ResourceTest, jc_test_values_in(valid_camera_resources));

ResourceFailParams invalid_camera_resources[] =
{
    {"/camera/valid.camerac", "/camera/missing.camerac"},
};
INSTANTIATE_TEST_CASE_P(Camera, ResourceFailTest, jc_test_values_in(invalid_camera_resources));

const char* valid_camera_gos[] = {"/camera/valid_camera.goc"};
INSTANTIATE_TEST_CASE_P(Camera, ComponentTest, jc_test_values_in(valid_camera_gos));

const char* invalid_camera_gos[] = {"/camera/invalid_camera.goc"};
INSTANTIATE_TEST_CASE_P(Camera, ComponentFailTest, jc_test_values_in(invalid_camera_gos));

/* Collection Proxy */

const char* valid_collection_proxy_resources[] = {"/collection_proxy/valid.collectionproxyc"};
INSTANTIATE_TEST_CASE_P(CollectionProxy, ResourceTest, jc_test_values_in(valid_collection_proxy_resources));

const char* valid_collection_proxy_gos[] = {"/collection_proxy/valid_collection_proxy.goc"};
INSTANTIATE_TEST_CASE_P(CollectionProxy, ComponentTest, jc_test_values_in(valid_collection_proxy_gos));

/* Collision Object */

const char* valid_collision_object_resources[] = {"/collision_object/valid.collisionobjectc",
                                                  "/collision_object/valid_tilegrid.collisionobjectc",
                                                  "/collision_object/embedded_shapes.collisionobjectc"};

INSTANTIATE_TEST_CASE_P(CollisionObject, ResourceTest, jc_test_values_in(valid_collision_object_resources));

ResourceFailParams invalid_collision_object_resources[] =
{
    {"/collision_object/valid.collisionobjectc", "/collision_object/missing.collisionobjectc"},
    {"/collision_object/embedded_shapes.collisionobjectc", "/collision_object/invalid_embedded_shapes.collisionobjectc"},
};
INSTANTIATE_TEST_CASE_P(CollisionObject, ResourceFailTest, jc_test_values_in(invalid_collision_object_resources));

const char* valid_collision_object_gos[] = {"/collision_object/valid_collision_object.goc", "/collision_object/valid_tilegrid.goc"};
INSTANTIATE_TEST_CASE_P(CollisionObject, ComponentTest, jc_test_values_in(valid_collision_object_gos));

const char* invalid_collision_object_gos[] =
{
    "/collision_object/invalid_shape.goc"
};
INSTANTIATE_TEST_CASE_P(CollisionObject, ComponentFailTest, jc_test_values_in(invalid_collision_object_gos));

/* Convex Shape */

const char* valid_cs_resources[] =
{
    "/convex_shape/box.convexshapec",
    //"/convex_shape/capsule.convexshapec", // Temporarily disabling capsule since we are more interested in 2D atm
    "/convex_shape/hull.convexshapec",
    "/convex_shape/sphere.convexshapec",
};
INSTANTIATE_TEST_CASE_P(ConvexShape, ResourceTest, jc_test_values_in(valid_cs_resources));

ResourceFailParams invalid_cs_resources[] =
{
    {"/convex_shape/box.convexshapec", "/convex_shape/invalid_box.convexshapec"},
    //{"/convex_shape/capsule.convexshapec", "/convex_shape/invalid_capsule.convexshapec"},
    {"/convex_shape/hull.convexshapec", "/convex_shape/invalid_hull.convexshapec"},
    {"/convex_shape/sphere.convexshapec", "/convex_shape/invalid_sphere.convexshapec"},
};
INSTANTIATE_TEST_CASE_P(ConvexShape, ResourceFailTest, jc_test_values_in(invalid_cs_resources));

/* Font map */

const char* valid_font_resources[] = {"/font/valid_font.fontc"};
INSTANTIATE_TEST_CASE_P(FontMap, ResourceTest, jc_test_values_in(valid_font_resources));

ResourceFailParams invalid_font_resources[] =
{
    {"/font/valid_font.fontc", "/font/missing.fontc"},
    {"/font/valid_font.fontc", "/font/invalid_material.fontc"},
};
INSTANTIATE_TEST_CASE_P(FontMap, ResourceFailTest, jc_test_values_in(invalid_font_resources));


/* Gui Script */

const char* valid_gs_resources[] = {"/gui/valid.gui_scriptc"};
INSTANTIATE_TEST_CASE_P(GuiScript, ResourceTest, jc_test_values_in(valid_gs_resources));

ResourceFailParams invalid_gs_resources[] =
{
    {"/gui/valid.gui_scriptc", "/gui/missing.gui_scriptc"},
    {"/gui/valid.gui_scriptc", "/gui/missing_module.gui_scriptc"},
};
INSTANTIATE_TEST_CASE_P(GuiScript, ResourceFailTest, jc_test_values_in(invalid_gs_resources));

/* Gui */

const char* valid_gui_resources[] = {"/gui/valid.guic"};
INSTANTIATE_TEST_CASE_P(Gui, ResourceTest, jc_test_values_in(valid_gui_resources));

ResourceFailParams invalid_gui_resources[] =
{
    {"/gui/valid.guic", "/gui/missing.guic"},
    {"/gui/valid.guic", "/gui/invalid_font.guic"},
};
INSTANTIATE_TEST_CASE_P(Gui, ResourceFailTest, jc_test_values_in(invalid_gui_resources));

const char* valid_gui_gos[] = {"/gui/valid_gui.goc"};
INSTANTIATE_TEST_CASE_P(Gui, ComponentTest, jc_test_values_in(valid_gui_gos));

const char* invalid_gui_gos[] =
{
    "/gui/invalid_font.goc"
};
INSTANTIATE_TEST_CASE_P(Gui, ComponentFailTest, jc_test_values_in(invalid_gui_gos));

/* Input Binding */

const char* valid_input_resources[] = {"/input/valid.input_bindingc"};
INSTANTIATE_TEST_CASE_P(InputBinding, ResourceTest, jc_test_values_in(valid_input_resources));

ResourceFailParams invalid_input_resources[] =
{
    {"/input/valid.input_bindingc", "/input/missing.input_bindingc"},
};
INSTANTIATE_TEST_CASE_P(InputBinding, ResourceFailTest, jc_test_values_in(invalid_input_resources));

/* Material */

const char* valid_material_resources[] = {"/material/valid.materialc"};
INSTANTIATE_TEST_CASE_P(Material, ResourceTest, jc_test_values_in(valid_material_resources));

ResourceFailParams invalid_material_resources[] =
{
    {"/material/valid.materialc", "/material/missing.materialc"},
    {"/material/valid.materialc", "/material/missing_name.materialc"},
};
INSTANTIATE_TEST_CASE_P(Material, ResourceFailTest, jc_test_values_in(invalid_material_resources));

/* Buffer */

// A literal BUFC file with uint8[3] and float32 streams, including alignment padding.
static const uint8_t PACKED_BUFFER[] = {
    'B', 'U', 'F', 'C', 1, 0, 2, 0, 1, 0, 0, 0, 8, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0,
    2, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 8, 1, 0, 0,
    1, 2, 3, 0, 0, 0, 128, 63,
};

class PackedBufferTest : public jc_test_base_class
{
protected:
    HResourceDescriptor m_Descriptor;

    void SetUp()
    {
        dmBuffer::NewContext();
        m_Descriptor = dmResource::TestNewDescriptor();
    }

    void TearDown()
    {
        if (ResourceDescriptorGetResource(m_Descriptor))
        {
            dmResource::ResourceDestroyParams params = {};
            params.m_Resource = m_Descriptor;
            dmGameSystem::ResBufferDestroy(&params);
        }
        dmResource::TestDeleteDescriptor(m_Descriptor);
        dmBuffer::DeleteContext();
    }

    dmResource::Result Load(const void* bytes, uint32_t size)
    {
        void* preload = 0;
        dmResource::ResourcePreloadParams params = {};
        params.m_Buffer = bytes;
        params.m_BufferSize = size;
        params.m_PreloadData = &preload;
        dmResource::Result result = dmGameSystem::ResBufferPreload(&params);
        if (result != dmResource::RESULT_OK)
            return result;
        dmResource::ResourceCreateParams create = {};
        create.m_Buffer = bytes;
        create.m_BufferSize = size;
        create.m_Filename = "/packed.bufferc";
        create.m_PreloadData = preload;
        create.m_Resource = m_Descriptor;
        return dmGameSystem::ResBufferCreate(&create);
    }
};

// Verify a literal binary resource is consumed directly with the runtime's stream layout.
TEST_F(PackedBufferTest, LoadInterleaved)
{
    ASSERT_EQ(dmResource::RESULT_OK, Load(PACKED_BUFFER, sizeof(PACKED_BUFFER)));
    dmGameSystem::BufferResource* resource = (dmGameSystem::BufferResource*)ResourceDescriptorGetResource(m_Descriptor);
    ASSERT_EQ(1u, resource->m_ElementCount);
    ASSERT_EQ(8u, resource->m_Stride);
    void* data;
    uint32_t size;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(resource->m_Buffer, &data, &size));
    ASSERT_EQ(8u, size);
    ASSERT_EQ(0, memcmp(data, PACKED_BUFFER + 48, size));
    void* stream;
    uint32_t count, components, stride;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetStream(resource->m_Buffer, 2, &stream, &count, &components, &stride));
    ASSERT_EQ(1.0f, *(float*)stream);
    ASSERT_EQ(1u, count);
    ASSERT_EQ(1u, components);
    ASSERT_EQ(2u, stride);
}

// Empty resources still expose their stream declarations to mesh and Lua consumers.
TEST_F(PackedBufferTest, ZeroElements)
{
    uint8_t bytes[sizeof(PACKED_BUFFER)];
    memcpy(bytes, PACKED_BUFFER, sizeof(bytes));
    bytes[8] = 0;
    ASSERT_EQ(dmResource::RESULT_OK, Load(bytes, 48));
    dmGameSystem::BufferResource* resource = (dmGameSystem::BufferResource*)ResourceDescriptorGetResource(m_Descriptor);
    ASSERT_EQ(0u, resource->m_ElementCount);
    dmBuffer::ValueType type;
    uint32_t count;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetStreamType(resource->m_Buffer, 2, &type, &count));
    ASSERT_EQ(dmBuffer::VALUE_TYPE_FLOAT32, type);
    ASSERT_EQ(1u, count);
}

// Reject corrupt metadata, truncated payloads and legacy DDF before allocating a runtime buffer.
TEST_F(PackedBufferTest, InvalidData)
{
    const uint32_t offsets[] = {0, 4, 6, 7, 8, 12, 24, 28, 29, 40};
    const uint8_t values[] = {'X', 2, 0, 1, 255, 9, 1, 9, 0, 0};
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(offsets); ++i)
    {
        uint8_t bytes[sizeof(PACKED_BUFFER) + 1];
        memcpy(bytes, PACKED_BUFFER, sizeof(PACKED_BUFFER));
        bytes[offsets[i]] = values[i];
        ASSERT_EQ(dmResource::RESULT_INVALID_DATA, Load(bytes, sizeof(PACKED_BUFFER)));
    }
    for (uint32_t size = 0; size < sizeof(PACKED_BUFFER); ++size)
        ASSERT_EQ(dmResource::RESULT_INVALID_DATA, Load(PACKED_BUFFER, size));
    uint8_t extra[sizeof(PACKED_BUFFER) + 1] = {};
    memcpy(extra, PACKED_BUFFER, sizeof(PACKED_BUFFER));
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, Load(extra, sizeof(extra)));

    dmBufferDDF::StreamDesc stream = {};
    stream.m_Name = "legacy";
    stream.m_ValueType = dmBufferDDF::VALUE_TYPE_UINT8;
    stream.m_ValueCount = 1;
    dmBufferDDF::BufferDesc desc = {};
    desc.m_Streams.m_Data = &stream;
    desc.m_Streams.m_Count = 1;
    dmArray<uint8_t> ddf;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmBufferDDF::BufferDesc::m_DDFDescriptor, ddf));
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, Load(ddf.Begin(), ddf.Size()));
}

// Failed reloads preserve the old buffer; successful reloads replace its data and element count.
TEST_F(PackedBufferTest, Reload)
{
    ASSERT_EQ(dmResource::RESULT_OK, Load(PACKED_BUFFER, sizeof(PACKED_BUFFER)));
    dmGameSystem::BufferResource* resource = (dmGameSystem::BufferResource*)ResourceDescriptorGetResource(m_Descriptor);
    dmBuffer::HBuffer original = resource->m_Buffer;
    dmResource::ResourceRecreateParams params = {};
    params.m_Resource = m_Descriptor;
    params.m_Buffer = PACKED_BUFFER;
    params.m_BufferSize = sizeof(PACKED_BUFFER) - 1;
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, dmGameSystem::ResBufferRecreate(&params));
    ASSERT_EQ(original, resource->m_Buffer);
    ASSERT_TRUE(dmBuffer::IsBufferValid(original));

    uint8_t replacement[64];
    memcpy(replacement, PACKED_BUFFER, sizeof(PACKED_BUFFER));
    memcpy(replacement + 56, PACKED_BUFFER + 48, 8);
    replacement[8] = 2;
    replacement[48] = 42;
    params.m_Buffer = replacement;
    params.m_BufferSize = sizeof(replacement);
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResBufferRecreate(&params));
    ASSERT_NE(original, resource->m_Buffer);
    ASSERT_EQ(2u, resource->m_ElementCount);
    ASSERT_FALSE(dmBuffer::IsBufferValid(original));
    void* bytes;
    uint32_t size;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(resource->m_Buffer, &bytes, &size));
    ASSERT_EQ(16u, size);
    ASSERT_EQ(0, memcmp(replacement + 48, bytes, size));
    uint32_t version;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetContentVersion(resource->m_Buffer, &version));
    ASSERT_EQ(1u, version);
}

class PackedMeshTest : public ResourceTest
{
public:
    PackedMeshTest() { SetContentFolder("mesh"); }
};

// Descriptor and profiler sizes must follow loaded payloads, reload growth, shrinkage and empty buffers.
TEST_F(PackedMeshTest, BufferResourceSize)
{
    dmGameSystem::BufferResource* resource;
    const dmhash_t path_hash = dmHashString64("/mesh/triangle.bufferc");
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.bufferc", (void**)&resource));
    AssertBufferResourceSize(m_Factory, path_hash, 36);

    uint8_t replacement[64];
    memcpy(replacement, PACKED_BUFFER, sizeof(PACKED_BUFFER));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path_hash, replacement, sizeof(PACKED_BUFFER)));
    AssertBufferResourceSize(m_Factory, path_hash, 8);

    memcpy(replacement + 56, PACKED_BUFFER + 48, 8);
    replacement[8] = 2;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path_hash, replacement, sizeof(replacement)));
    AssertBufferResourceSize(m_Factory, path_hash, 16);

    replacement[8] = 1;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path_hash, replacement, sizeof(PACKED_BUFFER)));
    AssertBufferResourceSize(m_Factory, path_hash, 8);

    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, dmResource::SetResource(m_Factory, path_hash, replacement, sizeof(PACKED_BUFFER) - 1));
    AssertBufferResourceSize(m_Factory, path_hash, 8);

    replacement[8] = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, path_hash, replacement, 48));
    AssertBufferResourceSize(m_Factory, path_hash, 0);

    dmResource::Release(m_Factory, resource);
    BufferResourceSizeInfo info = { path_hash, 0, 0 };
    dmResource::IterateResources(m_Factory, RecordBufferResourceSize, &info);
    ASSERT_EQ(0u, info.m_Count);
}

// Mesh stream types must come from the packed buffer, including byte-sized normals.
TEST_F(PackedMeshTest, MixedStreamTypes)
{
    uint8_t bytes[64] = {
        'B', 'U', 'F', 'C', 1, 0, 2, 0, 1, 0, 0, 0, 16, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 3, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 12, 0, 0, 0, 4, 3, 0, 0,
        0, 0, 128, 63, 0, 0, 0, 64, 0, 0, 64, 64, 128, 127, 255, 0,
    };
    dmhash_t names[] = {dmHashString64("position"), dmHashString64("normal")};
    for (uint32_t s = 0; s < DM_ARRAY_SIZE(names); ++s)
        for (uint32_t b = 0; b < 8; ++b)
            bytes[16 + s * 16 + b] = (uint8_t)(names[s] >> (b * 8));

    dmGameSystem::BufferResource* buffer;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/mixed.bufferc", bytes, sizeof(bytes), (void**)&buffer));
    dmMeshDDF::MeshDesc mesh_desc = {};
    mesh_desc.m_Material = "/mesh/mesh.materialc";
    mesh_desc.m_Vertices = "/mixed.bufferc";
    mesh_desc.m_PositionStream = "position";
    mesh_desc.m_NormalStream = "normal";
    mesh_desc.m_PrimitiveType = dmMeshDDF::MeshDesc::PRIMITIVE_TRIANGLES;
    dmArray<uint8_t> mesh_bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&mesh_desc, dmMeshDDF::MeshDesc::m_DDFDescriptor, mesh_bytes));
    dmGameSystem::MeshResource* mesh;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/mixed.meshc", mesh_bytes.Begin(), mesh_bytes.Size(), (void**)&mesh));
    ASSERT_EQ(buffer, mesh->m_BufferResource);
    ASSERT_EQ(16u, buffer->m_Stride);
    ASSERT_EQ(dmBufferDDF::VALUE_TYPE_FLOAT32, mesh->m_PositionStreamType);
    ASSERT_EQ(dmBufferDDF::VALUE_TYPE_INT8, mesh->m_NormalStreamType);
    dmResource::Release(m_Factory, mesh);
    dmResource::Release(m_Factory, buffer);
}

class MeshVertexBufferTest : public GamesysTest<const char*>
{
public:
    MeshVertexBufferTest() { SetContentFolder("mesh"); }

    void CopyResource(const char* source, const char* destination, void** resource)
    {
        void* bytes;
        uint32_t size;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, source, &bytes, &size));
        dmResource::Result result = dmResource::CreateResource(m_Factory, destination, bytes, size, resource);
        free(bytes);
        ASSERT_EQ(dmResource::RESULT_OK, result);
    }

    void SetUp() override
    {
        GamesysTest::SetUp();
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.meshc", (void**)&m_Mesh));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/mesh.materialc", (void**)&m_LocalMaterial));
        CopyResource("/mesh/mesh.materialc", "/world.materialc", (void**)&m_WorldMaterial);
        dmRender::SetMaterialVertexSpace(m_WorldMaterial->m_Material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
        CopyResource("/mesh/triangle.bufferc", "/replacement.bufferc", (void**)&m_ReplacementBuffer);

        // Distinguish the replacement's vertex data from the original buffer.
        SetFirstPosition(2.0f);
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
    }

    void TearDown() override
    {
        dmResource::Release(m_Factory, m_Mesh);
        dmResource::Release(m_Factory, m_LocalMaterial);
        dmResource::Release(m_Factory, m_WorldMaterial);
        if (m_ReplacementBuffer)
            dmResource::Release(m_Factory, m_ReplacementBuffer);
        GamesysTest::TearDown();
    }

    void SetFirstPosition(float position)
    {
        void* bytes;
        uint32_t size;
        ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(m_ReplacementBuffer->m_Buffer, &bytes, &size));
        ASSERT_GE(size, sizeof(position));
        memcpy(bytes, &position, sizeof(position));
        ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::UpdateContentVersion(m_ReplacementBuffer->m_Buffer));
    }

    void ReloadMesh(bool world_space)
    {
        dmMeshDDF::MeshDesc desc = *m_Mesh->m_MeshDDF;
        desc.m_Material = world_space ? "/world.materialc" : "/mesh/mesh.materialc";
        desc.m_Vertices = "/replacement.bufferc";
        dmArray<uint8_t> bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmMeshDDF::MeshDesc::m_DDFDescriptor, bytes));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64("/mesh/triangle.meshc"), bytes.Begin(), bytes.Size()));
    }

    void Update()
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    void Render(uint64_t draws, dmGameSystem::BufferResource* expected_buffer = 0)
    {
        dmRender::ClearRenderObjects(m_RenderContext);
        dmGraphics::ResetDrawCount();
        dmRender::RenderListBegin(m_RenderContext);
        ASSERT_TRUE(dmGameObject::Render(m_Collection));
        dmRender::RenderListEnd(m_RenderContext);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(draws, dmGraphics::GetDrawCount());
        if (expected_buffer)
        {
            dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
            ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(context));
            dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer)dmRender::TestGetRenderObject(context, 0)->m_VertexBuffer;
            void* bytes;
            uint32_t size;
            ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(expected_buffer->m_Buffer, &bytes, &size));
            ASSERT_EQ(size, dmGraphics::GetVertexBufferSize(buffer));
            ASSERT_EQ(0, memcmp(bytes, dmGraphics::TestGetVertexBufferData(buffer), size));
        }
        dmRender::ClearRenderObjects(m_RenderContext);
    }

    dmGameSystem::MeshResource* m_Mesh;
    dmGameSystem::MaterialResource* m_LocalMaterial;
    dmGameSystem::MaterialResource* m_WorldMaterial;
    dmGameSystem::BufferResource* m_ReplacementBuffer;
};

// Material changes must acquire and release exactly one local-buffer reference per mesh.
TEST_F(MeshVertexBufferTest, MaterialChanges)
{
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    Update();
    for (uint32_t i = 0; i < 3; ++i)
    {
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("material"), dmHashString64("/world.materialc")));
        Render(1, m_Mesh->m_BufferResource);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("material"), dmHashString64("/mesh/mesh.materialc")));
        Render(1, m_Mesh->m_BufferResource);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("material"), dmHashString64("/mesh/mesh.materialc")));
        Update();
        Render(1, m_Mesh->m_BufferResource);
    }
}

// Destruction must release the acquired buffer even if a material change was never updated.
TEST_F(MeshVertexBufferTest, MaterialChangedBeforeDestroy)
{
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmRender::SetMaterialVertexSpace(m_LocalMaterial->m_Material, dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD);
    dmGameObject::Delete(m_Collection, instance, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
}

// Reloading both vertices and material must release the old buffer, even when the new one has no local owners.
TEST_F(MeshVertexBufferTest, ReloadWorldSpace)
{
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh")));
    Update();
    ReloadMesh(true);
    Render(1, m_ReplacementBuffer);
    Update();
    Render(1, m_ReplacementBuffer);
}

// Reloading into world space must not decrement another component's reference to the replacement buffer.
TEST_F(MeshVertexBufferTest, ReloadWorldSpaceSharedBuffer)
{
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh"));
    dmGameObject::HInstance keeper = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("keeper"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_NE((dmGameObject::HInstance)0, keeper);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(keeper, dmHashString64("mesh"), dmHashString64("material"), dmHashString64("/mesh/mesh.materialc")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(keeper, dmHashString64("mesh"), dmHashString64("vertices"), dmHashString64("/replacement.bufferc")));
    Update();
    Render(2);
    ReloadMesh(true);
    Update();
    Render(2);
    dmGameObject::Delete(m_Collection, instance, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    Update();
    Render(1, m_ReplacementBuffer);
}

// Local-space reloads must transfer ownership when only the buffer identity changes, before the next update.
TEST_F(MeshVertexBufferTest, ReloadLocalSpace)
{
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh")));
    Update();
    for (uint32_t i = 0; i < 2; ++i)
    {
        ReloadMesh(false);
        Render(1, m_ReplacementBuffer);
        Update();
        Render(1, m_ReplacementBuffer);
    }
}

// Local space vertex buffers are uploaded only when the buffer changes, so a restored graphics context
// must upload them again: without it the content lost with the context is never replaced. The buffer
// resource itself is not recreated from its file, which would drop the edits made at runtime.
TEST_F(MeshVertexBufferTest, GraphicsContextRestored)
{
    uint8_t order;
    ASSERT_FALSE(GetGraphicsRestoreOrder(m_Factory, "bufferc", &order));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh")));
    Update();
    Render(1, m_Mesh->m_BufferResource);

    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(context));
    dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer)dmRender::TestGetRenderObject(context, 0)->m_VertexBuffer;
    dmRender::ClearRenderObjects(m_RenderContext);

    const uint32_t size = dmGraphics::GetVertexBufferSize(buffer);
    ASSERT_GT(size, 0u);
    uint8_t* zeros = (uint8_t*)calloc(size, 1);
    dmGraphics::SetVertexBufferData(buffer, size, zeros, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    Update();
    Render(1);
    ASSERT_EQ(0, memcmp(zeros, dmGraphics::TestGetVertexBufferData(buffer), size));
    free(zeros);

    LoseAndRestoreGraphicsContext(m_RenderContext);
    Update();
    Render(1, m_Mesh->m_BufferResource);
}

// A mesh enabled after the update, e.g. from late_update(), is drawn before its next update. Verifies that drawing it
// after a restore uploads its vertex buffer then, but not in the next frames. Guards against a frame drawn from a lost
// vertex buffer.
TEST_F(MeshVertexBufferTest, GraphicsContextRestoredBeforeUpdate)
{
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh")));
    Update();
    Render(1, m_Mesh->m_BufferResource);

    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    dmRender::RenderListBegin(m_RenderContext);
    ASSERT_TRUE(dmGameObject::Render(m_Collection));
    dmRender::RenderListEnd(m_RenderContext);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1u, dmRender::TestGetRenderObjectCount(context));
    dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer)dmRender::TestGetRenderObject(context, 0)->m_VertexBuffer;
    const uint32_t size = dmGraphics::GetVertexBufferSize(buffer);
    uint8_t* zeros = (uint8_t*)calloc(size, 1);
    dmGraphics::SetVertexBufferData(buffer, size, zeros, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

    LoseAndRestoreGraphicsContext(m_RenderContext);
    Render(1, m_Mesh->m_BufferResource);

    dmGraphics::SetVertexBufferData(buffer, size, zeros, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    Render(1);
    Update();
    Render(1);
    ASSERT_EQ(0, memcmp(zeros, dmGraphics::TestGetVertexBufferData(buffer), size));
    free(zeros);
}

// The mesh restore after a lost graphics context must restore the mesh in place, keep the edits made to
// its buffer at runtime and upload them into the same vertex buffer. Re-creating the mesh would release
// the buffer, which reloads it from its file when nothing else keeps it.
TEST_F(MeshVertexBufferTest, GraphicsContextRestoreKeepsBufferEdits)
{
    dmMeshDDF::MeshDesc* ddf = m_Mesh->m_MeshDDF;
    dmGameSystem::MaterialResource* material = m_Mesh->m_Material;
    dmGameSystem::BufferResource* buffer = m_Mesh->m_BufferResource;
    dmGraphics::HVertexBuffer vertex_buffer = m_Mesh->m_VertexBuffer;
    ASSERT_NE((dmGraphics::HVertexBuffer)0, vertex_buffer);
    void* bytes;
    uint32_t size;
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(buffer->m_Buffer, &bytes, &size));
    const float position = 3.0f;
    ASSERT_NE(0, memcmp(&position, bytes, sizeof(position)));
    memcpy(bytes, &position, sizeof(position));
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::UpdateContentVersion(buffer->m_Buffer));

    LoseAndRestoreGraphicsContext(m_RenderContext);
    ASSERT_EQ(ddf, m_Mesh->m_MeshDDF);
    ASSERT_EQ(material, m_Mesh->m_Material);
    ASSERT_EQ(buffer, m_Mesh->m_BufferResource);
    ASSERT_EQ(vertex_buffer, m_Mesh->m_VertexBuffer);
    ASSERT_EQ(dmBuffer::RESULT_OK, dmBuffer::GetBytes(m_Mesh->m_BufferResource->m_Buffer, &bytes, &size));
    ASSERT_EQ(0, memcmp(&position, bytes, sizeof(position)));
    ASSERT_EQ(size, dmGraphics::GetVertexBufferSize(vertex_buffer));
    ASSERT_EQ(0, memcmp(bytes, dmGraphics::TestGetVertexBufferData(vertex_buffer), size));
}

// Disabled meshes must survive a buffer/material reload followed by destruction without another update.
TEST_F(MeshVertexBufferTest, ReloadDisabledBeforeDestroy)
{
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmGameObject::GetIdentifier(instance);
    receiver.m_Fragment = dmHashString64("mesh");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameObjectDDF::Disable::m_DDFDescriptor, 0, 0, 0));
    Update();
    Render(0);
    ReloadMesh(true);
    dmGameObject::Delete(m_Collection, instance, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
}

// Replacing an override must release its recorded buffer after the old resource dies, while preserving content updates.
TEST_F(MeshVertexBufferTest, VerticesOverride)
{
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh"));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    Update();
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("vertices"), dmHashString64("/replacement.bufferc")));
    Render(1, m_ReplacementBuffer);
    SetFirstPosition(4.0f);
    Update();
    Render(1, m_ReplacementBuffer);
    dmResource::Release(m_Factory, m_ReplacementBuffer);
    m_ReplacementBuffer = 0;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("vertices"), dmHashString64("/mesh/triangle.bufferc")));
    Render(1, m_Mesh->m_BufferResource);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(instance, dmHashString64("mesh"), dmHashString64("vertices"), dmHashString64("/mesh/triangle.bufferc")));
    Update();
    Render(1, m_Mesh->m_BufferResource);
}

enum MissingMeshDependency
{
    MISSING_MESH_MATERIAL,
    MISSING_MESH_VERTICES,
    MISSING_MESH_TEXTURE,
    MISSING_MESH_RENDER_TARGET,
};

static dmDDF::Result SaveMeshWithMissingDependency(const dmMeshDDF::MeshDesc* source, MissingMeshDependency missing, dmArray<uint8_t>& bytes)
{
    dmMeshDDF::MeshDesc desc = *source;
    const char* textures[] = { missing == MISSING_MESH_RENDER_TARGET ? "/mesh/missing.render_targetc" : "/mesh/missing.texturec" };
    if (missing == MISSING_MESH_MATERIAL)
    {
        desc.m_Material = "/mesh/missing.materialc";
    }
    else if (missing == MISSING_MESH_VERTICES)
    {
        desc.m_Vertices = "/mesh/missing.bufferc";
    }
    else
    {
        desc.m_Textures.m_Data = textures;
        desc.m_Textures.m_Count = DM_ARRAY_SIZE(textures);
    }

    return dmDDF::SaveMessageToArray(&desc, dmMeshDDF::MeshDesc::m_DDFDescriptor, bytes);
}

// Creation with a missing mesh dependency must return an error without retaining resources or callbacks.
TEST_F(MeshVertexBufferTest, CreateWithMissingDependency)
{
    for (uint32_t i = MISSING_MESH_MATERIAL; i <= MISSING_MESH_RENDER_TARGET; ++i)
    {
        dmArray<uint8_t> bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, SaveMeshWithMissingDependency(m_Mesh->m_MeshDDF, (MissingMeshDependency)i, bytes));
        uint32_t material_refs = dmResource::GetRefCount(m_Factory, m_Mesh->m_Material);
        uint32_t buffer_refs = dmResource::GetRefCount(m_Factory, m_Mesh->m_BufferResource);
        void* mesh = 0;
        ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::CreateResource(m_Factory, "/missing.meshc", bytes.Begin(), bytes.Size(), &mesh));
        ASSERT_EQ((void*)0, mesh);
        ASSERT_EQ(0u, dmResource::GetRefCount(m_Factory, dmHashString64("/missing.meshc")));
        ASSERT_EQ(material_refs, dmResource::GetRefCount(m_Factory, m_Mesh->m_Material));
        ASSERT_EQ(buffer_refs, dmResource::GetRefCount(m_Factory, m_Mesh->m_BufferResource));
    }

    // A later reload invokes registered callbacks and exposes any callback left by a failed creation.
    ReloadMesh(false);
}

// A failed mesh reload must preserve its material, vertices, graphics state, and ability to render.
TEST_F(MeshVertexBufferTest, ReloadWithMissingDependency)
{
    dmMeshDDF::MeshDesc* original_desc = m_Mesh->m_MeshDDF;
    dmGameSystem::MaterialResource* original_material = m_Mesh->m_Material;
    dmGameSystem::BufferResource* original_buffer = m_Mesh->m_BufferResource;
    dmGraphics::HVertexBuffer original_vertex_buffer = m_Mesh->m_VertexBuffer;
    uint32_t material_refs = dmResource::GetRefCount(m_Factory, original_material);
    uint32_t buffer_refs = dmResource::GetRefCount(m_Factory, original_buffer);

    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/mesh/profile_counts.goc", dmHashString64("mesh")));
    Update();
    Render(1, original_buffer);

    for (uint32_t i = MISSING_MESH_MATERIAL; i <= MISSING_MESH_RENDER_TARGET; ++i)
    {
        dmArray<uint8_t> bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, SaveMeshWithMissingDependency(original_desc, (MissingMeshDependency)i, bytes));
        ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::SetResource(m_Factory, dmHashString64("/mesh/triangle.meshc"), bytes.Begin(), bytes.Size()));
        ASSERT_EQ(original_desc, m_Mesh->m_MeshDDF);
        ASSERT_EQ(original_material, m_Mesh->m_Material);
        ASSERT_EQ(original_buffer, m_Mesh->m_BufferResource);
        ASSERT_EQ(original_vertex_buffer, m_Mesh->m_VertexBuffer);
        ASSERT_EQ(material_refs, dmResource::GetRefCount(m_Factory, original_material));
        ASSERT_EQ(buffer_refs, dmResource::GetRefCount(m_Factory, original_buffer));
        Render(1, original_buffer);
        Update();
        Render(1, original_buffer);
    }

    ReloadMesh(false);
    Render(1, m_ReplacementBuffer);
}

// A later missing texture must release an earlier acquired texture exactly once.
TEST_F(MeshVertexBufferTest, PartialTextureAcquisitionFailure)
{
    dmGraphics::TextureImage image = {};
    dmArray<uint8_t> texture_bytes;
    dmGameSystem::FillTextureResourceBuffer(&image, texture_bytes);
    void* texture = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/mesh/temporary.texturec", texture_bytes.Begin(), texture_bytes.Size(), &texture));

    dmMeshDDF::MeshDesc desc = *m_Mesh->m_MeshDDF;
    const char* paths[] = { "/mesh/temporary.texturec", "/mesh/missing.texturec" };
    desc.m_Textures.m_Data = paths;
    desc.m_Textures.m_Count = DM_ARRAY_SIZE(paths);
    dmArray<uint8_t> bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmMeshDDF::MeshDesc::m_DDFDescriptor, bytes));

    void* resource = 0;
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::CreateResource(m_Factory, "/partial.meshc", bytes.Begin(), bytes.Size(), &resource));
    ASSERT_EQ((void*)0, resource);
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::SetResource(m_Factory, dmHashString64("/mesh/triangle.meshc"), bytes.Begin(), bytes.Size()));
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, texture));

    desc.m_Textures.m_Count = 1;
    dmArray<uint8_t> valid_bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, dmMeshDDF::MeshDesc::m_DDFDescriptor, valid_bytes));
    dmGameSystem::MeshResource* valid = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/valid_textured.meshc", valid_bytes.Begin(), valid_bytes.Size(), (void**)&valid));
    ASSERT_NE((dmGameSystem::MeshResource*)0, valid);
    dmResource::Release(m_Factory, valid);
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, texture));

    dmResource::Release(m_Factory, texture);
}

class MeshScriptResourceTest : public ScriptBaseTest
{
    public:
    MeshScriptResourceTest()
    {
        SetContentFolder("mesh");
    }
};

// A user initiated resource.set of an invalid mesh must raise a catchable error and keep the loaded mesh releasable.
TEST_F(MeshScriptResourceTest, FailedSetCanBeCaught)
{
    dmGameSystem::MeshResource* mesh = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/mesh/triangle.meshc", (void**)&mesh));
    dmArray<uint8_t> bytes;
    ASSERT_EQ(dmDDF::RESULT_OK, SaveMeshWithMissingDependency(mesh->m_MeshDDF, MISSING_MESH_MATERIAL, bytes));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, "/mesh/bad.meshc", bytes.Size(), bytes.Begin()));
    ASSERT_TRUE(RunString(dmScript::GetLuaState(m_ScriptContext),
                          "local bytes = resource.load('/mesh/bad.meshc')\n"
                          "local ok, err = pcall(resource.set, '/mesh/triangle.meshc', bytes)\n"
                          "assert(not ok and err:find('The resource was not found', 1, true))\n"));
    dmResource::Release(m_Factory, mesh);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, "/mesh/bad.meshc"));
}

const char* valid_buffer_resources[] = {"/mesh/no_data.bufferc", "/mesh/triangle.bufferc"};
INSTANTIATE_TEST_CASE_P(Buffer, ResourceTest, jc_test_values_in(valid_buffer_resources));

/* Mesh */

const char* valid_mesh_resources[] = {"/mesh/no_data.meshc", "/mesh/triangle.meshc"};
INSTANTIATE_TEST_CASE_P(Mesh, ResourceTest, jc_test_values_in(valid_mesh_resources));

/* MeshSet */

class MeshSetResourceTest : public ResourceTest
{
    public:
    MeshSetResourceTest()
    {
        SetContentFolder("model");
    }
};

static dmDDF::Result SaveMorphMeshSet(const char* first_texture, const char* second_texture, dmArray<uint8_t>& buffer)
{
    dmRigDDF::Mesh meshes[3] = {};
    meshes[0].m_MorphTargetTexture = first_texture;
    meshes[2].m_MorphTargetTexture = second_texture;
    dmRigDDF::Model models[2] = {};
    models[0].m_Meshes.m_Data = meshes;
    models[0].m_Meshes.m_Count = 2;
    models[1].m_Meshes.m_Data = meshes + 2;
    models[1].m_Meshes.m_Count = 1;
    dmRigDDF::MeshSet mesh_set = {};
    mesh_set.m_Models.m_Data = models;
    mesh_set.m_Models.m_Count = DM_ARRAY_SIZE(models);
    return dmDDF::SaveMessageToArray(&mesh_set, dmRigDDF::MeshSet::m_DDFDescriptor, buffer);
}

// A preloaded meshset must retain its morph textures after the preloader releases its references (#13705).
TEST_F(MeshSetResourceTest, PreloadRetainsMorphTextures)
{
    const char* path = "/model/morph_mixed_targets.meshsetc";
    dmResource::HPreloader preloader = dmResource::NewPreloader(m_Factory, path);
    dmResource::Result result = dmResource::RESULT_PENDING;
    uint64_t deadline = dmTime::GetMonotonicTime() + 30 * 1000000;
    while (result == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
    {
        result = dmResource::UpdatePreloader(preloader, 0, 0, 10000);
    }
    ASSERT_EQ(dmResource::RESULT_OK, result);
    dmGameSystem::MeshSetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&resource));
    dmResource::DeletePreloader(preloader);

    dmArray<dmhash_t> paths;
    dmArray<dmGraphics::HTexture> textures;
    for (uint32_t mi = 0; mi < resource->m_MeshSet->m_Models.m_Count; ++mi)
    {
        const dmRigDDF::Model& model = resource->m_MeshSet->m_Models[mi];
        for (uint32_t mesh_i = 0; mesh_i < model.m_Meshes.m_Count; ++mesh_i)
        {
            const char* texture_path = model.m_Meshes[mesh_i].m_MorphTargetTexture;
            ASSERT_NE((const char*)0, texture_path);
            dmhash_t path_hash = dmHashString64(texture_path);
            ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, path_hash));
            dmGameSystem::TextureResource* texture = 0;
            ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, texture_path, (void**)&texture));
            paths.OffsetCapacity(1);
            paths.Push(path_hash);
            textures.OffsetCapacity(1);
            textures.Push(texture->m_Texture);
            dmResource::Release(m_Factory, texture);
        }
    }
    ASSERT_EQ(2u, paths.Size());
    dmResource::Release(m_Factory, resource);
    for (uint32_t i = 0; i < paths.Size(); ++i)
    {
        EXPECT_EQ(0u, dmResource::GetRefCount(m_Factory, paths[i]));
        EXPECT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, textures[i]));
    }
}

// A missing morph texture must release textures acquired earlier in the same meshset load.
TEST_F(MeshSetResourceTest, CreateFailureReleasesMorphTextures)
{
    const char* texture_path = "/model/texture_valid_png.texturec";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, SaveMorphMeshSet(texture_path, "/model/missing_morph.texturec", buffer));
    void* resource = 0;
    EXPECT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::CreateResource(m_Factory, "/failed_morph.meshsetc", buffer.Begin(), buffer.Size(), &resource));
    EXPECT_EQ((void*)0, resource);
    EXPECT_EQ(0u, dmResource::GetRefCount(m_Factory, dmHashString64(texture_path)));
}

// Reload must reuse shared morph textures, balance duplicate references, and release removed dependencies.
TEST_F(MeshSetResourceTest, ReloadPreservesAndReleasesMorphTextures)
{
    const char* path = "/reload_morph.meshsetc";
    const char* texture_path = "/model/texture_valid_png.texturec";
    dmhash_t texture_hash = dmHashString64(texture_path);
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, SaveMorphMeshSet(texture_path, texture_path, buffer));
    void* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), &resource));
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, texture_hash));
    dmGameSystem::TextureResource* texture = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, texture_path, (void**)&texture));
    dmGraphics::HTexture original = texture->m_Texture;
    dmResource::Release(m_Factory, texture);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    EXPECT_EQ(2u, dmResource::GetRefCount(m_Factory, texture_hash));
    EXPECT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, original));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, texture_path, (void**)&texture));
    EXPECT_EQ(original, texture->m_Texture);
    dmResource::Release(m_Factory, texture);

    ASSERT_EQ(dmDDF::RESULT_OK, SaveMorphMeshSet("", "", buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    EXPECT_EQ(0u, dmResource::GetRefCount(m_Factory, texture_hash));
    EXPECT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, original));
    dmResource::Release(m_Factory, resource);
}

// A failed reload must preserve the old meshset and release partially acquired replacement dependencies.
TEST_F(MeshSetResourceTest, FailedReloadPreservesMorphTextures)
{
    const char* path = "/reload_morph.meshsetc";
    const char* texture_path = "/model/texture_valid_png.texturec";
    dmhash_t texture_hash = dmHashString64(texture_path);
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, SaveMorphMeshSet(texture_path, texture_path, buffer));
    dmGameSystem::MeshSetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**)&resource));
    dmRigDDF::MeshSet* original = resource->m_MeshSet;
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, texture_hash));

    ASSERT_EQ(dmDDF::RESULT_OK, SaveMorphMeshSet(texture_path, "/model/missing_morph.texturec", buffer));
    EXPECT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    EXPECT_EQ(original, resource->m_MeshSet);
    EXPECT_EQ(2u, dmResource::GetRefCount(m_Factory, texture_hash));
    dmResource::Release(m_Factory, resource);
    EXPECT_EQ(0u, dmResource::GetRefCount(m_Factory, texture_hash));
}

const char* valid_meshset_resources[] = {"/meshset/valid_gltf.meshsetc", "/meshset/valid_gltf.skeletonc", "/meshset/valid_gltf_generated_0.animationsetc"};
INSTANTIATE_TEST_CASE_P(MeshSet, ResourceTest, jc_test_values_in(valid_meshset_resources));

ResourceFailParams invalid_mesh_resources[] =
{
    {"/meshset/valid_gltf.meshsetc", "/meshset/missing.meshsetc"},
    {"/meshset/valid_gltf.skeletonc", "/meshset/missing.skeletonc"},
    {"/meshset/valid_gltf_generated_0.animationsetc", "/meshset/missing.animationsetc"},
};
INSTANTIATE_TEST_CASE_P(MeshSet, ResourceFailTest, jc_test_values_in(invalid_mesh_resources));

/* Model */

const char* valid_model_resources[] = {"/model/valid.modelc", "/model/empty_texture.modelc"};
INSTANTIATE_TEST_CASE_P(Model, ResourceTest, jc_test_values_in(valid_model_resources));

ResourceFailParams invalid_model_resources[] =
{
    {"/model/valid.modelc", "/model/missing.modelc"},
    {"/model/valid.modelc", "/model/invalid_material.modelc"},
};
INSTANTIATE_TEST_CASE_P(Model, ResourceFailTest, jc_test_values_in(invalid_model_resources));

const char* valid_model_gos[] = {"/model/valid_model.goc"};
INSTANTIATE_TEST_CASE_P(Model, ComponentTest, jc_test_values_in(valid_model_gos));

const char* invalid_model_gos[] = {"/model/invalid_model.goc", "/model/invalid_material.goc"};
INSTANTIATE_TEST_CASE_P(Model, ComponentFailTest, jc_test_values_in(invalid_model_gos));

/* Animationset */

const char* valid_animationset_resources[] = {"/animationset/valid.animationsetc"};
INSTANTIATE_TEST_CASE_P(AnimationSet, ResourceTest, jc_test_values_in(valid_animationset_resources));

ResourceFailParams invalid_animationset_resources[] =
{
    {"/animationset/valid.animationsetc", "/animationset/missing.animationsetc"},
    {"/animationset/valid.animationsetc", "/animationset/invalid_animationset.animationsetc"},
};
INSTANTIATE_TEST_CASE_P(AnimationSet, ResourceFailTest, jc_test_values_in(invalid_animationset_resources));

/* Particle FX */

const char* valid_particlefx_resources[] = {"/particlefx/valid.particlefxc"};
INSTANTIATE_TEST_CASE_P(ParticleFX, ResourceTest, jc_test_values_in(valid_particlefx_resources));

ResourceFailParams invalid_particlefx_resources[] =
{
    {"/particlefx/valid.particlefxc", "/particlefx/invalid_material.particlefxc"},
};
INSTANTIATE_TEST_CASE_P(ParticleFX, ResourceFailTest, jc_test_values_in(invalid_particlefx_resources));

const char* valid_particlefx_gos[] = {"/particlefx/valid_particlefx.goc"};
INSTANTIATE_TEST_CASE_P(ParticleFX, ComponentTest, jc_test_values_in(valid_particlefx_gos));

const char* invalid_particlefx_gos[] =
{
    "/particlefx/invalid_material.goc",
    "/particlefx/invalid_texture.goc"
};
INSTANTIATE_TEST_CASE_P(ParticleFX, ComponentFailTest, jc_test_values_in(invalid_particlefx_gos));

/* Render */

const char* valid_render_resources[] = {"/render/valid.renderc"};
INSTANTIATE_TEST_CASE_P(Render, ResourceTest, jc_test_values_in(valid_render_resources));

ResourceFailParams invalid_render_resources[] =
{
    {"/render/valid.renderc", "/render/missing.renderc"},
    {"/render/valid.renderc", "/render/invalid_material.renderc"},
};
INSTANTIATE_TEST_CASE_P(Render, ResourceFailTest, jc_test_values_in(invalid_render_resources));

/* Render Script */

const char* valid_rs_resources[] = {"/render_script/valid.render_scriptc"};
INSTANTIATE_TEST_CASE_P(RenderScript, ResourceTest, jc_test_values_in(valid_rs_resources));

ResourceFailParams invalid_rs_resources[] =
{
    {"/render_script/valid.render_scriptc", "/render_script/missing.render_scriptc"},
};
INSTANTIATE_TEST_CASE_P(RenderScript, ResourceFailTest, jc_test_values_in(invalid_rs_resources));

/* Display Profiles */

const char* valid_dp_resources[] = {"/display_profiles/valid.display_profilesc"};
INSTANTIATE_TEST_CASE_P(DisplayProfiles, ResourceTest, jc_test_values_in(valid_dp_resources));

ResourceFailParams invalid_dp_resources[] =
{
    {"/display_profiles/valid.display_profilesc", "/display_profiles/missing.display_profilesc"},
};
INSTANTIATE_TEST_CASE_P(DisplayProfiles, ResourceFailTest, jc_test_values_in(invalid_dp_resources));

/* Data */

const char* valid_data_resources[] = {"/data/valid.datac"};
INSTANTIATE_TEST_CASE_P(Data, ResourceTest, jc_test_values_in(valid_data_resources));

ResourceFailParams invalid_data_resources[] =
{
    {"/data/valid.datac", "/data/missing.datac"},
};
INSTANTIATE_TEST_CASE_P(Data, ResourceFailTest, jc_test_values_in(invalid_data_resources));

/* Light */

const char* valid_light_resources[] = {
    "/light/valid_point.point_light.lightc",
    "/light/valid_directional_light.directional_light.lightc",
    "/light/valid_spot_light.spot_light.lightc",
    "/light/valid_ambient_light.ambient_light.lightc"
};
INSTANTIATE_TEST_CASE_P(Light, ResourceTest, jc_test_values_in(valid_light_resources));

ResourceFailParams invalid_light_resources[] =
{
    {"/light/valid_point.point_light.lightc", "/light/invalid_point_missing_range.point_light.lightc"},
    {"/light/valid_directional_light.directional_light.lightc", "/light/invalid_directional_missing_intensity.directional_light.lightc"},
    {"/light/valid_spot_light.spot_light.lightc", "/light/invalid_spot_missing_outer_cone_angle.spot_light.lightc"},
    {"/light/valid_ambient_light.ambient_light.lightc", "/light/invalid_ambient_missing_intensity.ambient_light.lightc"}
};
INSTANTIATE_TEST_CASE_P(Light, ResourceFailTest, jc_test_values_in(invalid_light_resources));

const char* valid_light_gos[] = {
    "/light/valid_point_light.goc",
    "/light/valid_directional_light.goc",
    "/light/valid_spot_light.goc",
    "/light/valid_ambient_light.goc"
};
INSTANTIATE_TEST_CASE_P(Light, ComponentTest, jc_test_values_in(valid_light_gos));

const char* invalid_light_gos[] = {
    "/light/invalid_point_light.goc",
    "/light/invalid_directional_light.goc",
    "/light/invalid_spot_light.goc"
};
INSTANTIATE_TEST_CASE_P(Light, ComponentFailTest, jc_test_values_in(invalid_light_gos));

/* Script */

const char* valid_script_resources[] = {"/script/valid.scriptc"};
INSTANTIATE_TEST_CASE_P(Script, ResourceTest, jc_test_values_in(valid_script_resources));

ResourceFailParams invalid_script_resources[] =
{
    {"/script/valid.scriptc", "/script/missing.scriptc"},
};
INSTANTIATE_TEST_CASE_P(Script, ResourceFailTest, jc_test_values_in(invalid_script_resources));

const char* valid_script_gos[] = {"/script/valid_script.goc"};
INSTANTIATE_TEST_CASE_P(Script, ComponentTest, jc_test_values_in(valid_script_gos));

const char* invalid_script_gos[] = {"/script/missing_script.goc", "/script/invalid_script.goc"};
INSTANTIATE_TEST_CASE_P(Script, ComponentFailTest, jc_test_values_in(invalid_script_gos));

/* Sound */

const char* valid_sound_resources[] = {"/sound/valid.soundc"};
INSTANTIATE_TEST_CASE_P(Sound, ResourceTest, jc_test_values_in(valid_sound_resources));

ResourceFailParams invalid_sound_resources[] =
{
    {"/sound/valid.soundc", "/sound/missing.soundc"},
};
INSTANTIATE_TEST_CASE_P(Sound, ResourceFailTest, jc_test_values_in(invalid_sound_resources));

const char* valid_sound_gos[] = {"/sound/valid_sound.goc"};
INSTANTIATE_TEST_CASE_P(Sound, ComponentTest, jc_test_values_in(valid_sound_gos));

const char* invalid_sound_gos[] = {"/sound/invalid_sound.goc", "/sound/invalid_sound.goc"};
INSTANTIATE_TEST_CASE_P(Sound, ComponentFailTest, jc_test_values_in(invalid_sound_gos));

/* Factory */

const char* valid_sp_resources[] = {"/factory/valid.factoryc"};
INSTANTIATE_TEST_CASE_P(Factory, ResourceTest, jc_test_values_in(valid_sp_resources));

ResourceFailParams invalid_sp_resources[] =
{
    {"/factory/valid.factoryc", "/factory/missing.factoryc"},
};
INSTANTIATE_TEST_CASE_P(Factory, ResourceFailTest, jc_test_values_in(invalid_sp_resources));

const char* valid_sp_gos[] = {"/factory/valid_factory.goc"};
INSTANTIATE_TEST_CASE_P(Factory, ComponentTest, jc_test_values_in(valid_sp_gos));

const char* invalid_sp_gos[] = {"/factory/invalid_factory.goc"};
INSTANTIATE_TEST_CASE_P(Factory, ComponentFailTest, jc_test_values_in(invalid_sp_gos));


/* Collection Factory */

const char* valid_cf_resources[] = {"/collection_factory/valid.collectionfactoryc"};
INSTANTIATE_TEST_CASE_P(CollectionFactory, ResourceTest, jc_test_values_in(valid_cf_resources));

ResourceFailParams invalid_cf_resources[] =
{
    {"/collection_factory/valid.collectionfactoryc", "/collection_factory/missing.collectionfactoryc"},
};
INSTANTIATE_TEST_CASE_P(CollectionFactory, ResourceFailTest, jc_test_values_in(invalid_cf_resources));

const char* valid_cf_gos[] = {"/collection_factory/valid_collectionfactory.goc"};
INSTANTIATE_TEST_CASE_P(CollectionFactory, ComponentTest, jc_test_values_in(valid_cf_gos));

const char* invalid_cf_gos[] = {"/collection_factory/invalid_collectionfactory.goc"};
INSTANTIATE_TEST_CASE_P(CollectionFactory, ComponentFailTest, jc_test_values_in(invalid_cf_gos));


/* Sprite */

const char* valid_sprite_resources[] = {"/sprite/valid.spritec"};
INSTANTIATE_TEST_CASE_P(Sprite, ResourceTest, jc_test_values_in(valid_sprite_resources));

ResourceFailParams invalid_sprite_resources[] =
{
    {"/sprite/valid.spritec", "/sprite/invalid_animation.spritec"},
};
INSTANTIATE_TEST_CASE_P(Sprite, ResourceFailTest, jc_test_values_in(invalid_sprite_resources));

const char* valid_sprite_gos[] = {"/sprite/valid_sprite.goc"};
INSTANTIATE_TEST_CASE_P(Sprite, ComponentTest, jc_test_values_in(valid_sprite_gos));

const char* invalid_sprite_gos[] = {"/sprite/invalid_sprite.goc"};
INSTANTIATE_TEST_CASE_P(Sprite, ComponentFailTest, jc_test_values_in(invalid_sprite_gos));

/* TileSet */
const char* valid_tileset_resources[] = {"/tile/valid.t.texturesetc"};
INSTANTIATE_TEST_CASE_P(TileSet, ResourceTest, jc_test_values_in(valid_tileset_resources));

/* TileGrid */
const char* valid_tilegrid_resources[] = {"/tile/valid.tilemapc"};
INSTANTIATE_TEST_CASE_P(TileGrid, ResourceTest, jc_test_values_in(valid_tilegrid_resources));

const char* valid_tileset_gos[] = {"/tile/valid_tilegrid.goc", "/tile/valid_tilegrid_collisionobject.goc"};
INSTANTIATE_TEST_CASE_P(TileSet, ComponentTest, jc_test_values_in(valid_tileset_gos));

/* Texture */

const char* valid_texture_resources[] = {"/texture/valid_png.texturec", "/texture/blank_4096_png.texturec"};
INSTANTIATE_TEST_CASE_P(Texture, ResourceTest, jc_test_values_in(valid_texture_resources));

ResourceFailParams invalid_texture_resources[] =
{
    {"/texture/valid_png.texturec", "/texture/missing.texturec"},
};
INSTANTIATE_TEST_CASE_P(Texture, ResourceFailTest, jc_test_values_in(invalid_texture_resources));

/* Test material vertex space component compatibility */

const char* invalid_vertexspace_resources[] =
{
    "/sprite/invalid_vertexspace.spritec",
    "/tile/invalid_vertexspace.tilegridc",
    "/particlefx/invalid_vertexspace.particlefxc",
    "/gui/invalid_vertexspace.guic",
    "/label/invalid_vertexspace.labelc",
};
INSTANTIATE_TEST_CASE_P(InvalidVertexSpace, InvalidVertexSpaceTest, jc_test_values_in(invalid_vertexspace_resources));

/* Get and set resource properties on supported components */

ResourcePropParams res_prop_params[] =
{
    // property, val, val-not-found, val-invalid-ext, component0, ..., componentN
    {"material", "/resource/resource_alt.materialc", "/not_found.materialc", "/resource/res_getset_prop.goc", "label", "model", "gui", "tilemap", 0},
    {"font", "/resource/font.fontc", "/not_found.fontc", "/resource/res_getset_prop.goc", "label", 0},
    {"image", "/resource/tileset.t.texturesetc", "", "/resource/res_getset_prop.goc", "sprite", 0},
    {"texture0", "/resource/tile_mario_tileset.texturec", "/not_found.texturec", "/resource/res_getset_prop.goc", "model", 0},
    {"texture1", "/resource/tile_mario_tileset.texturec", "/not_found.texturec", "/resource/res_getset_prop.goc", "model", 0},
    {"tile_source", "/resource/tileset.t.texturesetc", "", "/resource/res_getset_prop.goc", "tilemap", 0},
};

INSTANTIATE_TEST_CASE_P(ResourceProperty, ResourcePropTest, jc_test_values_in(res_prop_params));

/* Validate default and dynamic gameobject factories */

FactoryTestParams factory_testparams [] =
{
    {"/factory/dynamic_factory_test.goc", 0, true, true},
    {"/factory/dynamic_factory_test.goc", 0, true, false},
    {"/factory/factory_test.goc", 0, false, true},
    {"/factory/factory_test.goc", 0, false, false},
    {"/factory/dynamic_factory_test.goc", "/factory/empty.goc", true, true},
    {"/factory/dynamic_factory_test.goc", "/factory/empty.goc", true, false},
    {"/factory/factory_test.goc", "/factory/empty.goc", false, true},
    {"/factory/factory_test.goc", "/factory/empty.goc", false, false},
    {"/factory/dynamic_factory_test.goc", "/factory/dynamic_prototype_sprite.goc", true, true},
    {"/factory/dynamic_factory_test.goc", "/factory/dynamic_prototype_sprite.goc", true, false},
    {"/factory/factory_test.goc", "/factory/dynamic_prototype_sprite.goc", false, true},
    {"/factory/factory_test.goc", "/factory/dynamic_prototype_sprite.goc", false, false},
};
INSTANTIATE_TEST_CASE_P(Factory, FactoryTest, jc_test_values_in(factory_testparams));

FactoryTestParams factory_recursive_testparams [] =
{
    {"/factory/dynamic_factory_test.goc", 0, true, true},
    {"/factory/dynamic_factory_test.goc", 0, true, false},
    {"/factory/factory_test.goc", 0, false, true},
    {"/factory/factory_test.goc", 0, false, false},
};
INSTANTIATE_TEST_CASE_P(FactoryRecursivePrototype, FactoryRecursivePrototypeTest, jc_test_values_in(factory_recursive_testparams));

/* Validate default and dynamic collection factories */

CollectionFactoryTestParams collection_factory_testparams [] =
{
    {"/collection_factory/dynamic_collectionfactory_test.goc", 0, true, true},
    {"/collection_factory/dynamic_collectionfactory_test.goc", 0, true, false},
    {"/collection_factory/collectionfactory_test.goc", 0, false, true},
    {"/collection_factory/collectionfactory_test.goc", 0, false, false},
    {"/collection_factory/dynamic_collectionfactory_test.goc", "/collection_factory/dynamic_prototype.collectionc", true, true},
    {"/collection_factory/dynamic_collectionfactory_test.goc", "/collection_factory/dynamic_prototype.collectionc", true, false},
    {"/collection_factory/collectionfactory_test.goc", "/collection_factory/dynamic_prototype.collectionc", false, true},
    {"/collection_factory/collectionfactory_test.goc", "/collection_factory/dynamic_prototype.collectionc", false, false},
};
INSTANTIATE_TEST_CASE_P(CollectionFactory, CollectionFactoryTest, jc_test_values_in(collection_factory_testparams));

CollectionFactoryTestParams collection_factory_recursive_testparams [] =
{
    {"/collection_factory/dynamic_collectionfactory_test.goc", 0, true, true},
    {"/collection_factory/dynamic_collectionfactory_test.goc", 0, true, false},
    {"/collection_factory/collectionfactory_test.goc", 0, false, true},
    {"/collection_factory/collectionfactory_test.goc", 0, false, false},
};
INSTANTIATE_TEST_CASE_P(CollectionFactoryRecursivePrototype, CollectionFactoryRecursivePrototypeTest, jc_test_values_in(collection_factory_recursive_testparams));

/* Validate draw count for different GOs */

DrawCountParams draw_count_params[] =
{
    {"/gui/draw_count_test.goc", 1},
    {"/gui/draw_count_test2.goc", 1},
    {"/gui/draw_count_empty_text_test.goc", 0},
};
INSTANTIATE_TEST_CASE_P(DrawCount, DrawCountTest, jc_test_values_in(draw_count_params));


// Uses a single-threaded job context so asynchronous upload work advances only
// when the test services it. The mutation result independently controls publication.
class DirectResourceMutationTest : public ResourceFolderTest
{
    protected:
    dmGameSystem::ScriptLibContext m_ScriptLibContext;
    void*                          m_ResourceToRelease;
    dmResource::Result             m_MutationResult;
    uint32_t                       m_BeginCount;
    uint32_t                       m_EndCount;
    uint32_t                       m_ReloadCount;
    uint32_t                       m_MutationDepth;

    static dmResource::Result BeginMutation(void* context)
    {
        DirectResourceMutationTest* test = (DirectResourceMutationTest*)context;
        ++test->m_BeginCount;
        if (test->m_MutationResult == dmResource::RESULT_OK)
        {
            ++test->m_MutationDepth;
            if (test->m_ResourceToRelease)
            {
                dmResource::Release(test->m_Factory, test->m_ResourceToRelease);
                test->m_ResourceToRelease = 0;
            }
        }

        return test->m_MutationResult;
    }

    static void EndMutation(void* context)
    {
        DirectResourceMutationTest* test = (DirectResourceMutationTest*)context;
        EXPECT_GT(test->m_MutationDepth, 0u);
        --test->m_MutationDepth;
        ++test->m_EndCount;
    }

    static void Reloaded(const dmResource::ResourceReloadedParams* params)
    {
        DirectResourceMutationTest* test = (DirectResourceMutationTest*)params->m_UserData;
        EXPECT_EQ(1u, test->m_MutationDepth);
        ++test->m_ReloadCount;
    }

    static void ServiceJobs(void* context)
    {
        DirectResourceMutationTest* test = (DirectResourceMutationTest*)context;
        JobSystemUpdate(test->m_JobContext, 1000000);
    }

    void ConfigureFactoryParams(dmResource::NewFactoryParams* params) override
    {
        params->m_BeginMutation = BeginMutation;
        params->m_EndMutation = EndMutation;
        params->m_MutationContext = this;
    }

    void ConfigureJobSystemParams(JobSystemCreateParams* params) override
    {
        params->m_ThreadCount = 0;
    }

    void SetUp() override
    {
        m_MutationResult = dmResource::RESULT_OK;
        m_ResourceToRelease = 0;
        m_BeginCount = 0;
        m_EndCount = 0;
        m_ReloadCount = 0;
        m_MutationDepth = 0;
        ResourceFolderTest::SetUp();
        dmResource::SetFactoryService(m_Factory, ServiceJobs, this);

        m_ScriptLibContext.m_Factory = m_Factory;
        m_ScriptLibContext.m_Register = m_Register;
        m_ScriptLibContext.m_LuaState = dmScript::GetLuaState(m_ScriptContext);
        m_ScriptLibContext.m_GraphicsContext = m_GraphicsContext;
        m_ScriptLibContext.m_ScriptContext = m_ScriptContext;
        m_ScriptLibContext.m_JobContext = m_JobContext;
        ASSERT_TRUE(dmGameSystem::InitializeScriptLibs(m_ScriptLibContext));
        dmResource::RegisterResourceReloadedCallback(m_Factory, Reloaded, this);

        const char* source = "function init(self) end";
        dmLuaDDF::LuaModule script = {};
        script.m_Source.m_Script.m_Data = (uint8_t*)source;
        script.m_Source.m_Script.m_Count = strlen(source);
        script.m_Source.m_Filename = "/mutation.script";
        dmArray<uint8_t> script_bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&script, dmLuaDDF::LuaModule::m_DDFDescriptor, script_bytes));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, "/mutation.scriptc", script_bytes.Size(), script_bytes.Begin()));

        dmGameObjectDDF::ComponentDesc component = {};
        component.m_Id = "script";
        component.m_Component = "/mutation.scriptc";
        component.m_Rotation = Quat::identity();
        component.m_Scale = Vector3(1.0f);
        dmGameObjectDDF::PrototypeDesc prototype = {};
        prototype.m_Components.m_Data = &component;
        prototype.m_Components.m_Count = 1;
        dmArray<uint8_t> prototype_bytes;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&prototype, dmGameObjectDDF::PrototypeDesc::m_DDFDescriptor, prototype_bytes));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, "/mutation.goc", prototype_bytes.Size(), prototype_bytes.Begin()));
        ASSERT_NE((dmGameObject::HInstance)0, dmGameObject::New(m_Collection, "/mutation.goc"));
        ASSERT_TRUE(dmGameObject::Init(m_Collection));

        uint32_t type = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("scriptc"));
        dmGameObject::CompScriptWorld* world = (dmGameObject::CompScriptWorld*)dmGameObject::GetWorld(m_Collection, type);
        lua_rawgeti(m_ScriptLibContext.m_LuaState, LUA_REGISTRYINDEX, world->m_Instances[0]->m_InstanceReference);
        dmScript::SetInstance(m_ScriptLibContext.m_LuaState);
    }

    void TearDown() override
    {
        lua_pushnil(m_ScriptLibContext.m_LuaState);
        dmScript::SetInstance(m_ScriptLibContext.m_LuaState);
        dmGameSystem::FinalizeScriptLibs(m_ScriptLibContext);
        EXPECT_EQ(0u, m_MutationDepth);
        ResourceFolderTest::TearDown();
    }

    void CreateAsyncTexture(bool delayed)
    {
        dmGraphics::TestSetAsyncTextureLoad(m_GraphicsContext, delayed);
        ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                              "mutation_callbacks = 0\n"
                              "upload_buffer = buffer.create(4, {{name=hash('rgba'), type=buffer.VALUE_TYPE_UINT8, count=4}})\n"
                              "local pixels = buffer.get_stream(upload_buffer, 'rgba')\n"
                              "for i=1,16 do pixels[i] = 37 end\n"
                              "mutation_path = resource.create_texture_async('/mutation.texturec',\n"
                              "    {width=2, height=2, type=graphics.TEXTURE_TYPE_2D, format=graphics.TEXTURE_FORMAT_RGBA}, upload_buffer,\n"
                              "    function(self, id, result)\n"
                              "        mutation_callbacks = mutation_callbacks + 1\n"
                              "        assert(result.path == mutation_path and result.error == nil)\n"
                              "        mutation_width = resource.get_texture_info(result.path).width\n"
                              "    end)\n"));
    }

};

// Direct CPU-buffer updates must not destroy or overwrite a buffer while captured readers hold it.
TEST_F(DirectResourceMutationTest, BufferMutationRespectsGuardAndClosesOnError)
{
    dmGameSystem::BufferResource* resource;
    uint8_t bytes[sizeof(PACKED_BUFFER)];
    memcpy(bytes, PACKED_BUFFER, sizeof(bytes));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/mutation.bufferc", bytes, sizeof(bytes), (void**)&resource));
    dmBuffer::HBuffer previous = resource->m_Buffer;
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "replacement = buffer.create(2, {{name=hash('replacement'), type=buffer.VALUE_TYPE_UINT8, count=1}})\n"));

    m_MutationResult = dmResource::RESULT_NOT_SUPPORTED;
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "assert(not pcall(resource.set_buffer, '/mutation.bufferc', replacement))\n"));
    ASSERT_EQ(previous, resource->m_Buffer);
    ASSERT_EQ(1u, resource->m_ElementCount);
    ASSERT_EQ(1u, m_BeginCount);
    ASSERT_EQ(0u, m_EndCount);

    m_MutationResult = dmResource::RESULT_OK;
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "resource.set_buffer('/mutation.bufferc', replacement)\n"));
    ASSERT_NE(previous, resource->m_Buffer);
    ASSERT_EQ(2u, resource->m_ElementCount);
    ASSERT_EQ(1u, m_EndCount);
    ASSERT_GT(resource->m_Version, 0u);

    // Equal element counts take the copy path; incompatible stream layouts fail inside the scope.
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "local incompatible = buffer.create(2, {{name=hash('other'), type=buffer.VALUE_TYPE_FLOAT32, count=1}})\n"
                          "assert(not pcall(resource.set_buffer, '/mutation.bufferc', incompatible))\n"));
    ASSERT_EQ(2u, m_EndCount);
    ASSERT_EQ(0u, m_MutationDepth);
    dmResource::Release(m_Factory, resource);
}

// Retiring a frame's last reference cannot destroy the destination halfway through a direct mutation.
TEST_F(DirectResourceMutationTest, BufferMutationRetainsDestinationWhileReadersRetire)
{
    uint8_t bytes[sizeof(PACKED_BUFFER)];
    memcpy(bytes, PACKED_BUFFER, sizeof(bytes));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/mutation.bufferc", bytes, sizeof(bytes), &m_ResourceToRelease));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "local replacement = buffer.create(2, {{name=hash('replacement'), type=buffer.VALUE_TYPE_UINT8, count=1}})\n"
                          "resource.set_buffer('/mutation.bufferc', replacement)\n"));
    ASSERT_EQ((void*)0, m_ResourceToRelease);
    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/mutation.bufferc")));
    ASSERT_EQ(1u, m_BeginCount);
    ASSERT_EQ(1u, m_EndCount);
}

// Completed uploads retry publication at a later service turn, retain their resource, and own immutable pixels.
TEST_F(DirectResourceMutationTest, AsyncTextureDefersPublicationAndCopiesPixels)
{
    CreateAsyncTexture(true);
    HResourceDescriptor descriptor = dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec"));
    ASSERT_NE((HResourceDescriptor)0, descriptor);
    dmGameSystem::TextureResource* resource = (dmGameSystem::TextureResource*)dmResource::GetResource(descriptor);
    dmGraphics::HTexture previous = resource->m_Texture;
    ASSERT_EQ(2u, dmResource::GetRefCount(m_Factory, resource));
    ASSERT_EQ(1u, dmGraphics::GetTextureWidth(m_GraphicsContext, previous));

    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "local pixels = buffer.get_stream(upload_buffer, 'rgba')\n"
                          "for i=1,16 do pixels[i] = 99 end\n"
                          "upload_buffer = nil; collectgarbage('collect')\n"));
    JobSystemUpdate(m_JobContext, 1000000);

    m_MutationResult = dmResource::RESULT_NOT_SUPPORTED;
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_EQ(previous, resource->m_Texture);
    ASSERT_EQ(0u, m_ReloadCount);
    ASSERT_EQ(0u, m_EndCount);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));

    m_MutationResult = dmResource::RESULT_OK;
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_NE(previous, resource->m_Texture);
    ASSERT_EQ(1u, m_ReloadCount);
    ASSERT_EQ(1u, m_EndCount);
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, resource));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 1 and mutation_width == 2)"));
    void* bytes;
    ASSERT_EQ(dmGraphics::HANDLE_RESULT_OK, dmGraphics::GetTextureHandle(resource->m_Texture, &bytes));
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_EQ(37u, ((uint8_t*)bytes)[i]);
    }

    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 1)"));
}

// A completion callback can release its published texture and immediately reuse the same path.
TEST_F(DirectResourceMutationTest, AsyncTextureCallbackReusesReleasedPath)
{
    dmGraphics::TestSetAsyncTextureLoad(m_GraphicsContext, false);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "local path = '/reuse.texturec'\n"
                          "local params = {width=2, height=2, type=graphics.TEXTURE_TYPE_2D, format=graphics.TEXTURE_FORMAT_RGBA}\n"
                          "local pixels = buffer.create(4, {{name=hash('rgba'), type=buffer.VALUE_TYPE_UINT8, count=4}})\n"
                          "callbacks = 0\n"
                          "local function complete(self, id, result)\n"
                          "    assert(result.path == hash(path) and resource.get_texture_info(result.path).width == 2)\n"
                          "    resource.release(result.path)\n"
                          "    callbacks = callbacks + 1\n"
                          "    if callbacks == 1 then resource.create_texture_async(path, params, pixels, complete) end\n"
                          "end\n"
                          "resource.create_texture_async(path, params, pixels, complete)"));
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(callbacks == 2)"));
    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/reuse.texturec")));
}

// Releasing the collection's dynamic reference cannot delete a resource still owned by an upload request.
TEST_F(DirectResourceMutationTest, AsyncTextureSurvivesDynamicRelease)
{
    CreateAsyncTexture(false);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "resource.release(mutation_path)"));
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, dmHashString64("/mutation.texturec")));
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 1 and mutation_width == 2)"));
    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec")));
}

// A permanent publication failure keeps the placeholder usable without calling the success callback.
TEST_F(DirectResourceMutationTest, AsyncTexturePublicationFailureKeepsPrevious)
{
    CreateAsyncTexture(false);
    HResourceDescriptor descriptor = dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec"));
    dmGameSystem::TextureResource* resource = (dmGameSystem::TextureResource*)dmResource::GetResource(descriptor);
    dmGraphics::HTexture previous = resource->m_Texture;
    m_MutationResult = dmResource::RESULT_FORMAT_ERROR;
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_EQ(previous, resource->m_Texture);
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, resource));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    ASSERT_EQ(1u, m_BeginCount);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));
}

// Finalization immediately frees an uploaded request that has not yet published its texture.
TEST_F(DirectResourceMutationTest, AsyncTextureFinalizeAfterUploadCompletion)
{
    uint32_t assets = dmGraphics::TestGetAssetCount(m_GraphicsContext);
    int lua_refs = dmScript::GetLuaRefCount();
    CreateAsyncTexture(false);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "resource.release(mutation_path); upload_buffer = nil; collectgarbage('collect')"));

    dmGameSystem::ScriptResourceFinalize(m_ScriptLibContext);
    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);

    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec")));
    ASSERT_EQ(assets, dmGraphics::TestGetAssetCount(m_GraphicsContext));
    ASSERT_EQ(lua_refs, dmScript::GetLuaRefCount());
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));
    ASSERT_EQ(0u, m_BeginCount);
}

// A transcode failure frees the request, callback and placeholder without waiting for an upload callback.
TEST_F(DirectResourceMutationTest, AsyncTextureTranscodeFailureCleansUpBeforeUpload)
{
    uint32_t assets = dmGraphics::TestGetAssetCount(m_GraphicsContext);
    int lua_refs = dmScript::GetLuaRefCount();
    dmGraphics::TestSetAsyncTextureLoad(m_GraphicsContext, true);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "mutation_callbacks = 0\n"
                          "local invalid_basis = buffer.create(16, {{name=hash('data'), type=buffer.VALUE_TYPE_UINT8, count=1}})\n"
                          "local bytes = buffer.get_stream(invalid_basis, 'data')\n"
                          "for i=1,16 do bytes[i] = 0 end\n"
                          "local ok, err = pcall(resource.create_texture_async, '/mutation.texturec',\n"
                          "    {width=2, height=2, type=graphics.TEXTURE_TYPE_2D, format=graphics.TEXTURE_FORMAT_RGBA,\n"
                          "     compression_type=graphics.COMPRESSION_TYPE_BASIS_UASTC}, invalid_basis,\n"
                          "    function(self, id, result) mutation_callbacks = mutation_callbacks + 1 end)\n"
                          "assert(not ok and string.find(err, 'Unable to transcode texture data'))\n"));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "collectgarbage('collect')"));

    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec")));
    ASSERT_EQ(lua_refs, dmScript::GetLuaRefCount());

    dmGameSystem::ScriptResourceUpdate(m_ScriptLibContext);
    dmGameSystem::ScriptResourceFinalize(m_ScriptLibContext);
    // The null adapter also queues texture deletion on the job system.
    JobSystemUpdate(m_JobContext, 1000000);
    ASSERT_EQ(assets, dmGraphics::TestGetAssetCount(m_GraphicsContext));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));
    ASSERT_EQ(0u, m_BeginCount);
}

// Finalization cancels unpublished uploads without waiting or leaving callbacks that access Lua/factory state.
TEST_F(DirectResourceMutationTest, AsyncTextureFinalizeBeforeUploadCompletion)
{
    uint32_t assets = dmGraphics::TestGetAssetCount(m_GraphicsContext);
    CreateAsyncTexture(true);
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState,
                          "resource.release(mutation_path); upload_buffer = nil; collectgarbage('collect')"));
    dmGameSystem::ScriptResourceFinalize(m_ScriptLibContext);
    ASSERT_EQ((HResourceDescriptor)0, dmResource::FindByHash(m_Factory, dmHashString64("/mutation.texturec")));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));

    JobSystemUpdate(m_JobContext, 1000000);
    dmGraphics::BeginFrame(m_GraphicsContext);
    dmGraphics::Flip(m_GraphicsContext);
    JobSystemUpdate(m_JobContext, 1000000);
    ASSERT_EQ(assets, dmGraphics::TestGetAssetCount(m_GraphicsContext));
    ASSERT_TRUE(RunString(m_ScriptLibContext.m_LuaState, "assert(mutation_callbacks == 0)"));
    ASSERT_EQ(0u, m_BeginCount);
}

// Spawn and run the script attached to these game objects

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();

    dmLog::LogParams params;
    dmLog::LogInitialize(&params);

    dmHashEnableReverseHash(true);
    // Enable message descriptor translation when sending messages
    dmDDF::RegisterAllTypes();

    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    dmLog::LogFinalize();
    return result;
}
