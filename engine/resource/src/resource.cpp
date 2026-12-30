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

#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <time.h>
#include <assert.h>
#include <algorithm>

#ifdef __linux__
#include <limits.h>
#elif defined (__MACH__)
#include <sys/param.h>
#endif

#include <dlib/atomic.h>
#include <dlib/crypt.h>
#include <dlib/dalloca.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dlib/jobsystem.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <dlib/math.h>
#include <dlib/memory.h>
#include <dlib/message.h>
#include <dlib/mutex.h>
#include <dlib/path.h>
#include <dlib/profile.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include <dlib/uri.h>

#include "resource.h"
#include "resource_manifest.h"
#include "resource_mounts.h"
#include "resource_private.h"
#include "resource_util.h"
#include <resource/resource_ddf.h>
#include <dmsdk/resource/resource.h>

#include "providers/provider.h"         // dmResourceProviderArchive::Result
#include "providers/provider_archive.h" // dmResourceProviderArchive::LoadManifest

/*
 * TODO:
 *
 *  - Resources could be loaded twice if canonical path is different for equivalent files.
 *    We could use realpath or similar function but we want to avoid file accesses when converting
 *    a canonical path to hash value. This functionality is used in the GetDescriptor function.
 *
 *  - If GetCanonicalPath exceeds RESOURCE_PATH_MAX PATH_TOO_LONG should be returned.
 *
 *  - Handle out of resources. Eg Hashtables full.
 */

DM_PROPERTY_U32(rmtp_Resource, 0, PROFILE_PROPERTY_FRAME_RESET, "# resources", 0);


struct ResourceReloadedCallbackPair
{
    FResourceReloadedCallback   m_Callback;
    void*                       m_UserData;
};

const uint32_t MAX_RESOURCE_TYPES = 128;

struct ResourceFactory
{
    // TODO: Arg... budget. Two hash-maps. Really necessary?
    dmHashTable64<ResourceDescriptor>*           m_Resources;
    dmHashTable<uintptr_t, uint64_t>*            m_ResourceToHash;
    // Only valid if RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT is set
    // Used for reloading of resources
    dmHashTable64<const char*>*                  m_ResourceHashToFilename;
    // Only valid if RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT is set
    dmArray<ResourceReloadedCallbackPair>*       m_ResourceReloadedCallbacks;
    ResourceType                                 m_ResourceTypes[MAX_RESOURCE_TYPES];
    uint32_t                                     m_ResourceTypesCount;

    // Guard for anything that touches anything that could be shared
    // with GetRaw (used for async threaded loading). Liveupdate, HttpClient, m_Buffer
    // m_BuiltinsManifest, m_Manifest
    dmMutex::HMutex                              m_LoadMutex;
    dmArray<dmhash_t>                            m_DeferredReleases;
    dmArray<ResourceDescriptor>                  m_DeferredUnpublished;
    int32_atomic_t                               m_HasDeferredReleases;

    dmHttpCache::HCache                          m_HttpCache;

    dmMessage::HSocket                           m_Socket;

    dmURI::Parts                                 m_UriParts;

    dmArray<char>                                m_Buffer;

    // Resource manifest
    dmResourceMounts::HContext                   m_Mounts;
    dmResourceProvider::HArchive                 m_BuiltinMount;
    dmResourceProvider::HArchive                 m_BaseArchiveMount;

    // Streaming chunked reading support
    HJobContext                                  m_JobThreadContext;
    // Owned fallback for preloaders whose caller did not supply a job context.
    HJobContext                                  m_PreloadJobContext;
    dmResource::LoadContext*                     m_LoadContext;
    dmResource::FResourceService                 m_Service;
    void*                                        m_ServiceContext;
    dmResource::FResourceBeginMutation           m_BeginMutation;
    dmResource::FResourceEndMutation             m_EndMutation;
    void*                                        m_MutationContext;

    // Serial version that increases per resource insertion
    uint16_t                                     m_Version;
    bool                                         m_Profile;
};


