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

#ifndef DM_RESOURCE_H
#define DM_RESOURCE_H

#include <stdint.h>
#include <dlib/array.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dlib/http/http_cache.h>
#include <dlib/jobsystem.h>
#include <dlib/message.h>
#include <dlib/mutex.h>

struct ResourceDescriptor;

#include <dmsdk/resource/resource.h>

static const uint32_t RESOURCE_INVALID_PRELOAD_SIZE = 0xFFFFFFFF;

typedef struct ResourcePreloader* HResourcePreloader;

namespace dmResourceArchive
{
    typedef struct ArchiveIndexContainer* HArchiveIndexContainer;
}

namespace dmResourceMounts
{
    typedef struct ResourceMountsContext* HContext;
}

namespace dmResourceProvider
{
    typedef struct Archive* HArchive;
}

namespace dmResourceDDF
{
    struct Reload;
}

namespace dmResource
{
    // This is both for the total resource path, ie m_UriParts.X concatenated with relative path
    const uint32_t RESOURCE_PATH_MAX = 1024;

    const uint16_t RESOURCE_VERSION_INVALID = 0xFFFF;

    /**
     * Configuration key used to tweak the max number of resources allowed.
     */
    extern const char* MAX_RESOURCES_KEY;

    extern const char* BUNDLE_INDEX_FILENAME;
    extern const char* BUNDLE_DATA_FILENAME;

    /**
     * Empty flags
     */
    #define RESOURCE_FACTORY_FLAGS_EMPTY            (0)

    /**
     * Enable resource reloading support. Both over files and http.
     */
    #define RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT (1 << 0)

    /**
     * Retain per-resource loading stage timings and log them at INFO level. Disabled by default.
     */
    #define RESOURCE_FACTORY_FLAGS_PROFILE (1 << 1)

    typedef dmArray<char> LoadBufferType;
    typedef HResourcePreloader HPreloader;

    Result RegisterTypes(HFactory factory, dmHashTable64<void*>* contexts);
    Result DeregisterTypes(HFactory factory, dmHashTable64<void*>* contexts);

    /**
     * Parameters to PreloaderCompleteCallback.
     */
    struct PreloaderCompleteCallbackParams
    {
        /// Factory handle
        HFactory m_Factory;
        /// User data supplied when the callback was registered
        void* m_UserData;
    };

    /**
     * Function called by UpdatePreloader when preoloading is complete and before postcreate callbacks are processed.
     * @param PreloaderCompleteCallbackParams parameters passed to callback function
     * @return true if succeeded
     * @see UpdatePreloader
     */
    typedef bool (*FPreloaderCompleteCallback)(const PreloaderCompleteCallbackParams* params);

    /**
     * Set default NewFactoryParams params
     * @param params
     */
    void SetDefaultNewFactoryParams(struct NewFactoryParams* params);

    struct EmbeddedResource
    {
        EmbeddedResource() : m_Data(NULL), m_Size(0)
        {

        }

        // Pointer to a resource. Set to NULL for no resource (default value)
        const void* m_Data;

        // Size of resource.
        uint32_t    m_Size;
    };

    /**
     * Progress external work while loading, outside the loader lock. Called on the
     * thread updating the preloader, including synchronous Get. Check thread ownership
     * before running thread-owned work. Do not start another synchronous resource load.
     */
    typedef void (*FResourceService)(void* context);

    /**
     * Finish external reads before changing a resource. Called on the requesting
     * thread, outside factory and loader locks. The callback must handle nested
     * changes and reads that have been recorded but not yet submitted.
     * @param context Factory mutation context
     * @return RESULT_OK to allow the change, or an error to leave the resource unchanged.
     *         Rejected input stays caller-owned and is not queued for retry.
     */
    typedef Result (*FResourceBeginMutation)(void* context);

    /**
     * Allow external reads again after a successful begin callback. Called once
     * after recreation, reload callbacks and old-resource destruction, even if the
     * change fails. Runs outside factory and loader locks.
     * @param context Factory mutation context
     */
    typedef void (*FResourceEndMutation)(void* context);

    /** New factory parameters. */
    struct NewFactoryParams
    {
        /// Maximum number of resource in factory. Default is 1024
        uint32_t                m_MaxResources;

