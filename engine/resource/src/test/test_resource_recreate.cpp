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

// Focused, self-contained coverage for the production-safe recreation path added for the
// graphics context-restore feature: dmResource::RecreateResource() addresses a loaded resource
// by its content hash, reuses the existing resource handle, and (unlike ReloadResource) does NOT
// invoke ResourceReloadedCallbacks. It also exercises dmResource::GetResourceTypeExtensionHash(),
// which render.cpp uses to bucket GPU-backed resources.
//
// Kept apart from test_resource.cpp because that suite depends on generated DDF/embedded archives
// and is not (yet) part of the CMake build; this test only needs the file provider and raw bytes.

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/sys.h>
#include <dlib/testutil.h>
#include <dlib/time.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include "../resource.h"
#include "../resource_private.h"

#if defined(DM_PLATFORM_VENDOR)
    #define TMP_DIR ""
    #define MOUNT_DIR "file:"
#else
    #define TMP_DIR "."
    #define MOUNT_DIR "."
#endif

// Resource type backed by a single int parsed from the file's ascii bytes. Copied from
// test_resource.cpp's recreate helpers so this test can build independently.
static dmResource::Result RecreateResourceCreate(const dmResource::ResourceCreateParams* params)
{
    const int TMP_BUFFER_SIZE = 64;
    char tmp[TMP_BUFFER_SIZE];
    uint32_t data_size = params->m_BufferSize;
    if (data_size < TMP_BUFFER_SIZE) {
        memcpy(tmp, params->m_Buffer, data_size);
        tmp[data_size] = '\0';
        int* recreate_resource = new int(atoi(tmp));
        ResourceDescriptorSetResource(params->m_Resource, recreate_resource);
        return dmResource::RESULT_OK;
    } else {
        return dmResource::RESULT_OUT_OF_MEMORY;
    }
}

static dmResource::Result RecreateResourceDestroy(const dmResource::ResourceDestroyParams* params)
{
    int* recreate_resource = (int*) ResourceDescriptorGetResource(params->m_Resource);
    delete recreate_resource;
    return dmResource::RESULT_OK;
}

static dmResource::Result RecreateResourceRecreate(const dmResource::ResourceRecreateParams* params)
{
    int* recreate_resource = (int*) ResourceDescriptorGetResource(params->m_Resource);
    assert(recreate_resource);
    int* old_resource = new int();
    *old_resource = *recreate_resource;

    ResourceDescriptorSetPrevResource(params->m_Resource, old_resource);

    const int TMP_BUFFER_SIZE = 64;
    char tmp[TMP_BUFFER_SIZE];
    uint32_t data_size = params->m_BufferSize;
    if (data_size < TMP_BUFFER_SIZE) {
        memcpy(tmp, params->m_Buffer, data_size);
        tmp[data_size] = '\0';
        *recreate_resource = atoi(tmp);
        return dmResource::RESULT_OK;
    } else {
        return dmResource::RESULT_OUT_OF_MEMORY;
    }
}

struct ReloadData
{
    ReloadData(): m_Old(0), m_New(0) {}
    int m_Old;
    int m_New;
};

static void ResourceReloadedCallback(const dmResource::ResourceReloadedParams* params)
{
    ReloadData* data = (ReloadData*) params->m_UserData;
    data->m_Old = *((int*) ResourceDescriptorGetPrevResource(params->m_Resource));
    data->m_New = *((int*) ResourceDescriptorGetResource(params->m_Resource));
}

static bool CaptureResourceHash(const dmResource::IteratorResource& resource, void* user_ctx)
{
    *(dmhash_t*) user_ctx = resource.m_Id; // only one resource is loaded in the test below
    return true;
}