namespace dmResource
{
const int DEFAULT_BUFFER_SIZE = 1024 * 1024;

#define RESOURCE_SOCKET_NAME "@resource"

const char* BUNDLE_MANIFEST_FILENAME            = "game.dmanifest";
const char* BUNDLE_INDEX_FILENAME               = "game.arci";
const char* BUNDLE_DATA_FILENAME                = "game.arcd";
const char* MAX_RESOURCES_KEY = "resource.max_resources";

void RunFactoryService(HFactory factory)
{
    if (factory->m_Service)
    {
        factory->m_Service(factory->m_ServiceContext);
    }
}

void SetFactoryService(HFactory factory, FResourceService service, void* context)
{
    factory->m_Service = service;
    factory->m_ServiceContext = context;
}

void SetFactoryMutationCallbacks(HFactory factory, FResourceBeginMutation begin, FResourceEndMutation end, void* context)
{
    factory->m_BeginMutation = begin;
    factory->m_EndMutation = end;
    factory->m_MutationContext = context;
}

bool IsLoadProfilingEnabled(HFactory factory)
{
    return factory->m_Profile;
}

uint64_t LoadProfileTime(const LoadProfile* profile)
{
    return profile->m_StartTime ? dmTime::GetMonotonicTime() : 0;
}

void LoadProfileBegin(LoadProfile* profile, bool enabled)
{
    memset(profile, 0, sizeof(*profile));
    profile->m_StartTime = enabled ? dmTime::GetMonotonicTime() : 0;
}

void LoadProfileAddTime(LoadProfile* profile, LoadProfileStage stage, uint64_t start)
{
    if (!profile->m_StartTime)
        return;
    profile->m_Time[stage] += dmTime::GetMonotonicTime() - start;
    if (stage == LOAD_PROFILE_POST_CREATE)
        ++profile->m_PostCreateCount;
}

void LogLoadProfile(const LoadProfile* profile, const char* name, Result result, LoadTimings* timings)
{
    if (!profile->m_StartTime)
        return;
    uint64_t total = dmTime::GetMonotonicTime() - profile->m_StartTime;
    uint64_t accounted = 0;
    for (uint32_t i = 0; i < LOAD_PROFILE_STAGE_COUNT; ++i)
        accounted += profile->m_Time[i];

    // Includes dependency/main-thread waits, pending PostCreate intervals and loader bookkeeping.
    uint64_t wait = total - accounted;
    if (timings)
    {
        timings->m_Total = (uint32_t)total;
        timings->m_Preload = (uint32_t)profile->m_Time[LOAD_PROFILE_PRELOAD];
        timings->m_Read = (uint32_t)profile->m_Time[LOAD_PROFILE_READ];
        timings->m_Create = (uint32_t)profile->m_Time[LOAD_PROFILE_CREATE];
        timings->m_PostCreate = (uint32_t)profile->m_Time[LOAD_PROFILE_POST_CREATE];
        timings->m_Queue = (uint32_t)profile->m_Time[LOAD_PROFILE_QUEUE];
        timings->m_Wait = (uint32_t)wait;
        timings->m_PostCreateCount = profile->m_PostCreateCount;
        timings->m_Recorded = true;
    }
    dmLogInfo("%s took %.3fms (pre: %.3fms, read: %.3fms, create: %.3fms, post: %.3fms [%u calls], queue: %.3fms, wait: %.3fms, result: %s)",
              name,
              total / 1000.0,
              profile->m_Time[LOAD_PROFILE_PRELOAD] / 1000.0,
              profile->m_Time[LOAD_PROFILE_READ] / 1000.0,
              profile->m_Time[LOAD_PROFILE_CREATE] / 1000.0,
              profile->m_Time[LOAD_PROFILE_POST_CREATE] / 1000.0,
              profile->m_PostCreateCount,
              profile->m_Time[LOAD_PROFILE_QUEUE] / 1000.0,
              wait / 1000.0,
              ResultToString(result));
}

static inline uint16_t IncreaseVersion(HResourceFactory factory)
{
    uint16_t next_version = factory->m_Version++;
    if (next_version == RESOURCE_VERSION_INVALID)
    {
        return ++factory->m_Version;
    }
    return next_version;
}

Result CheckSuppliedResourcePath(const char* name)
{
    if (strlen(name) >= RESOURCE_PATH_MAX)
        return RESULT_INVALID_DATA;
    if (name[0] == 0)
    {
        dmLogError("Empty resource path");
        return RESULT_RESOURCE_NOT_FOUND;
    }
    if (name[0] != '/')
    {
        dmLogError("Resource path is not absolute (%s)", name);
        return RESULT_RESOURCE_NOT_FOUND;
    }
    return RESULT_OK;
}

void SetDefaultNewFactoryParams(struct NewFactoryParams* params)
{
    memset(params, 0, sizeof(NewFactoryParams));
    params->m_MaxResources = 1024;
    params->m_Flags = RESOURCE_FACTORY_FLAGS_EMPTY;

    params->m_ArchiveManifest.m_Data = 0;
    params->m_ArchiveManifest.m_Size = 0;
    params->m_ArchiveIndex.m_Data = 0;
    params->m_ArchiveIndex.m_Size = 0;
    params->m_ArchiveData.m_Data = 0;
    params->m_ArchiveData.m_Size = 0;
}

static Result AddBuiltinMount(HFactory factory, NewFactoryParams* params)
{
    dmResourceProvider::HArchiveInternal internal = 0;
    dmResourceProvider::Result result;
    result = dmResourceProviderArchive::CreateArchive( (uint8_t*)params->m_ArchiveManifest.m_Data, params->m_ArchiveManifest.m_Size,
                                                       (uint8_t*)params->m_ArchiveIndex.m_Data, params->m_ArchiveIndex.m_Size,
                                                       (uint8_t*)params->m_ArchiveData.m_Data, params->m_ArchiveData.m_Size,
                                                       &internal);
    if (dmResourceProvider::RESULT_OK != result)
    {
        internal = 0;
        dmLogError("Failed to create in-memory archive from builtin project: %d", result);
        return RESULT_INVAL;
    }

    dmResourceProvider::HArchiveLoader loader = dmResourceProvider::FindLoaderByName(dmHashString64("archive"));
    result = dmResourceProvider::CreateMount(loader, internal, &factory->m_BuiltinMount);

    if (dmResourceProvider::RESULT_OK != result)
    {
        factory->m_BuiltinMount = 0;
        dmLogError("Failed to mount builtin archive: %d", result);
        return RESULT_NOT_LOADED;
    }

    // Below the game archive (_base, -10). The builtins archive stays mounted after startup
    // (dmengine.unload_builtins defaults to 0) so that its resources can be read again after a lost
    // graphics context. Above the game archive, the copies built together with the engine would shadow
    // the game's own builds of the same paths: the /builtins/ files, and the shader programs, whose paths
    // hash the shader sources, so project materials that reuse builtin shaders are affected too.
    // This way it only serves the files the game archive lacks.
    dmResourceMounts::AddMount(factory->m_Mounts, dmHashString64("_builtin"), factory->m_BuiltinMount, -20);
    return RESULT_OK;
}

HFactory NewFactory(NewFactoryParams* params, const char* uri)
{
    if ((params->m_BeginMutation != 0) != (params->m_EndMutation != 0))
    {
        dmLogError("Cannot create resource factory because mutation callbacks must include both begin and end.");
        return 0;
    }

    DM_MEMORY_SCOPE("Resource/Factory");

    dmMessage::HSocket socket = 0;

    dmMessage::Result mr = dmMessage::NewSocket(RESOURCE_SOCKET_NAME, &socket);
    if (mr != dmMessage::RESULT_OK)
    {
        dmLogFatal("Unable to create resource socket: %s (%d)", RESOURCE_SOCKET_NAME, mr);
        return 0;
    }

    ResourceFactory* factory = new ResourceFactory;
    memset(factory, 0, sizeof(*factory));
    factory->m_Socket = socket;
    factory->m_Profile = (params->m_Flags & RESOURCE_FACTORY_FLAGS_PROFILE) != 0;

    dmURI::Result uri_result = dmURI::Parse(uri, &factory->m_UriParts);
    if (uri_result != dmURI::RESULT_OK)
    {
        dmLogError("Unable to parse uri: %s", uri);
        dmMessage::DeleteSocket(socket);
        delete factory;
        return 0;
    }

    factory->m_HttpCache = params->m_HttpCache;

    factory->m_Mounts = 0;

    // Mount the base archive
    struct SchemeMountTypePair
    {
        const char* m_Scheme;
        const char* m_ProviderType;
    } type_pairs[] = {
        {"http", "http"},
        {"https", "http"},
        {"archive", "archive"},
        {"dmanif", "archive"},
        {"file", "file"},
    };

    dmResourceProvider::ArchiveLoaderParams archive_loader_params;
    archive_loader_params.m_Factory = factory;
    archive_loader_params.m_HttpCache = params->m_HttpCache;
    dmResourceProvider::InitializeLoaders(&archive_loader_params);

    factory->m_JobThreadContext = params->m_JobThreadContext;
    SetFactoryMutationCallbacks(factory, params->m_BeginMutation, params->m_EndMutation, params->m_MutationContext);

    int num_mounted = 0;
    bool mount_unsupported = false;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(type_pairs); ++i)
    {
        if (strcmp(factory->m_UriParts.m_Scheme, type_pairs[i].m_Scheme) != 0)
            continue;

        dmResourceProvider::HArchiveLoader loader = dmResourceProvider::FindLoaderByName(dmHashString64(type_pairs[i].m_ProviderType));
        if (!loader)
            continue;
        if (dmResourceProvider::CanMountUri(loader, &factory->m_UriParts))
        {
            dmResourceProvider::HArchive archive;
            dmResourceProvider::Result provider_result = dmResourceProvider::CreateMount(loader, &factory->m_UriParts, 0, &archive);
            if (dmResourceProvider::RESULT_OK != provider_result)
            {
                if (provider_result == dmResourceProvider::RESULT_NOT_SUPPORTED)
                {
                    mount_unsupported = true;
                    continue;
                }
                dmLogError("Failed to mount base archive: %d for mount %s://%s%s", provider_result, factory->m_UriParts.m_Scheme, factory->m_UriParts.m_Location, factory->m_UriParts.m_Path);
                continue;
            }
            ++num_mounted;

            // Create the mounts context with the base archive
            if (!factory->m_Mounts)
            {
                factory->m_Mounts = dmResourceMounts::Create(archive);
            }

            dmResourceMounts::AddMount(factory->m_Mounts, dmHashString64("_base"), archive, -10);

            if (strcmp("archive", type_pairs[i].m_ProviderType) == 0)
            {
                // We want access to this later on (mostly for liveupdate, that wants the app ID to use as a folder name for liveupdate content)
                factory->m_BaseArchiveMount = archive;
            }
            break;
        }
    }

    if (!num_mounted)
    {
        if (!mount_unsupported)
        {
            dmLogWarning("No resource loaders mounted that could match uri %s", uri);
        }
        DeleteFactory(factory);
        dmMessage::DeleteSocket(socket);
        return 0;
    }

    dmLogDebug("Created resource factory with uri %s\n", uri);

    factory->m_ResourceTypesCount = 0;

    factory->m_Resources = new dmHashTable64<ResourceDescriptor>();
    factory->m_Resources->OffsetCapacity(params->m_MaxResources);

    factory->m_ResourceToHash = new dmHashTable<uintptr_t, uint64_t>();
    factory->m_ResourceToHash->OffsetCapacity(params->m_MaxResources);

    if (params->m_Flags & RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT)
    {
        factory->m_ResourceHashToFilename = new dmHashTable64<const char*>();
        factory->m_ResourceHashToFilename->OffsetCapacity(params->m_MaxResources);

        factory->m_ResourceReloadedCallbacks = new dmArray<ResourceReloadedCallbackPair>();
        factory->m_ResourceReloadedCallbacks->SetCapacity(256);
    }
    else
    {
        factory->m_ResourceHashToFilename = 0;
        factory->m_ResourceReloadedCallbacks = 0;
    }

    factory->m_BuiltinMount = 0;
    if (params->m_ArchiveManifest.m_Size && params->m_ArchiveIndex.m_Size && params->m_ArchiveData.m_Size)
    {
        AddBuiltinMount(factory, params);
    }

    factory->m_LoadMutex = dmMutex::New();
    return factory;
}

static void ResourceIteratorCallback(void*, const dmhash_t* id, ResourceDescriptor* resource)
{
    dmLogError("Resource: %s  ref count: %u", dmHashReverseSafe64(*id), resource->m_ReferenceCount);
}

static void DestroyResourceDescriptor(HFactory factory, ResourceDescriptor* descriptor)
{
    ResourceType* type = descriptor->m_ResourceType;
    ResourceDestroyParams params = {};
    params.m_Factory = factory;
    params.m_Type = type;
    params.m_Context = type->m_Context;
    params.m_Resource = descriptor;
    DM_MEMORY_SCOPE("Resource/Destroy");
    DM_PROFILE("ResourceDestroy");
    DM_PROFILE_DYN(type->m_Extension, 0);
    type->m_DestroyFunction(&params);
}

void DestroyUnpublishedResource(HFactory factory, ResourceDescriptor* descriptor)
{
    ResourceType* type = descriptor->m_ResourceType;
    if (type->m_IsDestroyOwner && !type->m_IsDestroyOwner(type->m_Context))
    {
        // The load node is about to be freed. This resource has no factory entry
        // and a later load can publish a different resource under the same hash.
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        if (factory->m_DeferredUnpublished.Full())
        {
            factory->m_DeferredUnpublished.OffsetCapacity(4);
        }
        factory->m_DeferredUnpublished.Push(*descriptor);
        dmAtomicStoreRelease32(&factory->m_HasDeferredReleases, 1);
        return;
    }
    DestroyResourceDescriptor(factory, descriptor);
}