        /// Factory flags. Default is RESOURCE_FACTORY_FLAGS_EMPTY
        uint32_t                m_Flags;

        EmbeddedResource        m_ArchiveIndex;
        EmbeddedResource        m_ArchiveData;
        EmbeddedResource        m_ArchiveManifest;
        dmHttpCache::HCache     m_HttpCache;

        HJobContext             m_JobThreadContext;
        /// Optional mutation callbacks; supply both or neither.
        FResourceBeginMutation  m_BeginMutation;
        FResourceEndMutation    m_EndMutation;
        void*                   m_MutationContext;

        NewFactoryParams()
        {
            SetDefaultNewFactoryParams(this);
        }
    };

    /**
     * Create a new factory
     * @param params New factory parameters
     * @param uri Resource root uri, e.g. http://locahost:5000 or build/content
     * @return Factory handle. NULL if out of memory, invalid uri or an incomplete mutation callback pair.
     */
    HFactory NewFactory(NewFactoryParams* params, const char* uri);

    /**
     * Set the loading progress callback before starting resource loads. The callback
     * and its context must remain alive until factory deletion, or until replaced
     * while no loads are updating. A null callback disables external servicing.
     */
    void SetFactoryService(HFactory factory, FResourceService service, void* context);

    /**
     * Set mutation callbacks when there are no active loads, changes or concurrent
     * factory users. Supply both callbacks or neither. Their context must stay alive
     * until the factory is deleted or the callbacks are replaced.
     */
    void SetFactoryMutationCallbacks(HFactory factory, FResourceBeginMutation begin, FResourceEndMutation end, void* context);

    // Optional type policy for final releases. The predicate runs under the factory
    // lock with the type context and must only check ownership. Update and destroy
    // the factory on the owner so it can release references transferred by workers.
    typedef bool (*FResourceDestroyOwner)(void* context);
    void SetResourceDestroyOwner(HResourceType type, FResourceDestroyOwner is_owner);

    /**
     * Delete a factory
     * @param factory Factory handle
     */
    void DeleteFactory(HFactory factory);

    /**
     * Finish external reads before directly changing shared resource data. Call
     * outside factory and loader locks, while holding a reference to the resource:
     * the callback can release readers' references but does not retain the target.
     * Every successful call needs EndResourceMutation, even if the change fails.
     * End the scope before raising a Lua error. Rejected changes are not queued.
     * @param factory Factory whose external readers must finish first
     * @return RESULT_OK to proceed, or the begin callback's error
     */
    Result BeginResourceMutation(HFactory factory);

    /** Finish a successful mutation scope and allow external reads again. */
    void EndResourceMutation(HFactory factory);

    /**
     * Update resource factory. Required to be called periodically when http server support is enabled.
     * @param factory Factory handle
     */
    void UpdateFactory(HFactory factory);

    /** Drop the caller's reference only if another reference remains. The check and release share the factory lock. */
    bool ReleaseIfShared(HFactory factory, void* resource);

    /**
     * Find a resource by a canonical path hash.
     * @param factory Factory handle
     * @param path_hash Resource path hash
     * @return ResourceDescriptor* pointer to the resource descriptor
     */
    ResourceDescriptor* FindByHash(HFactory factory, uint64_t canonical_path_hash);

    /**
     * Creates and inserts a resource into the factory
     * @param factory Factory handle
     * @param type The resource type. May be null, and then the path suffix will be used as a lookup.
     * @param path Path of the resource
     * @param data Resource data
     * @param data_size Partial resource data size
     * @param file_size Full resource size
     * @param resource Will contain a pointer to the resource after this function has completed
     * @return RESULT_OK on success
     */
    Result CreateResourcePartial(HFactory factory, HResourceType type, const char* path, void* data, uint32_t data_size, uint32_t file_size, void** resource);

    /**
     * Updates a preexisting resource with new data
     * @param factory Factory handle
     * @param hashed_name The hashed canonical name (E.g. hash("/my/icon.texturec") or hash("/my/icon.texturec_123"))
     * @param buffer The buffer
     * @return RESULT_OK on success. RESULT_PENDING leaves the resource unchanged
     *         during PostCreate or an ongoing recreation, including reload notifications;
     *         retry after that operation returns.
     */
    Result SetResource(HFactory factory, uint64_t hashed_name, void* buffer, uint32_t size);

