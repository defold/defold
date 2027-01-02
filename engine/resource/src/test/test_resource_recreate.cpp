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

// Focused, self-contained coverage for the jobs that restore the GPU data of loaded resources after a graphics
// context restore (dmResource::ReloadResourcesWithFlag).
//
// Kept apart from test_resource.cpp because that suite depends on generated DDF/embedded archives
// and is not (yet) part of the CMake build; this test only needs the file provider and raw bytes.

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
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

static void WriteResourceFile(const char* path, const char* content)
{
    FILE* f = fopen(path, "wb");
    ASSERT_NE((FILE*) 0, f);
    fprintf(f, "%s", content);
    fclose(f);
}

static void EnableGraphicsRestore(dmResource::HFactory factory, const char* extension, ResourceGraphicsRestoreOrder order)
{
    HResourceType type;
    ASSERT_EQ(RESOURCE_RESULT_OK, ResourceGetTypeFromExtension(factory, extension, &type));
    ResourceTypeSetGraphicsRestoreOrder(type, order);
}

// Returns the number of resources in the job
static uint32_t RunReloadJob(dmResource::HReloadJob job)
{
    uint32_t done = 0;
    uint32_t total = 0;
    while (!dmResource::UpdateReloadJob(job, 1000000, &done, &total))
    {
    }
    dmResource::DeleteReloadJob(job);
    return total;
}

static uint32_t RestoreGraphicsResources(dmResource::HFactory factory)
{
    return RunReloadJob(dmResource::ReloadResourcesWithFlag(factory, RESOURCE_TYPE_FLAG_GRAPHICS));
}

// Verifies that a restore reads the file again into the same resource without invoking the reload callbacks, and
// that it leaves out types that didn't opt in and resources created from memory. Guards against restoring through
// the hot reload path, which release builds don't have, and against looking for files that never existed.
TEST(ReloadJobTest, RestoresFileResourcesOfOptedInTypes)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);

    ReloadData reload_data;
    reload_data.m_Old = -1;
    reload_data.m_New = -1;
    dmResource::RegisterResourceReloadedCallback(factory, ResourceReloadedCallback, &reload_data);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecreateResourceRecreate));

    const char* resource_name = "/__testreloadjob__.foo";
    char host_name[512];
    const char* path = dmTestUtil::MakeHostPathf(host_name, sizeof(host_name), "%s/%s", TMP_DIR, resource_name);
    WriteResourceFile(path, "123");

    int* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, resource_name, (void**) &resource));
    const char* memory_bytes = "789";
    int* memory_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(factory, "/__testreloadjobmemory__.foo", (void*) memory_bytes, strlen(memory_bytes), (void**) &memory_resource));

    WriteResourceFile(path, "456");
    ASSERT_EQ(0u, RestoreGraphicsResources(factory));
    ASSERT_EQ(123, *resource);

    EnableGraphicsRestore(factory, "foo", RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);
    int* resource_before = resource;
    ASSERT_EQ(1u, RestoreGraphicsResources(factory));
    ASSERT_EQ(456, *resource);
    ASSERT_EQ(resource_before, resource);
    ASSERT_EQ(789, *memory_resource);
    ASSERT_EQ(-1, reload_data.m_Old);
    ASSERT_EQ(-1, reload_data.m_New);

    dmSys::Unlink(path);
    dmResource::UnregisterResourceReloadedCallback(factory, ResourceReloadedCallback, &reload_data);
    dmResource::Release(factory, memory_resource);
    dmResource::Release(factory, resource);
    dmResource::DeleteFactory(factory);
}

static dmArray<dmhash_t> g_RecreatedResources;

static dmResource::Result RecordRecreate(const dmResource::ResourceRecreateParams* params)
{
    if (g_RecreatedResources.Full())
    {
        g_RecreatedResources.OffsetCapacity(8);
    }
    g_RecreatedResources.Push(params->m_FilenameHash);
    return RecreateResourceRecreate(params);
}

