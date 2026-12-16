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

#ifndef DM_RESOURCE_PRIVATE_H
#define DM_RESOURCE_PRIVATE_H

#include <ddf/ddf.h>
#include "resource_archive.h"
#include "resource.h"
#include <dmsdk/resource/resource.h>

// Internal API that preloader needs to use.

// 1 - higher level mount info
// 3 - more debug info per file

//#define DM_RESOURCE_DBG_LOG_LEVEL 1

#if defined(DM_RESOURCE_DBG_LOG_LEVEL)
    #include <stdio.h> // for debug log
    #define DM_RESOURCE_DBG_LOG(__LEVEL__, ...) if ((__LEVEL__) <= DM_RESOURCE_DBG_LOG_LEVEL) { printf(__VA_ARGS__); fflush(stdout); }
#else
    #define DM_RESOURCE_DBG_LOG(__LEVEL__, ...)
#endif


/**
 * Resource descriptor
 * @name ResourceDescriptor
 * @member m_NameHash [type: uint64_t] Hash of resource name
 * @member m_Resource [type: void*] Resource pointer. Must be unique and not NULL.
 * @member m_PrevResource [type: void*] Resource pointer. Resource pointer to a previous version of the resource, iff it exists. Only used when recreating resources.
 * @member m_ResourceSize [type: uint32_t] Resource size in memory. I.e. the payload of m_Resource
 */
struct ResourceDescriptor
{
    /// Hash of resource name
    uint64_t m_NameHash;
    /// Resource pointer. Must be unique and not NULL.
    void*    m_Resource;
    /// Resource pointer to a previous version of the resource, iff it exists. Only used when recreating resources.
    void*    m_PrevResource;
    /// Resource size in memory. I.e. the payload of m_Resource
    uint32_t m_ResourceSize;

    // private members
    HResourceType   m_ResourceType;
    uint32_t        m_ResourceSizeOnDisc;
    uint32_t        m_ReferenceCount;
    uint16_t        m_Version;
    // Created via CreateResource() from an in-memory buffer: there are no source bytes in any
    // mount, so the resource can never be re-read by its name hash (e.g. by RecreateResource).
    uint8_t         m_CreatedFromMemory : 1;

    dmResource::LoadTimings m_LoadTimings;
};

struct ResourceType
{
    ResourceType() // TODO: Will it be ok using C++ constructor, since this is a private header?
    {
        memset(this, 0, sizeof(*this));
        m_PreloadSize = RESOURCE_INVALID_PRELOAD_SIZE;
    }
    dmhash_t            m_ExtensionHash;
    const char*         m_Extension; // The suffix, without the '.'
    void*               m_Context;
    // Recreation bucket for graphics context restore (render.reload_resources); only
    // meaningful when m_HasGraphicsRestoreOrder is set. See ResourceTypeSetGraphicsRestoreOrder.
    uint8_t             m_GraphicsRestoreOrder;
    uint8_t             m_HasGraphicsRestoreOrder : 1;
    FResourcePreload    m_PreloadFunction;
    FResourceCreate     m_CreateFunction;
    FResourcePostCreate m_PostCreateFunction;
    FResourceDestroy    m_DestroyFunction;
    FResourceRecreate   m_RecreateFunction;
    dmResource::FResourceDestroyOwner m_IsDestroyOwner;
    uint32_t            m_PreloadSize;
    uint8_t             m_Index;
};

struct ResourceTypeContext
{
    HResourceFactory        m_Factory;
    dmHashTable64<void*>*   m_Contexts;
};

namespace dmResource
{
    // Call the factory's optional service callback once.
    // The caller must not hold the loader lock.
    void RunFactoryService(HFactory factory);
    struct LoadContext;
    struct RecreateContext;
} // namespace dmResource

struct ResourcePreloadHintInfo
{
    dmResource::LoadContext* m_Context;
    uint32_t                m_Node;
};

namespace dmResource
{

    enum LoadProfileStage
    {
        LOAD_PROFILE_QUEUE,
        LOAD_PROFILE_READ,
        LOAD_PROFILE_PRELOAD,
        LOAD_PROFILE_CREATE,
        LOAD_PROFILE_POST_CREATE,
        LOAD_PROFILE_STAGE_COUNT
    };

    // Passed with a load request through the worker and any pending PostCreate calls.
    struct LoadProfile
    {
        uint64_t m_StartTime;
        uint64_t m_Time[LOAD_PROFILE_STAGE_COUNT];
        uint32_t m_PostCreateCount;
    };