void ReleaseDeferredResources(HFactory factory)
{
    // Avoid contending with loaders on ordinary frames without worker releases.
    if (!dmAtomicLoadAcquire32(&factory->m_HasDeferredReleases))
    {
        return;
    }

    dmArray<dmhash_t> pending;
    dmArray<ResourceDescriptor> unpublished;
    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        pending.Swap(factory->m_DeferredReleases);
        unpublished.Swap(factory->m_DeferredUnpublished);
        dmAtomicStoreRelease32(&factory->m_HasDeferredReleases, 0);
    }

    // Destruction may release dependencies. Never call it under the table lock.
    for (uint32_t i = 0; i < pending.Size(); ++i)
    {
        ReleaseResourceReference(factory, pending[i]);
    }
    for (uint32_t i = 0; i < unpublished.Size(); ++i)
    {
        DestroyResourceDescriptor(factory, &unpublished[i]);
    }
}

void DeleteFactory(HFactory factory)
{
    ReleaseDeferredResources(factory);
    DeleteLoadContext(factory->m_LoadContext);
    factory->m_LoadContext = 0;
    JobSystemDestroy(factory->m_PreloadJobContext);
    factory->m_JobThreadContext = 0;

    ReleaseBuiltinsArchive(factory);

    if (factory->m_Mounts)
        dmResourceMounts::Destroy(factory->m_Mounts);

    dmResourceProvider::ArchiveLoaderParams archive_loader_params;
    archive_loader_params.m_Factory = factory;
    archive_loader_params.m_HttpCache = 0;
    dmResourceProvider::FinalizeLoaders(&archive_loader_params);

    if (factory->m_Socket)
    {
        dmMessage::DeleteSocket(factory->m_Socket);
    }
    if (factory->m_LoadMutex)
    {
        dmMutex::Delete(factory->m_LoadMutex);
    }

    if (factory->m_Resources && !factory->m_Resources->Empty())
    {
        dmLogError("Leaked resources:");
        factory->m_Resources->Iterate<>(&ResourceIteratorCallback, (void*)0);
    }

    delete factory->m_Resources;
    delete factory->m_ResourceToHash;
    if (factory->m_ResourceHashToFilename)
        delete factory->m_ResourceHashToFilename;
    if (factory->m_ResourceReloadedCallbacks)
        delete factory->m_ResourceReloadedCallbacks;
    delete factory;
}

static void DestroyReloadMessage(dmMessage::Message* message)
{
    dmDDF::FreeMessage((void*)message->m_UserData1);
}

dmMessage::Result PostReloadMessage(dmMessage::HSocket socket, dmResourceDDF::Reload* reload)
{
    dmMessage::URL receiver = {};
    receiver.m_Socket = socket;
    return dmMessage::Post(0, &receiver, dmResourceDDF::Reload::m_DDFHash, (uintptr_t)reload,
                           (uintptr_t)dmResourceDDF::Reload::m_DDFDescriptor, 0, 0, DestroyReloadMessage);
}

static void Dispatch(dmMessage::Message* message, void* user_ptr)
{
    HFactory factory = (HFactory) user_ptr;

    if (message->m_Descriptor)
    {
        dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;
        if (descriptor == dmResourceDDF::Reload::m_DDFDescriptor)
        {
            // HTTP batches own their DDF allocation through the queued message.
            // Continue accepting inline messages from existing callers.
            void* payload = message->m_DataSize ? (void*)message->m_Data : (void*)message->m_UserData1;
            dmResourceDDF::Reload* reload_resources = (dmResourceDDF::Reload*)payload;
            uint32_t count = reload_resources->m_Resources.m_Count;
            // DDF stores pointer-sized offsets relative to its allocation.
            const char* message_base = (const char*)reload_resources;
            const uintptr_t* resource_offsets = (const uintptr_t*)(message_base + (uintptr_t)reload_resources->m_Resources.m_Data);
            // Reload callbacks can read other resources later in this message.
            // Invalidate the entire batch before invoking any of those callbacks.
            for (uint32_t i = 0; i < count; ++i)
            {
                const char* resource = message_base + resource_offsets[i];
                char canonical_path[RESOURCE_PATH_MAX];
                GetCanonicalPath(resource, canonical_path, sizeof(canonical_path));
                dmResourceMounts::InvalidateFileCache(factory->m_Mounts, dmHashString64(canonical_path), canonical_path);
            }

            for (uint32_t i = 0; i < count; ++i)
            {
                const char* resource = message_base + resource_offsets[i];
                ResourceDescriptor* resource_descriptor;
                ReloadResource(factory, resource, &resource_descriptor);
            }
        }
        else
        {
            dmLogError("Unknown message '%s' sent to socket '%s'.\n", descriptor->m_Name, RESOURCE_SOCKET_NAME);
        }
    }
    else
    {
        dmLogError("Only system messages can be sent to the '%s' socket.\n", RESOURCE_SOCKET_NAME);
    }
}

void UpdateFactory(HFactory factory)
{
    DM_PROFILE(__FUNCTION__);
    ReleaseDeferredResources(factory);
    dmMessage::Dispatch(factory->m_Socket, &Dispatch, factory);
    DM_PROPERTY_ADD_U32(rmtp_Resource, factory->m_Resources->Size());
}

HResourceType AllocateResourceType(HFactory factory, const char* extension)
{
    if (factory->m_ResourceTypesCount == MAX_RESOURCE_TYPES)
    {
        dmLogError("Cannot allocate a new resource type!");
        return 0;
    }

    // Dots not allowed in extension
    if (strrchr(extension, '.') != 0)
    {
        dmLogError("No '.' is allowed for the resource type '%s'", extension);
        return 0;
    }

    // Note, we don't increase the counter it at this point
    HResourceType type = &factory->m_ResourceTypes[factory->m_ResourceTypesCount++];
    ResourceTypeReset(type);
    type->m_Index = factory->m_ResourceTypesCount - 1;
    return type;
}

void FreeResourceType(HFactory factory, HResourceType type)
{
    // Make sure we're removing the same one as we were creating
    assert(type == &factory->m_ResourceTypes[factory->m_ResourceTypesCount-1]);
    // We know it's the last one
    --factory->m_ResourceTypesCount;
}

Result ValidateResourceType(HResourceType type)
{
    // Dots not allowed in extension
    if (strrchr(type->m_Extension, '.') != 0)
    {
        dmLogError("No '.' is allowed for the resource type '%s'", type->m_Extension);
        return RESULT_INVAL;
    }

    if (type->m_CreateFunction == 0 || type->m_DestroyFunction == 0)
    {
        dmLogError("Missing create or destroy function for resource type '%s'", type->m_Extension);
        return RESULT_INVAL;
    }

    return RESULT_OK;
}

HResourceType FindResourceTypeByHash(HResourceFactory factory, dmhash_t extension_hash)
{
    for (uint32_t i = 0; i < factory->m_ResourceTypesCount; ++i)
    {
        HResourceType rt = &factory->m_ResourceTypes[i];
        if (extension_hash == rt->m_ExtensionHash)
        {
            return rt;
        }
    }
    return 0;
}

HResourceType FindResourceType(HResourceFactory factory, const char* extension)
{
    return FindResourceTypeByHash(factory, dmHashString64(extension));
}




Result RegisterType(HFactory factory,
                           const char* extension,
                           void* context,
                           FResourcePreload preload_function,
                           FResourceCreate create_function,
                           FResourcePostCreate post_create_function,
                           FResourceDestroy destroy_function,
                           FResourceRecreate recreate_function)
{
    HResourceType type = FindResourceType(factory, extension);
    if (type != 0)
    {
        dmLogError("Resource type %s already registered!", extension);
        return RESULT_ALREADY_REGISTERED;
    }

    type = AllocateResourceType(factory, extension);
    if (!type)
    {
        return RESULT_INVAL;
    }

    type->m_ExtensionHash = dmHashString64(extension);
    type->m_Extension = extension;
    type->m_Context = context;
    type->m_PreloadFunction = (::FResourcePreload)preload_function;
    type->m_CreateFunction = (::FResourceCreate)create_function;
    type->m_PostCreateFunction = (::FResourcePostCreate)post_create_function;
    type->m_DestroyFunction = (::FResourceDestroy)destroy_function;
    type->m_RecreateFunction = (::FResourceRecreate)recreate_function;

    Result result = ValidateResourceType(type);
    if (result != RESULT_OK)
    {
        FreeResourceType(factory, type);
    }

    return result;
}