    /**
     * Updates a preexisting resource with new data
     * @param factory Factory handle
     * @param hashed_name The hashed canonical name (E.g. hash("/my/icon.texturec") or hash("/my/icon.texturec_123"))
     * @param buffer The buffer
     * @return RESULT_OK on success. RESULT_PENDING leaves the resource unchanged
     *         during PostCreate or an ongoing recreation, including reload notifications;
     *         retry after that operation returns.
     */
    Result SetResource(HFactory factory, uint64_t hashed_name, void* message);


    /**
     * Reload a specific resource
     * @param factory Resource factory
     * @param name Name that identifies the resource, i.e. the same name used in Get
     * @param out_descriptor The resource descriptor as an output argument. It will not be written to if null, otherwise it will always be written to.
     * @return RESULT_PENDING with a null descriptor if the resource is executing
     *         PostCreate or undergoing recreation, including reload notifications.
     *         No update is applied; retry after that operation returns.
     * @see Get
     */
    Result ReloadResource(HFactory factory, const char* name, ResourceDescriptor** out_descriptor);

    // Queue an entire reload batch without copying it into a message page.
    // reload must be loaded with dmDDF::OPTION_OFFSET_POINTERS. Ownership
    // transfers on success; otherwise the caller must free the DDF message.
    dmMessage::Result PostReloadMessage(dmMessage::HSocket socket, dmResourceDDF::Reload* reload);

    /**
     * Recreate a single, already loaded resource from its original bytes, addressed by its name hash.
     * Unlike ReloadResource(), this does not require the hash->filename table (RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT)
     * and does not invoke ResourceReloadedCallbacks, so it works in release/production builds.
     * The original bytes are read by content hash from the mounts (bundled archive is hash-keyed).
     * The resource type's recreate function is invoked, reusing the existing resource handle.
     * Intended for graphics context-loss recovery (recreating GPU objects in place).
     * @param factory Resource factory
     * @param name_hash Hashed canonical name of the resource (as used as the key in the resource table, e.g. IteratorResource::m_Id)
     * @return RESULT_OK on success, RESULT_RESOURCE_NOT_FOUND if not loaded, RESULT_NOT_SUPPORTED if the type has no recreate function
     */
    Result RecreateResource(HFactory factory, dmhash_t name_hash);

    /**
     * Get the canonical path of an already loaded resource. Works without the hash->filename table
     * (RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT), so also in release builds.
     * @param factory Resource factory
     * @param name_hash Hashed canonical name of the resource
     * @param buffer (out) The path, or the reverse hashed name if the loader has no path for it
     * @param buffer_size Size of the buffer
     * @return true if the loader has the path of the resource
     */
    bool GetLoadedResourcePath(HFactory factory, dmhash_t name_hash, char* buffer, uint32_t buffer_size);

    /**
     * Get the registered type's extension hash for an already loaded resource, addressed by its name hash.
     * Useful for classifying resources during iteration without depending on concrete resource types.
     * @param factory Resource factory
     * @param name_hash Hashed canonical name of the resource
     * @return The type extension hash (e.g. dmHashString64("texturec")), or 0 if the resource is not loaded
     */
    dmhash_t GetResourceTypeExtensionHash(HFactory factory, dmhash_t name_hash);

    /**
     * Check if an already loaded resource was created directly from an in-memory buffer
     * (dmResource::CreateResource). Such resources have no source bytes in any mount, so
     * RecreateResource() can never succeed for them.
     * @param factory Resource factory
     * @param name_hash Hashed canonical name of the resource
     * @return true if the resource exists and was created from memory
     */
    bool IsResourceCreatedFromMemory(HFactory factory, dmhash_t name_hash);