TEST(RecreateByHashTest, RecreateByHash)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT; // gives a reliable file lookup for this test
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);

    // A reloaded callback that we expect RecreateResource to leave untouched.
    ReloadData reload_data;
    reload_data.m_Old = -1;
    reload_data.m_New = -1;
    dmResource::RegisterResourceReloadedCallback(factory, ResourceReloadedCallback, &reload_data);

    dmResource::Result e = dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecreateResourceRecreate);
    ASSERT_EQ(dmResource::RESULT_OK, e);

    const char* resource_name = "/__testrecreatebyhash__.foo";
    char host_name[512];
    const char* path = dmTestUtil::MakeHostPathf(host_name, sizeof(host_name), "%s/%s", TMP_DIR, resource_name);

    FILE* f = fopen(path, "wb");
    ASSERT_NE((FILE*) 0, f);
    fprintf(f, "123");
    fclose(f);

    int* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, resource_name, (void**) &resource));
    ASSERT_EQ(123, *resource);

    // Obtain the resource's content hash via the same iteration the reload driver uses.
    dmhash_t name_hash = 0;
    dmResource::IterateResources(factory, CaptureResourceHash, &name_hash);
    ASSERT_NE((dmhash_t) 0, name_hash);

    // The type is reported by its extension hash (used to bucket GPU-backed resources).
    ASSERT_EQ(dmHashString64("foo"), dmResource::GetResourceTypeExtensionHash(factory, name_hash));

    // Change the bytes, then recreate by hash. The same resource handle (pointer) is reused.
    f = fopen(path, "wb");
    ASSERT_NE((FILE*) 0, f);
    fprintf(f, "456");
    fclose(f);

    int* resource_before = resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RecreateResource(factory, name_hash));
    ASSERT_EQ(456, *resource);
    ASSERT_EQ(resource_before, resource);

    // RecreateResource must NOT invoke ResourceReloadedCallbacks (they are absent in release builds).
    ASSERT_EQ(-1, reload_data.m_Old);
    ASSERT_EQ(-1, reload_data.m_New);

    // Unknown hash -> not found; type hash of an unknown resource -> 0.
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::RecreateResource(factory, dmHashString64("does/not/exist")));
    ASSERT_EQ((dmhash_t) 0, dmResource::GetResourceTypeExtensionHash(factory, dmHashString64("does/not/exist")));

    // A file-backed resource is not flagged as memory-created; neither is an unknown hash.
    ASSERT_FALSE(dmResource::IsResourceCreatedFromMemory(factory, name_hash));
    ASSERT_FALSE(dmResource::IsResourceCreatedFromMemory(factory, dmHashString64("does/not/exist")));

    // Types take part in the context-restore worklist only after opting in with
    // ResourceTypeSetGraphicsRestoreOrder (the mechanism extensions use for their own types).
    uint8_t restore_order = 0xFF;
    ASSERT_FALSE(dmResource::GetResourceTypeGraphicsRestoreOrder(factory, name_hash, &restore_order));
    HResourceType foo_type;
    ASSERT_EQ(RESOURCE_RESULT_OK, ResourceGetTypeFromExtension(factory, "foo", &foo_type));
    ResourceTypeSetGraphicsRestoreOrder(foo_type, RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);
    ASSERT_TRUE(dmResource::GetResourceTypeGraphicsRestoreOrder(factory, name_hash, &restore_order));
    ASSERT_EQ((uint8_t) RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS, restore_order);
    ASSERT_FALSE(dmResource::GetResourceTypeGraphicsRestoreOrder(factory, dmHashString64("does/not/exist"), &restore_order));

    // A resource created directly from an in-memory buffer IS flagged: it has no byte source in
    // any mount, so the reload worklist must skip it (recreate-by-hash can never succeed).
    const char* memory_resource_name = "/__testcreatedfrommemory__.foo";
    const char* memory_bytes = "789";
    int* memory_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(factory, memory_resource_name, (void*) memory_bytes, strlen(memory_bytes), (void**) &memory_resource));
    ASSERT_EQ(789, *memory_resource);
    dmhash_t memory_name_hash = dmHashString64(memory_resource_name);
    ASSERT_TRUE(dmResource::IsResourceCreatedFromMemory(factory, memory_name_hash));
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, dmResource::RecreateResource(factory, memory_name_hash));

    dmSys::Unlink(path);
    dmResource::UnregisterResourceReloadedCallback(factory, ResourceReloadedCallback, &reload_data);
    dmResource::Release(factory, memory_resource);
    dmResource::Release(factory, resource);
    dmResource::DeleteFactory(factory);
}

static void WriteResourceFile(const char* path, const char* content)
{
    FILE* f = fopen(path, "wb");
    ASSERT_NE((FILE*) 0, f);
    fprintf(f, "%s", content);
    fclose(f);
}