// Verifies that the types are restored in their registered order, one resource per update when the time budget is
// spent, that a missing file doesn't stop the rest, and that a job can be deleted half way. Guards against losing
// the order, the frame budget or the remaining resources.
TEST(ReloadJobTest, RestoresInOrderWithinBudget)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);

    const char* extensions[] = { "buf", "tex", "prg" };
    const ResourceGraphicsRestoreOrder orders[] = { RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS, RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES, RESOURCE_GRAPHICS_RESTORE_ORDER_PROGRAMS };
    char names[3][64];
    char paths[3][512];
    int* resources[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, extensions[i], 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecordRecreate));
        EnableGraphicsRestore(factory, extensions[i], orders[i]);
        dmSnPrintf(names[i], sizeof(names[i]), "/__testreloadorder__.%s", extensions[i]);
        dmTestUtil::MakeHostPathf(paths[i], sizeof(paths[i]), "%s/%s", TMP_DIR, names[i]);
        WriteResourceFile(paths[i], "1");
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, names[i], (void**) &resources[i]));
    }

    g_RecreatedResources.SetSize(0);
    dmResource::HReloadJob job = dmResource::ReloadResourcesWithFlag(factory, RESOURCE_TYPE_FLAG_GRAPHICS);
    uint32_t done;
    uint32_t total;
    ASSERT_FALSE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    ASSERT_EQ(1u, done);
    ASSERT_EQ(3u, total);
    ASSERT_FALSE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    ASSERT_TRUE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    ASSERT_EQ(3u, done);
    dmResource::DeleteReloadJob(job);
    ASSERT_EQ(3u, g_RecreatedResources.Size());
    ASSERT_EQ(dmHashString64(names[1]), g_RecreatedResources[0]);
    ASSERT_EQ(dmHashString64(names[2]), g_RecreatedResources[1]);
    ASSERT_EQ(dmHashString64(names[0]), g_RecreatedResources[2]);

    g_RecreatedResources.SetSize(0);
    dmSys::Unlink(paths[1]);
    ASSERT_EQ(3u, RestoreGraphicsResources(factory));
    ASSERT_EQ(2u, g_RecreatedResources.Size());

    job = dmResource::ReloadResourcesWithFlag(factory, RESOURCE_TYPE_FLAG_GRAPHICS);
    ASSERT_FALSE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    dmResource::DeleteReloadJob(job);

    for (uint32_t i = 0; i < 3; ++i)
    {
        dmSys::Unlink(paths[i]);
        dmResource::Release(factory, resources[i]);
    }
    dmResource::DeleteFactory(factory);
}

// The game can release or replace resources between the start of a restore and the update that reaches them. Verifies
// that a resource released, created from memory or loaded again at the same path since then is left alone. Guards
// against overwriting the new resource with the file of the old one.
TEST(ReloadJobTest, SkipsReplacedResources)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecordRecreate));
    EnableGraphicsRestore(factory, "foo", RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES);

    const char* names[] = { "/__testreplacedmemory__.foo", "/__testreplacedfile__.foo", "/__testreleased__.foo", "/__testkept__.foo" };
    char paths[4][512];
    int* resources[4];
    for (uint32_t i = 0; i < 4; ++i)
    {
        dmTestUtil::MakeHostPathf(paths[i], sizeof(paths[i]), "%s/%s", TMP_DIR, names[i]);
        WriteResourceFile(paths[i], "1");
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, names[i], (void**) &resources[i]));
    }

    g_RecreatedResources.SetSize(0);
    dmResource::HReloadJob job = dmResource::ReloadResourcesWithFlag(factory, RESOURCE_TYPE_FLAG_GRAPHICS);

    for (uint32_t i = 0; i < 3; ++i)
    {
        dmResource::Release(factory, resources[i]);
    }
    const char* memory_bytes = "789";
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(factory, names[0], (void*) memory_bytes, strlen(memory_bytes), (void**) &resources[0]));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, names[1], (void**) &resources[1]));

    ASSERT_EQ(4u, RunReloadJob(job));
    ASSERT_EQ(1u, g_RecreatedResources.Size());
    ASSERT_EQ(dmHashString64(names[3]), g_RecreatedResources[0]);
    ASSERT_EQ(789, *resources[0]);

    dmResource::Release(factory, resources[0]);
    dmResource::Release(factory, resources[1]);
    dmResource::Release(factory, resources[3]);
    for (uint32_t i = 0; i < 4; ++i)
    {
        dmSys::Unlink(paths[i]);
    }
    dmResource::DeleteFactory(factory);
}

static dmResource::Result BeginMutation(void* context)
{
    return *(dmResource::Result*) context;
}

static void EndMutation(void*)
{
}