Result SetupType(HResourceTypeContext ctx,
                 HResourceType type,
                 void* context,
                 FResourcePreload preload_function,
                 FResourceCreate create_function,
                 FResourcePostCreate post_create_function,
                 FResourceDestroy destroy_function,
                 FResourceRecreate recreate_function)
{
    type->m_Context = context;
    type->m_PreloadFunction = (::FResourcePreload)preload_function;
    type->m_CreateFunction = (::FResourceCreate)create_function;
    type->m_PostCreateFunction = (::FResourcePostCreate)post_create_function;
    type->m_DestroyFunction = (::FResourceDestroy)destroy_function;
    type->m_RecreateFunction = (::FResourceRecreate)recreate_function;

    return ValidateResourceType(type);
}

struct SResourceDependencyCallback
{
    FGetDependency  m_Callback;
    void*           m_CallbackContext;
};

static void ResourceDependencyCallback(void* _context, const dmResourceMounts::SGetDependenciesResult* result)
{
    SResourceDependencyCallback* context = (SResourceDependencyCallback*)_context;
    // Opportunity to check status in the resources (e.g. ref count to see if it's loaded)

    dmResource::SGetDependenciesResult out;
    out.m_UrlHash           = result->m_UrlHash;
    out.m_HashDigest        = result->m_HashDigest;
    out.m_HashDigestLength  = result->m_HashDigestLength;
    out.m_Missing           = result->m_Missing;

    context->m_Callback(context->m_CallbackContext, &out);
}

dmResource::Result GetDependencies(const dmResource::HFactory factory, const SGetDependenciesParams* _params, FGetDependency callback, void* callback_context)
{
    SResourceDependencyCallback ctx;
    ctx.m_Callback = callback;
    ctx.m_CallbackContext = callback_context;

    dmResourceMounts::SGetDependenciesParams params;
    params.m_UrlHash                = _params->m_UrlHash;
    params.m_OnlyMissing            = _params->m_OnlyMissing;
    params.m_Recursive              = _params->m_Recursive;
    params.m_IncludeRequestedUrl    = _params->m_IncludeRequestedUrl;
    return dmResourceMounts::GetDependencies(factory->m_Mounts, &params, ResourceDependencyCallback, &ctx);
}

dmResourceProvider::HArchive GetBaseArchive(HFactory factory)
{
    return factory->m_BaseArchiveMount;
}

Result LoadResourceToBufferWithOffset(HFactory factory, const char* path, const char* original_name, uint32_t offset, uint32_t size, uint32_t* resource_size, uint32_t* buffer_size, LoadBufferType* buffer)
{
    DM_PROFILE(__FUNCTION__);
    DM_PROFILE_DYN(original_name, 0);

    char normalized_path[RESOURCE_PATH_MAX];
    GetCanonicalPath(path, normalized_path, sizeof(normalized_path)); // normalize the path

    // Let's find the resource in the current mounts

    dmhash_t normalized_path_hash = dmHashString64(normalized_path);
    // TODO: It might be good to get the HMount for the resource, and use that for both GetResourceSize and ReadResource
    // Otherwise, there's a small chance of a race condition between the two calls. (i.e. a mount gets added or removed)

    uint32_t file_size; // The full size of the resources
    dmResource::Result r = dmResourceMounts::GetResourceSize(factory->m_Mounts, normalized_path_hash, normalized_path, &file_size);
    if (r == dmResource::RESULT_OK)
    {
        *resource_size = file_size;

        uint32_t bytes_to_read = file_size;
        bool is_streaming = false;
        if (size != RESOURCE_INVALID_PRELOAD_SIZE)
        {
            bytes_to_read = dmMath::Min(file_size, size);
            is_streaming = true;
        }

        // Empty serialized resources still need a valid pointer for their decoder.
        const uint32_t required_size = dmMath::Max(bytes_to_read, 1u);
        buffer->EnsureSize(required_size);
        if (buffer->Size() < required_size)
        {
            return RESULT_OUT_OF_MEMORY;
        }

        // Only actually read the resource if we requested any bytes
        uint32_t nread = 0;
        if (bytes_to_read > 0)
        {
            if (is_streaming)
            {
                // no decryption or decompressing is done on these resources
                r = dmResourceMounts::ReadResourcePartial(factory->m_Mounts, normalized_path_hash, normalized_path, offset, bytes_to_read, (uint8_t*)buffer->Begin(), &nread);
            }
            else
            {
                // The non streaming code path supports unpacking compressed resources
                r = dmResourceMounts::ReadResource(factory->m_Mounts, normalized_path_hash, normalized_path, (uint8_t*)buffer->Begin(), buffer->Size());
                nread = buffer->Size();
            }
        }

        if (r == dmResource::RESULT_OK)
        {
            buffer->SetSize(nread); // If we read fewer bytes than previously set
            *buffer_size = nread;
            return RESULT_OK;
        }
        else
        {
            buffer->SetSize(0);
        }
        return r;
    }
    return RESULT_RESOURCE_NOT_FOUND;
}

Result LoadResourceToBuffer(HFactory factory, const char* path, const char* original_name, uint32_t preload_size, uint32_t* resource_size, uint32_t* buffer_size, LoadBufferType* buffer)
{
    uint32_t offset = 0;
    return LoadResourceToBufferWithOffset(factory, path, original_name, offset, preload_size, resource_size, buffer_size, buffer);
}

// Assumes m_LoadMutex is already held
static Result LoadResource(HFactory factory, const char* path, const char* original_name, uint32_t preload_size, void** buffer, uint32_t* buffer_size, uint32_t* resource_size)
{
    if (factory->m_Buffer.Capacity() != DEFAULT_BUFFER_SIZE) {
        DM_MEMORY_SCOPE("Resource/LoadBuffer");
        factory->m_Buffer.SetCapacity(DEFAULT_BUFFER_SIZE);
    }
    factory->m_Buffer.SetSize(0);
    uint32_t offset = 0;
    Result r = LoadResourceToBufferWithOffset(factory, path, original_name, offset, preload_size, resource_size, buffer_size, &factory->m_Buffer);
    if (r == RESULT_OK)
    {
        *buffer = factory->m_Buffer.Begin();
    }
    else
    {
        *buffer = 0;
    }
    return r;
}

Result LoadResource(HFactory factory, const char* path, const char* original_name, void** buffer, uint32_t* buffer_size, uint32_t* resource_size)
{
    return LoadResource(factory, path, original_name, RESOURCE_INVALID_PRELOAD_SIZE, buffer, buffer_size, resource_size);
}

const char* GetExtFromPath(const char* path)
{
    const char* result = strrchr(path, '.');
    if (result)
    {
        while(result[0] == '.')
            result++;
    }
    return result;
}

static Result CheckAndGetResourceFromPath(HFactory factory, dmhash_t canonical_path_hash, void** resource_out)
{
    *resource_out = 0;

    // Try to get from already loaded resources
    ResourceDescriptor* rd = factory->m_Resources->Get(canonical_path_hash);
    if (rd)
    {
        assert(factory->m_ResourceToHash->Get((uintptr_t) rd->m_Resource));
        Result result = RecordResourceLoadGet(factory->m_LoadContext, canonical_path_hash);
        if (result != RESULT_OK)
            return result;
        rd->m_ReferenceCount++;
        *resource_out = rd->m_Resource;
        return RESULT_OK;
    }

    if (factory->m_Resources->Full())
    {
        dmLogError("The max number of resources (%d) has been passed, tweak \"%s\" in the config file.", factory->m_Resources->Capacity(), MAX_RESOURCES_KEY);
        return RESULT_OUT_OF_RESOURCES;
    }

    return RESULT_RESOURCE_NOT_FOUND;
}

static Result CheckAndGetResourceTypeFromPath(HFactory factory, const char* canonical_path, HResourceType* resource_type_out)
{
    const char* ext = GetExtFromPath(canonical_path);

    if (!ext)
    {
        dmLogWarning("Unable to load resource: '%s'. Missing file extension.", canonical_path);
        return RESULT_MISSING_FILE_EXTENSION;
    }

    ResourceType* resource_type = FindResourceType(factory, ext);
    if (resource_type == 0)
    {
        dmLogError("Unknown resource type: %s", ext);
        return RESULT_UNKNOWN_RESOURCE_TYPE;
    }

    *resource_type_out = resource_type;

    return RESULT_OK;
}

Result CreateResourcePartial(HFactory factory, HResourceType type, const char* name, void* data, uint32_t data_size, uint32_t file_size, void** resource)
{
    assert(name);
    assert(resource);

    DM_PROFILE(__FUNCTION__);

    *resource = 0;
    Result chk = CheckSuppliedResourcePath(name);
    if (chk != RESULT_OK)
        return chk;
    char canonical_path[RESOURCE_PATH_MAX];
    GetCanonicalPath(name, canonical_path, sizeof(canonical_path));
    dmhash_t canonical_path_hash = dmHashString64(canonical_path);
    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        Result result = CheckAndGetResourceFromPath(factory, canonical_path_hash, resource);
        if (result != RESULT_RESOURCE_NOT_FOUND && result != RESULT_PENDING)
            return result;
    }
    if (!type)
    {
        Result result = CheckAndGetResourceTypeFromPath(factory, canonical_path, &type);
        if (result != RESULT_OK)
            return result;
    }
    return LoadResourceSync(factory, name, type, data, data_size, file_size, true, resource);
}