// A file mount reads by path. Verifies that a context restore finds the path of a loaded resource without the
// reload filename table and the reverse hashes, as in release builds. Guards against restored resources
// being looked up as "<unknown>" and skipped as missing from the mounts.
TEST(RecreateByHashTest, RecreateFindsPathWithoutFilenameTable)
{
    dmHashEnableReverseHash(false);
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    params.m_Flags = 0;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecreateResourceRecreate));

    const char* resource_name = "/__testrecreatepath__.foo";
    char host_name[512];
    const char* path = dmTestUtil::MakeHostPathf(host_name, sizeof(host_name), "%s/%s", TMP_DIR, resource_name);
    WriteResourceFile(path, "123");

    int* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, resource_name, (void**) &resource));
    const dmhash_t name_hash = dmHashString64(resource_name);
    char loaded_path[dmResource::RESOURCE_PATH_MAX];
    ASSERT_TRUE(dmResource::GetLoadedResourcePath(factory, name_hash, loaded_path, sizeof(loaded_path)));
    ASSERT_STREQ(resource_name, loaded_path);

    WriteResourceFile(path, "456");
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RecreateResource(factory, name_hash));
    ASSERT_EQ(456, *resource);

    ASSERT_FALSE(dmResource::GetLoadedResourcePath(factory, dmHashString64("/does/not/exist"), loaded_path, sizeof(loaded_path)));

    dmSys::Unlink(path);
    dmResource::Release(factory, resource);
    dmResource::DeleteFactory(factory);
    dmHashEnableReverseHash(true);
}

static const char* PRELOAD_CHILD_NAME = "/__testpreloadchild__.pch";
static const char* PRELOAD_PARENT_NAME = "/__testpreloadparent__.ppa";
static const char* RESTORE_CHILD_NAME = "/__testrestorechild__.chi";
static const char* RESTORE_PARENT_NAME = "/__testrestoreparent__.par";
static dmResource::Result g_ChildGetParentResult = dmResource::RESULT_OK;

struct RestoreParent
{
    void* m_Child;
};

static dmResource::Result CreateParent(const dmResource::ResourceCreateParams* params, const char* child_name)
{
    void* child = 0;
    dmResource::Result r = dmResource::Get(params->m_Factory, child_name, &child);
    if (r == dmResource::RESULT_OK)
    {
        RestoreParent* parent = new RestoreParent();
        parent->m_Child = child;
        ResourceDescriptorSetResource(params->m_Resource, parent);
    }
    return r;
}

static dmResource::Result RestoreParentCreate(const dmResource::ResourceCreateParams* params)
{
    return CreateParent(params, RESTORE_CHILD_NAME);
}

static dmResource::Result PreloadParentCreate(const dmResource::ResourceCreateParams* params)
{
    return CreateParent(params, PRELOAD_CHILD_NAME);
}

static dmResource::Result RestoreParentDestroy(const dmResource::ResourceDestroyParams* params)
{
    RestoreParent* parent = (RestoreParent*) ResourceDescriptorGetResource(params->m_Resource);
    dmResource::Release(params->m_Factory, parent->m_Child);
    delete parent;
    return dmResource::RESULT_OK;
}

// Restored in place, keeping the reference to the child, as the mesh and font types do
static dmResource::Result RestoreParentRecreate(const dmResource::ResourceRecreateParams* params)
{
    return params->m_IsContextRestore ? dmResource::RESULT_OK : dmResource::RESULT_NOT_SUPPORTED;
}

static dmResource::Result RestoreChildRecreate(const dmResource::ResourceRecreateParams* params)
{
    void* parent = 0;
    g_ChildGetParentResult = dmResource::Get(params->m_Factory, RESTORE_PARENT_NAME, &parent);
    if (g_ChildGetParentResult == dmResource::RESULT_OK)
    {
        dmResource::Release(params->m_Factory, parent);
    }
    return RecreateResourceRecreate(params);
}