    /**
     * Get the graphics restore order (recreation bucket) of an already loaded resource's type,
     * see ResourceTypeSetGraphicsRestoreOrder. Used by the render reload driver to build the
     * recreation worklist after a graphics context restore.
     * @param factory Resource factory
     * @param name_hash Hashed canonical name of the resource
     * @param out_order (out) The recreation bucket, set on success
     * @return true if the resource is loaded and its type has opted into graphics restore
     */
    bool GetResourceTypeGraphicsRestoreOrder(HFactory factory, dmhash_t name_hash, uint8_t* out_order);

    /**
     * Get type for resource
     * @param factory Factory handle
     * @param resource Resource
     * @param type Returned type
     * @return RESULT_OK on success
     */
    Result GetType(HFactory factory, void* resource, HResourceType* type);

    /**
     * Get extension from type
     * @param factory Factory handle
     * @param type Resource type
     * @param extension Returned extension
     * @return RESULT_OK on success
     */
    Result GetExtensionFromType(HFactory factory, HResourceType type, const char** extension);

    /**
     * Get resource descriptor from resource (hash) with supplied extensions
     * @param factory Factory handle
     * @param hashed_name Resource name hash
     * @param exts Allowed extension hashes
     * @param ext_count Count of exts
     * @param descriptor pointer to write result to in case of RESULT_OK
     * @return RESULT_OK on success
     */
    Result GetDescriptorWithExt(HFactory factory, uint64_t hashed_name, const uint64_t* exts, uint32_t ext_count, HResourceDescriptor* descriptor);

    /**
     * Get the resource version. The resource version is a sequential serial number
     * that increases with every resource insertion into the resource system.
     * This is useful for checking resource validity for resource pointers.
     * @param factory Factory handle
     * @param resource Resource
     */
    uint16_t GetVersion(HFactory factory, void* resource);

    /**
     * Create a new preloader
     * Resource Create/PostCreate callbacks stay on the thread that first requests
     * each resource. Pump that thread's requests until shared loads complete.
     * @param factory Factory handle
     * @param name Resource to load
     * @return CREATE_RESULT_OK on success
     */
    HPreloader NewPreloader(HFactory factory, const char* name);

    /**
     * Create a new preloader
     * Resource Create/PostCreate callbacks stay on the thread that first requests
     * each resource. Pump that thread's requests until shared loads complete.
     * @param factory Factory handle
     * @param array of names of resources to load
     * @return CREATE_RESULT_OK on success
     */
    HPreloader NewPreloader(HFactory factory, const dmArray<const char*>& names);

    /**
     * Process ready work for this request in the factory's shared
     * dependency scheduler, with a soft time limit. Returns without waiting when
     * no work is ready;
     * worker jobs continue discovering and loading dependencies independently.
     * Started loads finish even if recreation removes their dependency edges.
     * Once complete, the request keeps its result across later resource reloads.
     * Call from the requesting thread to execute Create/PostCreate. The soft
     * limit is checked between callbacks; a single callback cannot be interrupted.
     * @param preloader Preloader
     * @param complete_callback Preloader complete callback
     * @param complete_callback_params PreloaderCompleteCallbackParams passed to the complete callback
     * @param soft_time_limit Time limit in us
     * @return RESULT_PENDING while still loading, otherwise resource load result.
     */
    Result UpdatePreloader(HPreloader preloader, FPreloaderCompleteCallback complete_callback, PreloaderCompleteCallbackParams* complete_callback_params, uint32_t soft_time_limit);

    /**
     * Destroy the preloader. Note that currently it will spin and block until
     * all loads have completed, if there still are any pending. A completed
     * request does not wait for dependencies added by later resource reloads.
     * @param preloader Preloader
     * @return RESULT_PENDING while still loading, otherwise resource load result.
     */
    void DeletePreloader(HPreloader preloader);

    /**
     * Returns the mutex held when loading asynchronous
     * @param factory Factory handle
     * @return Mutex pointer
    */
    dmMutex::HMutex GetLoadMutex(const dmResource::HFactory factory);


    /**
     * @name
     * @param factory [type: dmResource::HFactory] The factory handle
     * @return mounts_ctx [type: dmResourceMounts::HContext] the mounts context
     */
    dmResourceMounts::HContext GetMountsContext(const dmResource::HFactory factory);