Result CreateResource(HFactory factory, const char* name, void* data, uint32_t data_size, void** resource)
{
    return CreateResourcePartial(factory, 0, name, data, data_size, data_size, resource);
}

Result GetWithExt(HFactory factory, const char* path, const char* ext, void** resource)
{
    assert(path);
    assert(resource);
    *resource = 0;

    Result chk = CheckSuppliedResourcePath(path);
    if (chk != RESULT_OK)
        return chk;

    if (ext != 0)
    {
        const char* path_ext = GetExtFromPath(path);
        if (strcmp(path_ext, ext) != 0)
        {
            return RESULT_INVALID_FILE_EXTENSION;
        }
    }

    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        char canonical_path[RESOURCE_PATH_MAX];
        GetCanonicalPath(path, canonical_path, sizeof(canonical_path));
        Result result = CheckAndGetResourceFromPath(factory, dmHashString64(canonical_path), resource);
        if (result != RESULT_RESOURCE_NOT_FOUND && result != RESULT_PENDING)
            return result;
    }

    return LoadResourceSync(factory, path, 0, 0, 0, 0, false, resource);
}

Result Get(HFactory factory, const char* path, void** resource)
{
    return GetWithExt(factory, path, 0, resource);
}

ResourceDescriptor* FindByHash(HFactory factory, uint64_t canonical_path_hash)
{
    return factory->m_Resources->Get(canonical_path_hash);
}

Result GetWithExt(HFactory factory, dmhash_t path_hash, dmhash_t ext_hash, void** resource)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    ResourceDescriptor* rd = FindByHash(factory, path_hash);
    if (!rd)
    {
        return RESULT_RESOURCE_NOT_FOUND;
    }
    if (ext_hash && rd->m_ResourceType->m_ExtensionHash != ext_hash)
    {
        return RESULT_INVALID_FILE_EXTENSION;
    }
    Result result = RecordResourceLoadGet(factory->m_LoadContext, path_hash);
    if (result != RESULT_OK)
        return result;
    dmResource::IncRef(factory, rd->m_Resource);
    *resource = rd->m_Resource;
    return RESULT_OK;
}

Result Get(HFactory factory, dmhash_t path_hash, void** resource)
{
    return GetWithExt(factory, path_hash, 0, resource);
}

Result InsertResource(HFactory factory, const char* path, uint64_t canonical_path_hash, ResourceDescriptor* descriptor)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    if (factory->m_Resources->Full())
    {
        dmLogError("The max number of resources (%d) has been passed, tweak \"%s\" in the config file.", factory->m_Resources->Capacity(), MAX_RESOURCES_KEY);
        return RESULT_OUT_OF_RESOURCES;
    }

    assert(descriptor->m_Resource);
    assert(descriptor->m_ReferenceCount == 1);

    descriptor->m_Version = IncreaseVersion(factory);
    factory->m_Resources->Put(canonical_path_hash, *descriptor);
    factory->m_ResourceToHash->Put((uintptr_t) descriptor->m_Resource, canonical_path_hash);
    if (factory->m_ResourceHashToFilename)
    {
        char canonical_path[RESOURCE_PATH_MAX];
        GetCanonicalPath(path, canonical_path, sizeof(canonical_path));
        factory->m_ResourceHashToFilename->Put(canonical_path_hash, strdup(canonical_path));
    }

    return RESULT_OK;
}

Result GetRaw(HFactory factory, const char* name, void** resource, uint32_t* resource_size)
{
    DM_PROFILE(__FUNCTION__);

    assert(name);
    assert(resource);
    assert(resource_size);

    *resource = 0;
    *resource_size = 0;

    Result chk = CheckSuppliedResourcePath(name);
    if (chk != RESULT_OK)
        return chk;

    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);

    char canonical_path[RESOURCE_PATH_MAX];
    GetCanonicalPath(name, canonical_path, sizeof(canonical_path));

    void* buffer;
    uint32_t buffer_size;
    uint32_t _resource_size;
    Result result = LoadResource(factory, canonical_path, name, RESOURCE_INVALID_PRELOAD_SIZE, &buffer, &buffer_size, &_resource_size);

    if (result == RESULT_OK) {
        *resource = malloc(buffer_size);
        assert(buffer == factory->m_Buffer.Begin());
        assert(buffer_size == _resource_size);
        memcpy(*resource, buffer, buffer_size);
        *resource_size = buffer_size;
    }
    return result;
}

static Result DestroyPreviousResource(HFactory factory, ResourceDescriptor* rd)
{
    ResourceType* resource_type = rd->m_ResourceType;
    rd->m_Resource = rd->m_PrevResource;
    ResourceDestroyParams params;
    params.m_Factory = factory;
    params.m_Type = resource_type;
    params.m_Context = resource_type->m_Context;
    params.m_Resource = rd;
    Result result;
    {
        DM_MEMORY_SCOPE("Resource/Destroy");
        DM_PROFILE("ResourceDestroy");
        DM_PROFILE_DYN(resource_type->m_Extension, 0);
        result = (Result)resource_type->m_DestroyFunction(&params);
    }
    return result;
}

static void GetLoadedResourcePath(HFactory factory, dmhash_t name_hash, char* buffer, uint32_t buffer_size)
{
    if (!GetResourceLoadPath(GetLoadContext(factory), name_hash, buffer, buffer_size))
    {
        dmStrlCpy(buffer, dmHashReverseSafe64(name_hash), buffer_size);
    }
}

// Keep callbacks under scheduler ownership, with table locks only around lookup
// and publication. Recreate may synchronously load a new dependency on any caller.
// With restore_version set, the GPU data is restored in place from the unchanged original bytes. Returns RESULT_OK
// without restoring anything if the resource with that version was released or replaced.
static Result RecreateResource(HFactory factory, dmhash_t path_hash, const char* filename, const void* data, uint32_t data_size, const void* message, HResourceDescriptor* out_descriptor, const uint16_t* restore_version)
{
    const bool graphics_restore = restore_version != 0;
    RecreateContext* recreate = BeginResourceRecreate(GetLoadContext(factory), path_hash, graphics_restore);
    if (!recreate)
    {
        if (out_descriptor)
            *out_descriptor = 0;
        return RESULT_PENDING;
    }
    ResourceDescriptor descriptor = {};
    ResourceDescriptor* rd;
    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        rd = factory->m_Resources->Get(path_hash);
        if (rd && graphics_restore && (rd->m_Version != *restore_version || rd->m_CreatedFromMemory))
        {
            rd = 0;
        }
        if (rd)
        {
            IncRef(factory, rd);
            descriptor = *rd;
        }
        if (out_descriptor)
            *out_descriptor = rd;
    }
    if (!rd)
    {
        {
            DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
            CommitResourceRecreate(recreate, RESULT_RESOURCE_NOT_FOUND, 0);
        }
        EndResourceRecreate(recreate);
        return graphics_restore ? RESULT_OK : RESULT_RESOURCE_NOT_FOUND;
    }

    // Release builds have no reload filename table, so take the path the loader kept
    char restore_name[RESOURCE_PATH_MAX];
    if (graphics_restore)
    {
        GetLoadedResourcePath(factory, path_hash, restore_name, sizeof(restore_name));
    }

    ResourceType* resource_type = descriptor.m_ResourceType;
    Result result = resource_type->m_RecreateFunction ? RESULT_OK : RESULT_NOT_SUPPORTED;
    LoadBufferType buffer;
    uint32_t buffer_size = data_size;
    uint32_t resource_size = data_size;
    if (result == RESULT_OK && filename)
    {
        uint32_t preload_size = ResourceTypeIsStreaming(resource_type) ? ResourceTypeGetPreloadSize(resource_type) : RESOURCE_INVALID_PRELOAD_SIZE;
        result = LoadResourceToBuffer(factory, filename, filename, preload_size, &resource_size, &buffer_size, &buffer);
        data = buffer.Begin();
    }
    else if (result == RESULT_OK && graphics_restore)
    {
        result = LoadResourceToBuffer(factory, restore_name, restore_name, RESOURCE_INVALID_PRELOAD_SIZE, &resource_size, &buffer_size, &buffer);
        data = buffer.Begin();
    }
    if (result == RESULT_OK)
    {
        ResourceRecreateParams params = {};
        params.m_Factory = factory;
        params.m_Type = resource_type;
        params.m_Context = resource_type->m_Context;
        params.m_Message = message;
        params.m_Buffer = data;
        params.m_BufferSize = buffer_size;
        params.m_FileSize = resource_size;
        params.m_IsBufferPartial = buffer_size != resource_size;
        params.m_Resource = &descriptor;
        params.m_Filename = graphics_restore ? restore_name : filename;
        params.m_FilenameHash = path_hash;
        params.m_IsGraphicsRestore = graphics_restore;
        descriptor.m_PrevResource = 0;
        {
            DM_MEMORY_SCOPE("Resource/Recreate");
            DM_PROFILE("ResourceRecreate");
            DM_PROFILE_DYN(filename ? filename : dmHashReverseSafe64(path_hash), 0);
            result = (Result)resource_type->m_RecreateFunction(&params);
        }
    }
    {
        // Publish descriptor identity and graph readiness under the same table
        // lock used by lookups. Commit does not invoke resource callbacks.
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        if (result == RESULT_OK)
        {
            if (rd->m_Resource != descriptor.m_Resource)
            {
                factory->m_ResourceToHash->Erase((uintptr_t)rd->m_Resource);
                factory->m_ResourceToHash->Put((uintptr_t)descriptor.m_Resource, path_hash);
            }
            rd->m_Resource = descriptor.m_Resource;
            rd->m_PrevResource = descriptor.m_PrevResource;
            rd->m_ResourceSize = descriptor.m_ResourceSize;
            if (filename || graphics_restore)
            {
                rd->m_Version = IncreaseVersion(factory);
                rd->m_ResourceSizeOnDisc = buffer_size;
            }
        }
        CommitResourceRecreate(recreate, result, rd);
    }
    if (result == RESULT_OK)
    {
        // A graphics restore does not notify reload listeners: they are unavailable in release builds and
        // component correctness relies on the graphics handle indirection, not on reload notifications.
        if (factory->m_ResourceReloadedCallbacks && !graphics_restore)
        {
            for (uint32_t i = 0; i < factory->m_ResourceReloadedCallbacks->Size(); ++i)
            {
                ResourceReloadedCallbackPair& pair = (*factory->m_ResourceReloadedCallbacks)[i];
                ResourceReloadedParams params;
                params.m_UserData = pair.m_UserData;
                params.m_Resource = rd;
                params.m_Filename = filename;
                params.m_FilenameHash = path_hash;
                params.m_Type = resource_type;
                pair.m_Callback(&params);
            }
        }
        if (rd->m_PrevResource)
        {
            // Reload callbacks can update the published descriptor before destruction.
            descriptor.m_PrevResource = rd->m_PrevResource;
            descriptor.m_ResourceSize = rd->m_ResourceSize;
            result = DestroyPreviousResource(factory, &descriptor);
            rd->m_PrevResource = 0;
        }
    }
    // The temporary reference belongs to the descriptor. Its current resource
    // now has the reverse lookup, including when Recreate replaced the pointer.
    Release(factory, rd->m_Resource);
    EndResourceRecreate(recreate);
    return result;
}