// A context restore keeps the resource and the references it holds, so the loader must keep its dependencies.
// The dependency is observed through loop detection: the child can't take its parent while the parent depends
// on it. Guards against a restore dropping the dependencies of resources restored in place, after which the
// loader no longer propagated the failures and readiness of their dependencies.
TEST(RecreateByHashTest, RestoreKeepsDependencies)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "chi", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RestoreChildRecreate));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "par", 0, 0, &RestoreParentCreate, 0, &RestoreParentDestroy, &RestoreParentRecreate));

    char child_host_name[512];
    char parent_host_name[512];
    const char* child_path = dmTestUtil::MakeHostPathf(child_host_name, sizeof(child_host_name), "%s/%s", TMP_DIR, RESTORE_CHILD_NAME);
    const char* parent_path = dmTestUtil::MakeHostPathf(parent_host_name, sizeof(parent_host_name), "%s/%s", TMP_DIR, RESTORE_PARENT_NAME);
    WriteResourceFile(child_path, "1");
    WriteResourceFile(parent_path, "0");

    void* parent = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, RESTORE_PARENT_NAME, &parent));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RecreateResource(factory, dmHashString64(RESTORE_PARENT_NAME)));

    g_ChildGetParentResult = dmResource::RESULT_OK;
    dmResource::ReloadResource(factory, RESTORE_CHILD_NAME, 0);
    ASSERT_EQ(dmResource::RESULT_RESOURCE_LOOP_ERROR, g_ChildGetParentResult);

    dmSys::Unlink(child_path);
    dmSys::Unlink(parent_path);
    dmResource::Release(factory, parent);
    dmResource::DeleteFactory(factory);
}

static bool g_FailChildPostCreate = false;
static uint32_t g_ChildPostCreateCount = 0;

static dmResource::Result PreloadChildPostCreate(const dmResource::ResourcePostCreateParams* params)
{
    ++g_ChildPostCreateCount;
    return g_FailChildPostCreate ? dmResource::RESULT_INVALID_DATA : dmResource::RESULT_PENDING;
}

static dmResource::Result PreloadParentPreload(const dmResource::ResourcePreloadParams* params)
{
    ResourcePreloadHint(params->m_HintInfo, PRELOAD_CHILD_NAME);
    return dmResource::RESULT_OK;
}

// A context restore runs while a load is in flight, after the parent is created
// and before its child finishes PostCreate. Verifies that the child's failure still fails the load. Guards against
// the restore dropping the parent's dependencies, after which the load reported success.
TEST(RecreateByHashTest, RestoreDuringPreloadKeepsChildFailure)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "pch", 0, 0, &RecreateResourceCreate, &PreloadChildPostCreate, &RecreateResourceDestroy, &RecreateResourceRecreate));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "ppa", 0, &PreloadParentPreload, &PreloadParentCreate, 0, &RestoreParentDestroy, &RestoreParentRecreate));

    char child_host_name[512];
    char parent_host_name[512];
    const char* child_path = dmTestUtil::MakeHostPathf(child_host_name, sizeof(child_host_name), "%s/%s", TMP_DIR, PRELOAD_CHILD_NAME);
    const char* parent_path = dmTestUtil::MakeHostPathf(parent_host_name, sizeof(parent_host_name), "%s/%s", TMP_DIR, PRELOAD_PARENT_NAME);
    WriteResourceFile(child_path, "1");
    WriteResourceFile(parent_path, "0");

    g_FailChildPostCreate = false;
    g_ChildPostCreateCount = 0;
    dmResource::HPreloader preloader = dmResource::NewPreloader(factory, PRELOAD_PARENT_NAME);
    dmResource::Result r = dmResource::RESULT_PENDING;
    const dmhash_t parent_hash = dmHashString64(PRELOAD_PARENT_NAME);
    // The files are loaded on another thread, so wait by time rather than by update count
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (r == dmResource::RESULT_PENDING
            && (dmResource::GetResourceTypeExtensionHash(factory, parent_hash) == 0 || g_ChildPostCreateCount == 0)
            && dmTime::GetMonotonicTime() < deadline)
    {
        r = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    }
    ASSERT_EQ(dmResource::RESULT_PENDING, r);
    ASSERT_NE((dmhash_t) 0, dmResource::GetResourceTypeExtensionHash(factory, parent_hash));
    ASSERT_LT(0u, g_ChildPostCreateCount);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RecreateResource(factory, parent_hash));
    g_FailChildPostCreate = true;
    deadline = dmTime::GetMonotonicTime() + 5000000;
    while (r == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
    {
        r = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    }
    ASSERT_EQ(dmResource::RESULT_INVALID_DATA, r);
    dmResource::DeletePreloader(preloader);

    dmSys::Unlink(child_path);
    dmSys::Unlink(parent_path);
    dmResource::DeleteFactory(factory);
}

// Force-links and registers the resource providers referenced via exported symbols (the file
// provider here), mirroring the other resource provider tests.
extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    dmHashEnableReverseHash(true);
    dmLog::LogParams logparams;
    dmLog::LogInitialize(&logparams);

    jc_test_init(&argc, argv);
    int result = jc_test_run_all();

    dmLog::LogFinalize();
    return result;
}