    struct SGetDependenciesParams
    {
        dmhash_t m_UrlHash;         // The requested url
        bool m_OnlyMissing;         // Only report assets that aren't available in the mounts
        bool m_Recursive;           // Traverse down for each resource that has dependencies
        bool m_IncludeRequestedUrl; // If requested url should be included into result
    };

    struct SGetDependenciesResult
    {
        dmhash_t m_UrlHash;
        uint8_t* m_HashDigest;
        uint32_t m_HashDigestLength;
        bool     m_Missing;
    };

    /**
     * Returns the dependencies for a resource
     * @name GetDependencies
     * @note Only reports dependencies from mounts that have a .dmanifest available
     * @param factory [type: dmResource::HFactory] Factory handle
     * @param url_hash [type: dmhash_t] url hash
     * @return result [type: dmResource::Result] resource result
    */
    typedef void (*FGetDependency)(void* context, const SGetDependenciesResult* result);
    dmResource::Result GetDependencies(const dmResource::HFactory factory, const SGetDependenciesParams* params, FGetDependency callback, void* callback_context);

    /**
     * Returns the base archive mount. It is always of type "archive", or it will return 0.
     **/
    dmResourceProvider::HArchive GetBaseArchive(HFactory factory);

    /**
     * Releases the builtins manifest
     * Use when it's no longer needed, e.g. the user project loaded properly
     */
    void ReleaseBuiltinsArchive(HFactory factory);

    /**
     * Completed initial-load timings in microseconds, retained while the resource is loaded.
     * Each duration can represent up to UINT32_MAX microseconds (approximately 71.6 minutes).
     * Callback times include any nested resource loads. Wait is the unaccounted elapsed time.
     * m_Recorded is false when profiling was disabled or loading has not completed.
     */
    struct LoadTimings
    {
        uint32_t m_Total;
        uint32_t m_Preload;
        uint32_t m_Read;
        uint32_t m_Create;
        uint32_t m_PostCreate;
        uint32_t m_Queue;
        uint32_t m_Wait;
        uint32_t m_PostCreateCount;
        bool     m_Recorded;
    };

    /**
     * Struct returned from the resource iterator api
     */
    struct IteratorResource
    {
        dmhash_t    m_Id;          // The name of the resource
        uint32_t    m_SizeOnDisc;  // The size on disc (i.e. in the .darc file)
        uint32_t    m_Size;        // in memory size, may be 0
        uint32_t    m_RefCount;    // The current ref count
        LoadTimings m_LoadTimings; // Initial load measurements, when resource profiling is enabled
    };

    typedef bool (*FResourceIterator)(const IteratorResource& resource, void* user_ctx);

    /**
     * Iterates over all loaded resources, and invokes the callback function with the resource informations
     * @param factory   The resource factory holding all resources
     * @param callback  The callback function which is invoked for each resources.
                        It should return true if the iteration should continue, and false otherwise.
     * @param user_ctx  The user defined context which is passed along with each callback
     */
    void IterateResources(HFactory factory, FResourceIterator callback, void* user_ctx);

    /*#
     */
    const char* ResultToString(Result result);

    // *****************************************************************************
    // Preloader api

    // load with default internal buffer and its management, returns buffer ptr in 'buffer'
    Result LoadResource(HFactory factory, const char* path, const char* original_name, void** buffer, uint32_t* buffer_size, uint32_t* resource_size);
    // load with own buffer
    Result LoadResourceToBuffer(HFactory factory, const char* path, const char* original_name, uint32_t preload_size, uint32_t* resource_size, uint32_t* buffer_size, LoadBufferType* buffer);

    // *****************************************************************************
    // Streaming api

    // In the callback, use ResourceDescriptorGetData to retrieve the data
    typedef int (*FPreloadDataCallback)(HFactory factory, void* cbk_ctx, HResourceDescriptor resource, uint32_t offset, uint32_t nread, uint8_t* buffer);

    Result PreloadData(HFactory factory, const char* path, uint32_t offset, uint32_t size, FPreloadDataCallback cbk, void* cbk_ctx);

    // Get the assigned Job thread
    HJobContext GetJobThread(const dmResource::HFactory factory);
}

#endif // DM_RESOURCE_H