Result BeginResourceMutation(HFactory factory)
{
    return factory->m_BeginMutation ? factory->m_BeginMutation(factory->m_MutationContext) : RESULT_OK;
}

void EndResourceMutation(HFactory factory)
{
    if (factory->m_EndMutation)
    {
        factory->m_EndMutation(factory->m_MutationContext);
    }
}

static Result DoRecreateResource(HFactory factory, dmhash_t path_hash, const char* filename, const void* data, uint32_t data_size, const void* message, HResourceDescriptor* out_descriptor, const uint16_t* restore_version)
{
    Result result = BeginResourceMutation(factory);
    if (result != RESULT_OK)
    {
        if (out_descriptor)
        {
            *out_descriptor = 0;
        }

        return result;
    }

    // Keep nested loads, reload callbacks and old-resource destruction inside the
    // scope. Enter before taking scheduler ownership so external readers can finish.
    result = RecreateResource(factory, path_hash, filename, data, data_size, message, out_descriptor, restore_version);
    EndResourceMutation(factory);
    return result;
}

Result ReloadResource(HFactory factory, const char* name, HResourceDescriptor* out_descriptor)
{
    char canonical_path[RESOURCE_PATH_MAX];
    GetCanonicalPath(name, canonical_path, sizeof(canonical_path));
    dmResourceMounts::InvalidateFileCache(factory->m_Mounts, dmHashString64(canonical_path), canonical_path);
    Result result = DoRecreateResource(factory, dmHashString64(canonical_path), name, 0, 0, 0, out_descriptor, 0);

    switch (result)
    {
        case RESULT_OK:
            dmLogInfo("%s was successfully reloaded.", name);
            break;
        case RESULT_OUT_OF_MEMORY:
            dmLogError("Not enough memory to reload %s.", name);
            break;
        case RESULT_FORMAT_ERROR:
        case RESULT_CONSTANT_ERROR:
            dmLogError("%s has invalid format and could not be reloaded.", name);
            break;
        case RESULT_RESOURCE_NOT_FOUND:
            dmLogError("Failed to reload '%s': a resource was not found.", name);
            break;
        case RESULT_NOT_SUPPORTED:
            dmLogWarning("Reloading of resource %s not supported.", name);
            break;
        default:
            dmLogWarning("%s could not be reloaded, unknown error: %d.", name, result);
            break;
    }

    return result;
}

struct ReloadItem
{
    dmhash_t m_NameHash;
    uint16_t m_Version;
    uint8_t  m_Order;
};

struct ReloadJob
{
    HFactory            m_Factory;
    dmArray<ReloadItem> m_Items; // sorted by m_Order
    uint32_t            m_Done;
    uint32_t            m_TypeFlag;
};

static void CollectReloadItem(ReloadJob* job, const dmhash_t* name_hash, ResourceDescriptor* rd)
{
    const ResourceType* type = rd->m_ResourceType;
    // A resource created from memory has no bytes in any mount to read again
    if (!(type->m_Flags & job->m_TypeFlag) || rd->m_CreatedFromMemory)
    {
        return;
    }
    if (job->m_Items.Full())
    {
        job->m_Items.OffsetCapacity(64);
    }
    ReloadItem item = { *name_hash, rd->m_Version, type->m_GraphicsRestoreOrder };
    job->m_Items.Push(item);
}

static bool CompareReloadItems(const ReloadItem& a, const ReloadItem& b)
{
    return a.m_Order < b.m_Order;
}

HReloadJob ReloadResourcesWithFlag(HFactory factory, ResourceTypeFlag type_flag)
{
    ReloadJob* job  = new ReloadJob();
    job->m_Factory  = factory;
    job->m_Done     = 0;
    job->m_TypeFlag = type_flag;
    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        factory->m_Resources->Iterate<>(&CollectReloadItem, job);
    }
    std::sort(job->m_Items.Begin(), job->m_Items.End(), CompareReloadItems);
    return job;
}

bool UpdateReloadJob(HReloadJob job, uint64_t budget_us, uint32_t* done, uint32_t* total)
{
    const uint64_t start = dmTime::GetMonotonicTime();
    const uint32_t count = job->m_Items.Size();
    while (job->m_Done < count)
    {
        const ReloadItem& item = job->m_Items[job->m_Done];
        Result result = DoRecreateResource(job->m_Factory, item.m_NameHash, 0, 0, 0, 0, 0, &item.m_Version);
        if (result == RESULT_PENDING)
        {
            // Another recreate of this resource is in flight, retry it in the next update
            break;
        }
        // A failed resource doesn't stop the rest
        if (result != RESULT_OK)
        {
            char path[RESOURCE_PATH_MAX];
            GetLoadedResourcePath(job->m_Factory, item.m_NameHash, path, sizeof(path));
            if (result == RESULT_RESOURCE_NOT_FOUND)
            {
                dmLogWarning("Skipped resource %s during context restore: it isn't in any mount. Mount the archive it was loaded from before render.reload_resources().", path);
            }
            else
            {
                dmLogWarning("Failed to recreate resource %s during context restore (%s)", path, ResultToString(result));
            }
        }
        ++job->m_Done;

        if (dmTime::GetMonotonicTime() - start >= budget_us)
        {
            break;
        }
    }

    *done  = job->m_Done;
    *total = count;
    return job->m_Done == count;
}

void DeleteReloadJob(HReloadJob job)
{
    delete job;
}

Result SetResource(HFactory factory, uint64_t hashed_name, void* data, uint32_t datasize)
{
    DM_PROFILE(__FUNCTION__);
    assert(data);
    assert(datasize > 0);
    return DoRecreateResource(factory, hashed_name, 0, data, datasize, 0, 0, 0);
}

Result SetResource(HFactory factory, uint64_t hashed_name, void* message)
{
    DM_PROFILE(__FUNCTION__);
    assert(message);
    return DoRecreateResource(factory, hashed_name, 0, 0, 0, message, 0, 0);
}