    uint64_t LoadProfileTime(const LoadProfile* profile);
    void     LoadProfileBegin(LoadProfile* profile, bool enabled);
    void     LoadProfileAddTime(LoadProfile* profile, LoadProfileStage stage, uint64_t start);
    void     LogLoadProfile(const LoadProfile* profile, const char* name, Result result, LoadTimings* timings = 0);

    bool   IsLoadProfilingEnabled(HFactory factory);

    Result CheckSuppliedResourcePath(const char* name);

    // Called under the factory load lock. The factory owns any fallback context.
    HJobContext GetPreloadJobContext(HFactory factory);

    LoadContext* GetLoadContext(HFactory factory);
    LoadContext* NewLoadContext(HFactory factory);
    void DeleteLoadContext(LoadContext* context);
    bool RetainResourceLoadReference(LoadContext* context, dmhash_t path, void* resource);
    // Internal references follow the resident descriptor across pointer replacement.
    // The caller must already retain the descriptor through a load hold or reference.
    void* AcquireResourceReference(HFactory factory, dmhash_t path);
    void ReleaseResourceReference(HFactory factory, dmhash_t path);
    void DestroyUnpublishedResource(HFactory factory, HResourceDescriptor descriptor);
    void ReleaseDeferredResources(HFactory factory);
    // Recreate owns callback scheduling until End. Commit replaces dependencies
    // on success and restores the previous graph on failure, under the factory
    // table lock before notifications, allowing pending PostCreate to proceed.
    // With keep_dependencies, a successful commit also keeps the previous dependencies,
    // for a recreate that keeps the resource's references (a graphics context restore).
    // End releases pins outside table locks. Begin returns null during PostCreate
    // or an ongoing recreation, including notifications and previous-resource destruction.
    RecreateContext* BeginResourceRecreate(LoadContext* context, dmhash_t path, bool keep_dependencies);
    void CommitResourceRecreate(RecreateContext* recreate, Result result, const ResourceDescriptor* descriptor);
    void EndResourceRecreate(RecreateContext* recreate);
    Result RecordResourceLoadGet(LoadContext* context, dmhash_t path);
    // The canonical path of a resource the loader has a node for, also without the reload filename table
    bool GetResourceLoadPath(LoadContext* context, dmhash_t path, char* buffer, uint32_t buffer_size);
    Result LoadResourceSync(HFactory factory, const char* path, HResourceType type, const void* data, uint32_t size, uint32_t file_size, bool provided, void** resource);

    // load with default internal buffer and its management, returns buffer ptr in 'buffer'
    Result LoadResource(HFactory factory, const char* path, const char* original_name, void** buffer, uint32_t* resource_size);

    // load directly to a user supplied buffer, and chunk size
    Result LoadResourceToBufferWithOffset(HFactory factory, const char* path, const char* original_name, uint32_t offset, uint32_t size, uint32_t* resource_size, uint32_t* buffer_size, LoadBufferType* buffer);

    Result InsertResource(HFactory factory, const char* path, uint64_t canonical_path_hash, HResourceDescriptor descriptor);

    HResourceType FindResourceType(HFactory factory, const char* extension);
    uint32_t GetRefCount(HFactory factory, void* resource);
    uint32_t GetRefCount(HFactory factory, dmhash_t identifier);

    // Platform specific implementation of archive and manifest loading. Data written into mount_info must
    // be provided for unloading and may contain information about memory mapping etc.
    Result MountArchiveInternal(const char* index_path, const char* data_path, dmResourceArchive::HArchiveIndexContainer* archive, void** mount_info);
    void UnmountArchiveInternal(dmResourceArchive::HArchiveIndexContainer &archive, void* mount_info);
    Result MountManifest(const char* manifest_filename, void*& out_map, uint32_t& out_size);
    Result UnmountManifest(void *& map, uint32_t size);
    // Files mapped with this function should be unmapped with UnmapFile(...)
    Result MapFile(const char* filename, void*& map, uint32_t& size);
    Result UnmapFile(void*& map, uint32_t size);
    // Assets mapped with this function should be unmapped with UnmapAsset(...)
    Result MapAsset(const char* name, void*& out_asset, uint32_t& out_size, void*& out_map);
    Result UnmapAsset(void*& asset, uint32_t size);
    /**
     * In the case of an app-store upgrade, we dont want the runtime to load any existing local liveupdate.manifest.
     * We check this by persisting the bundled manifest signature to file the first time a liveupdate.manifest
     * is stored. At app start we check the current bundled manifest signature against the signature written to file.
     * If they don't match the bundle has changed, and we need to remove any liveupdate.manifest from the filesystem
     * and load the bundled manifest instead.
     */
    //Result BundleVersionValid(const Manifest* manifest, const char* bundle_ver_path);

}

#endif