// Verifies that a job waits for a resource that can't be recreated yet and restores it in a later update. Guards
// against dropping resources from the restore while the render thread or a hot reload holds them.
TEST(ReloadJobTest, RetriesPendingResource)
{
    dmResource::Result begin_result = dmResource::RESULT_OK;
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    params.m_BeginMutation = BeginMutation;
    params.m_EndMutation = EndMutation;
    params.m_MutationContext = &begin_result;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &RecordRecreate));
    EnableGraphicsRestore(factory, "foo", RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES);

    const char* name = "/__testpending__.foo";
    char path[512];
    int* resource;
    dmTestUtil::MakeHostPathf(path, sizeof(path), "%s/%s", TMP_DIR, name);
    WriteResourceFile(path, "1");
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, name, (void**) &resource));
    WriteResourceFile(path, "2");

    uint32_t done, total;
    dmResource::HReloadJob job = dmResource::ReloadResourcesWithFlag(factory, RESOURCE_TYPE_FLAG_GRAPHICS);
    begin_result = dmResource::RESULT_PENDING;
    ASSERT_FALSE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    ASSERT_EQ(0u, done);
    ASSERT_EQ(1u, total);
    begin_result = dmResource::RESULT_OK;
    ASSERT_TRUE(dmResource::UpdateReloadJob(job, 0, &done, &total));
    ASSERT_EQ(1u, done);
    ASSERT_EQ(2, *resource);

    dmResource::DeleteReloadJob(job);
    dmResource::Release(factory, resource);
    dmSys::Unlink(path);
    dmResource::DeleteFactory(factory);
}

static dmResource::Result EmptyResourceRecreate(const dmResource::ResourceRecreateParams* params)
{
    return params->m_Buffer && params->m_BufferSize == 0 ? RecordRecreate(params) : dmResource::RESULT_INVALID_DATA;
}

// Verifies that the restore of an empty file passes a valid buffer pointer, as loading it does. Guards against
// decoders that require one getting a null pointer.
TEST(ReloadJobTest, EmptyFileHasBuffer)
{
    dmResource::NewFactoryParams params;
    params.m_MaxResources = 16;
    dmResource::HFactory factory = dmResource::NewFactory(&params, MOUNT_DIR);
    ASSERT_NE((void*) 0, factory);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(factory, "foo", 0, 0, &RecreateResourceCreate, 0, &RecreateResourceDestroy, &EmptyResourceRecreate));
    EnableGraphicsRestore(factory, "foo", RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES);

    const char* resource_name = "/__testreloadempty__.foo";
    char host_name[512];
    const char* path = dmTestUtil::MakeHostPathf(host_name, sizeof(host_name), "%s/%s", TMP_DIR, resource_name);
    WriteResourceFile(path, "");
    int* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(factory, resource_name, (void**) &resource));

    g_RecreatedResources.SetSize(0);
    ASSERT_EQ(1u, RestoreGraphicsResources(factory));
    ASSERT_EQ(1u, g_RecreatedResources.Size());

    dmSys::Unlink(path);
    dmResource::Release(factory, resource);
    dmResource::DeleteFactory(factory);
}

// A file mount reads by path. Verifies that a context restore finds the path of a loaded resource without the
// reload filename table and the reverse hashes, as in release builds. Guards against restored resources
// being looked up as "<unknown>" and skipped as missing from the mounts.
TEST(ReloadJobTest, FindsPathWithoutFilenameTable)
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
    EnableGraphicsRestore(factory, "foo", RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES);

    WriteResourceFile(path, "456");
    ASSERT_EQ(1u, RestoreGraphicsResources(factory));
    ASSERT_EQ(456, *resource);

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
    return params->m_IsGraphicsRestore ? dmResource::RESULT_OK : dmResource::RESULT_NOT_SUPPORTED;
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
TEST(ReloadJobTest, KeepsDependencies)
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
    EnableGraphicsRestore(factory, "par", RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);
    ASSERT_EQ(1u, RestoreGraphicsResources(factory));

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
TEST(ReloadJobTest, RestoreDuringPreloadKeepsChildFailure)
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
            && (dmResource::GetRefCount(factory, parent_hash) == 0 || g_ChildPostCreateCount == 0)
            && dmTime::GetMonotonicTime() < deadline)
    {
        r = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    }
    ASSERT_EQ(dmResource::RESULT_PENDING, r);
    ASSERT_NE(0u, dmResource::GetRefCount(factory, parent_hash));
    ASSERT_LT(0u, g_ChildPostCreateCount);

    EnableGraphicsRestore(factory, "ppa", RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);
    ASSERT_EQ(1u, RestoreGraphicsResources(factory));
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