Result GetType(HFactory factory, void* resource, HResourceType* type)
{
    assert(type);

    uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t) resource);
    if (!resource_hash)
    {
        return RESULT_NOT_LOADED;
    }

    ResourceDescriptor* rd = factory->m_Resources->Get(*resource_hash);
    assert(rd);
    assert(rd->m_ReferenceCount > 0);
    *type = rd->m_ResourceType;

    return RESULT_OK;
}

Result GetTypeFromExtensionHash(HFactory factory, dmhash_t extension_hash, HResourceType* type)
{
    assert(type);

    ResourceType* resource_type = FindResourceTypeByHash(factory, extension_hash);
    if (resource_type)
    {
        *type = resource_type;
        return RESULT_OK;
    }
    else
    {
        return RESULT_UNKNOWN_RESOURCE_TYPE;
    }
}

Result GetTypeFromExtension(HFactory factory, const char* extension, HResourceType* type)
{
    return GetTypeFromExtensionHash(factory, dmHashString64(extension), type);
}

Result GetExtensionFromType(HFactory factory, HResourceType type, const char** extension)
{
    for (uint32_t i = 0; i < factory->m_ResourceTypesCount; ++i)
    {
        ResourceType* rt = &factory->m_ResourceTypes[i];

        if (rt == type)
        {
            *extension = rt->m_Extension;
            return RESULT_OK;
        }
    }

    *extension = 0;
    return RESULT_UNKNOWN_RESOURCE_TYPE;
}


Result GetDescriptorByHash(HFactory factory, dmhash_t path_hash, HResourceDescriptor* descriptor)
{
    ResourceDescriptor* tmp_descriptor = factory->m_Resources->Get(path_hash);
    if (tmp_descriptor)
    {
        *descriptor = tmp_descriptor;
        return RESULT_OK;
    }
    return RESULT_NOT_LOADED;
}

Result GetDescriptor(HFactory factory, const char* name, HResourceDescriptor* descriptor)
{
    char canonical_path[RESOURCE_PATH_MAX];
    GetCanonicalPath(name, canonical_path, sizeof(canonical_path));

    uint64_t canonical_path_hash = dmHashBuffer64(canonical_path, strlen(canonical_path));
    return GetDescriptorByHash(factory, canonical_path_hash, descriptor);
}

Result GetDescriptorWithExt(HFactory factory, uint64_t hashed_name, const uint64_t* exts, uint32_t ext_count, HResourceDescriptor* descriptor)
{
    ResourceDescriptor* tmp_descriptor = factory->m_Resources->Get(hashed_name);
    if (!tmp_descriptor) {
        return RESULT_NOT_LOADED;
    }

    ResourceType* type = (ResourceType*) tmp_descriptor->m_ResourceType;
    bool ext_match = ext_count == 0;
    if (!ext_match) {
        for (uint32_t i = 0; i < ext_count; ++i) {
            if (type->m_ExtensionHash == exts[i]) {
                ext_match = true;
                break;
            }
        }
    }
    if (ext_match) {
        *descriptor = tmp_descriptor;
        return RESULT_OK;
    } else {
        return RESULT_INVALID_FILE_EXTENSION;
    }
}

void IncRef(HFactory factory, HResourceDescriptor rd)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    (void)factory;
    assert(rd);
    assert(rd->m_ReferenceCount > 0);
    ++rd->m_ReferenceCount;
}

void IncRef(HFactory factory, void* resource)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t) resource);
    assert(resource_hash);

    ResourceDescriptor* rd = factory->m_Resources->Get(*resource_hash);
    IncRef(factory, rd);
}

void* AcquireResourceReference(HFactory factory, dmhash_t path)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    ResourceDescriptor* rd = factory->m_Resources->Get(path);
    IncRef(factory, rd);
    return rd->m_Resource;
}

uint16_t GetVersion(HFactory factory, void* resource)
{
    uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t) resource);
    assert(resource_hash);

    ResourceDescriptor* rd = factory->m_Resources->Get(*resource_hash);
    assert(rd);
    return rd->m_Version;
}

// For unit testing
uint32_t GetRefCount(HFactory factory, void* resource)
{
    uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t) resource);
    if(!resource_hash)
        return 0;
    ResourceDescriptor* rd = factory->m_Resources->Get(*resource_hash);
    assert(rd);
    return rd->m_ReferenceCount;
}

uint32_t GetRefCount(HFactory factory, dmhash_t identifier)
{
    ResourceDescriptor* rd = factory->m_Resources->Get(identifier);
    if(!rd)
        return 0;
    return rd->m_ReferenceCount;
}

static void DoReleaseResource(HFactory factory, void* resource, dmhash_t hash)
{
    DM_PROFILE("Release");
    ResourceDescriptor descriptor;
    {
        DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
        if (resource)
        {
            uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t)resource);
            assert(resource_hash);
            hash = *resource_hash;
        }
        ResourceDescriptor* rd = factory->m_Resources->Get(hash);
        assert(rd && rd->m_ReferenceCount);
        resource = rd->m_Resource;
        ResourceType* type = rd->m_ResourceType;
        if (rd->m_ReferenceCount == 1 && type->m_IsDestroyOwner && !type->m_IsDestroyOwner(type->m_Context))
        {
            // Transfer the last reference without retiring the descriptor. A new
            // Get can share it and a reload can replace its pointer before release.
            if (factory->m_DeferredReleases.Full())
            {
                factory->m_DeferredReleases.OffsetCapacity(16);
            }
            factory->m_DeferredReleases.Push(hash);
            dmAtomicStoreRelease32(&factory->m_HasDeferredReleases, 1);
            return;
        }

        if (--rd->m_ReferenceCount)
            return;
        if (RetainResourceLoadReference(factory->m_LoadContext, hash, resource))
        {
            rd->m_ReferenceCount = 1;
            return;
        }
        descriptor = *rd;
        factory->m_ResourceToHash->Erase((uintptr_t)resource);
        factory->m_Resources->Erase(hash);
        if (factory->m_ResourceHashToFilename)
        {
            const char** filename = factory->m_ResourceHashToFilename->Get(hash);
            assert(filename);
            free((void*)*filename);
            factory->m_ResourceHashToFilename->Erase(hash);
        }
    }
    // Destroy may release dependencies or load another resource. Retire the
    // descriptor first and release the table lock before entering type callbacks.
    DestroyResourceDescriptor(factory, &descriptor);
}

bool ReleaseIfShared(HFactory factory, void* resource)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    uint64_t* hash = factory->m_ResourceToHash->Get((uintptr_t)resource);
    assert(hash);
    ResourceDescriptor* rd = factory->m_Resources->Get(*hash);
    assert(rd && rd->m_ReferenceCount);
    if (rd->m_ReferenceCount == 1)
    {
        return false;
    }
    --rd->m_ReferenceCount;
    return true;
}

void Release(HFactory factory, void* resource)
{
    assert(resource);
    DoReleaseResource(factory, resource, 0);
}

void ReleaseResourceReference(HFactory factory, dmhash_t path)
{
    DoReleaseResource(factory, 0, path);
}

void RegisterResourceReloadedCallback(HFactory factory, FResourceReloadedCallback callback, void* user_data)
{
    if (factory->m_ResourceReloadedCallbacks)
    {
        if (factory->m_ResourceReloadedCallbacks->Full())
        {
            factory->m_ResourceReloadedCallbacks->SetCapacity(factory->m_ResourceReloadedCallbacks->Capacity() + 128);
        }
        ResourceReloadedCallbackPair pair;
        pair.m_Callback = callback;
        pair.m_UserData = user_data;
        factory->m_ResourceReloadedCallbacks->Push(pair);
    }
}

void UnregisterResourceReloadedCallback(HFactory factory, FResourceReloadedCallback callback, void* user_data)
{
    if (factory->m_ResourceReloadedCallbacks)
    {
        uint32_t i = 0;
        uint32_t size = factory->m_ResourceReloadedCallbacks->Size();
        while (i < size)
        {
            ResourceReloadedCallbackPair& pair = (*factory->m_ResourceReloadedCallbacks)[i];
            if (pair.m_Callback == callback && pair.m_UserData == user_data)
            {
                factory->m_ResourceReloadedCallbacks->EraseSwap(i);
                --size;
            }
            else
            {
                ++i;
            }
        }
    }
}

Result GetPath(HFactory factory, const void* resource, uint64_t* hash)
{
    uint64_t* resource_hash = factory->m_ResourceToHash->Get((uintptr_t)resource);
    if( resource_hash ) {
        *hash = *resource_hash;
        return RESULT_OK;
    }
    *hash = 0;
    return RESULT_RESOURCE_NOT_FOUND;
}

Result AddFile(HFactory factory, const char* path, uint32_t size, const void* resource)
{
    dmResourceMounts::HContext mounts = GetMountsContext(factory);
    return dmResourceMounts::AddFile(mounts, dmHashString64(path), size, resource);
}

Result RemoveFile(HFactory factory, const char* path)
{
    dmResourceMounts::HContext mounts = GetMountsContext(factory);
    return dmResourceMounts::RemoveFile(mounts, dmHashString64(path));
}

HJobContext GetJobThread(const dmResource::HFactory factory)
{
    return factory->m_JobThreadContext;
}

LoadContext* GetLoadContext(HFactory factory)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    if (!factory->m_LoadContext)
        factory->m_LoadContext = NewLoadContext(factory);
    return factory->m_LoadContext;
}

HJobContext GetPreloadJobContext(HFactory factory)
{
    if (factory->m_JobThreadContext)
        return factory->m_JobThreadContext;

    if (!factory->m_PreloadJobContext)
    {
        JobSystemCreateParams params = {};
        params.m_ThreadNamePrefix = "ResourceJob";
        params.m_ThreadCount = 1;
        factory->m_PreloadJobContext = JobSystemCreate(&params);
    }
    return factory->m_PreloadJobContext;
}

dmMutex::HMutex GetLoadMutex(const dmResource::HFactory factory)
{
    return factory->m_LoadMutex;
}

dmResourceMounts::HContext GetMountsContext(const dmResource::HFactory factory)
{
    return factory->m_Mounts;
}

void ReleaseBuiltinsArchive(HFactory factory)
{
    if (factory->m_BuiltinMount)
    {
        dmResourceMounts::RemoveMount(factory->m_Mounts, factory->m_BuiltinMount);
        dmResourceProvider::Unmount(factory->m_BuiltinMount);
        factory->m_BuiltinMount = 0;
    }
}

struct ResourceIteratorCallbackInfo
{
    FResourceIterator   m_Callback;
    void*               m_Context;
    bool                m_ShouldContinue;
};

static void ResourceIteratorCallback(ResourceIteratorCallbackInfo* callback, const dmhash_t* id, ResourceDescriptor* resource)
{
    IteratorResource info;
    info.m_Id           = resource->m_NameHash;
    info.m_SizeOnDisc   = resource->m_ResourceSizeOnDisc;
    info.m_Size         = resource->m_ResourceSize ? resource->m_ResourceSize : resource->m_ResourceSizeOnDisc; // default to the size on disc if no in memory size was specified
    info.m_RefCount     = resource->m_ReferenceCount;
    info.m_LoadTimings  = resource->m_LoadTimings;

    if (callback->m_ShouldContinue)
    {
        callback->m_ShouldContinue = callback->m_Callback(info, callback->m_Context);
    }
}

void IterateResources(HFactory factory, FResourceIterator callback, void* user_ctx)
{
    DM_MUTEX_SCOPED_LOCK(factory->m_LoadMutex);
    ResourceIteratorCallbackInfo callback_info = {callback, user_ctx, true};
    factory->m_Resources->Iterate<>(&ResourceIteratorCallback, &callback_info);
}

const char* ResultToString(Result r)
{
    #define DM_RESOURCE_RESULT_TO_STRING_CASE(x) case RESULT_##x: return #x;
    switch (r)
    {
        DM_RESOURCE_RESULT_TO_STRING_CASE(OK);
        DM_RESOURCE_RESULT_TO_STRING_CASE(INVALID_DATA);
        DM_RESOURCE_RESULT_TO_STRING_CASE(DDF_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(RESOURCE_NOT_FOUND);
        DM_RESOURCE_RESULT_TO_STRING_CASE(MISSING_FILE_EXTENSION);
        DM_RESOURCE_RESULT_TO_STRING_CASE(ALREADY_REGISTERED);
        DM_RESOURCE_RESULT_TO_STRING_CASE(INVAL);
        DM_RESOURCE_RESULT_TO_STRING_CASE(UNKNOWN_RESOURCE_TYPE);
        DM_RESOURCE_RESULT_TO_STRING_CASE(OUT_OF_MEMORY);
        DM_RESOURCE_RESULT_TO_STRING_CASE(IO_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(NOT_LOADED);
        DM_RESOURCE_RESULT_TO_STRING_CASE(OUT_OF_RESOURCES);
        DM_RESOURCE_RESULT_TO_STRING_CASE(STREAMBUFFER_TOO_SMALL);
        DM_RESOURCE_RESULT_TO_STRING_CASE(FORMAT_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(CONSTANT_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(NOT_SUPPORTED);
        DM_RESOURCE_RESULT_TO_STRING_CASE(RESOURCE_LOOP_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(PENDING);
        DM_RESOURCE_RESULT_TO_STRING_CASE(VERSION_MISMATCH);
        DM_RESOURCE_RESULT_TO_STRING_CASE(SIGNATURE_MISMATCH);
        DM_RESOURCE_RESULT_TO_STRING_CASE(UNKNOWN_ERROR);
        DM_RESOURCE_RESULT_TO_STRING_CASE(TOO_MANY_COMPONENTS);
        default: break;
    }
    #undef DM_RESOURCE_RESULT_TO_STRING_CASE
    return "RESULT_UNDEFINED";
}

} // namespace dmResource

// The C interface
void ResourceRegisterReloadedCallback(HResourceFactory factory, FResourceReloadedCallback callback, void* user_data)
{
    dmResource::RegisterResourceReloadedCallback(factory, callback, user_data);
}

void ResourceUnregisterReloadedCallback(HResourceFactory factory, FResourceReloadedCallback callback, void* user_data)
{
    dmResource::UnregisterResourceReloadedCallback(factory, callback, user_data);
}

void ResourceRegisterDecryptionFunction(FResourceDecryption decrypt_resource)
{
   dmResource::RegisterResourceDecryptionFunction((dmResource::FDecryptResource)decrypt_resource);
}

ResourceResult ResourceGet(HResourceFactory factory, const char* path, void** resource)
{
    return (ResourceResult)dmResource::Get(factory, path, resource);
}

ResourceResult ResourceGetWithExt(HResourceFactory factory, const char* path, const char* ext, void** resource)
{
    return (ResourceResult)dmResource::GetWithExt(factory, path, ext, resource);
}

ResourceResult ResourceGetByHash(HResourceFactory factory, dmhash_t path_hash, void** resource)
{
    return (ResourceResult)dmResource::Get(factory, path_hash, resource);
}

ResourceResult ResourceGetByHashAndExt(HResourceFactory factory, dmhash_t path_hash, dmhash_t ext_hash, void** resource)
{
    return (ResourceResult)dmResource::GetWithExt(factory, path_hash, ext_hash, resource);
}

ResourceResult ResourceGetRaw(HResourceFactory factory, const char* name, void** resource, uint32_t* resource_size)
{
    return (ResourceResult)dmResource::GetRaw(factory, name, resource, resource_size);
}

ResourceResult ResourceGetDescriptor(HResourceFactory factory, const char* path, HResourceDescriptor* rd)
{
    return (ResourceResult)dmResource::GetDescriptor(factory, path, rd);
}

ResourceResult ResourceGetDescriptorByHash(HResourceFactory factory, dmhash_t path_hash, HResourceDescriptor* rd)
{
    return (ResourceResult)dmResource::GetDescriptorByHash(factory, path_hash, rd);
}

void ResourceRelease(HResourceFactory factory, void* resource)
{
    dmResource::Release(factory, resource);
}

bool ResourcePreloadHint(HResourcePreloadHintInfo info, const char* name)
{
    return dmResource::PreloadHint(info, name);
}

ResourceResult ResourceGetPath(HResourceFactory factory, const void* resource, dmhash_t* hash)
{
    return (ResourceResult)dmResource::GetPath(factory, resource, hash);
}

const char* ResourceGetExtFromPath(const char* path)
{
    return dmResource::GetExtFromPath(path);
}

uint32_t ResourceGetCanonicalPath(const char* path, char* buf, uint32_t buf_len)
{
    return dmResource::GetCanonicalPath(path, buf, buf_len);
}

ResourceResult ResourceCreateResource(HResourceFactory factory, const char* name, void* data, uint32_t data_size, void** resource)
{
    return (ResourceResult)dmResource::CreateResource(factory, name, data, data_size, resource);
}

ResourceResult ResourceAddFile(HResourceFactory factory, const char* path, uint32_t size, const void* resource)
{
    return (ResourceResult)dmResource::AddFile(factory, path, size, resource);
}

ResourceResult ResourceRemoveFile(HResourceFactory factory, const char* path)
{
    return (ResourceResult)dmResource::RemoveFile(factory, path);
}

ResourceResult ResourceGetTypeFromExtension(HResourceFactory factory, const char* extension, HResourceType* type)
{
    return (ResourceResult)dmResource::GetTypeFromExtension(factory, extension, type);
}

ResourceResult ResourceGetTypeFromExtensionHash(HResourceFactory factory, dmhash_t extension_hash, HResourceType* type)
{
    return (ResourceResult)dmResource::GetTypeFromExtensionHash(factory, extension_hash, type);
}
