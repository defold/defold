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

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "dstrings.h"
#include <dmsdk/dlib/memprofile.hpp>
#include <dlib/http/http_cache.h>
#include "log.h"
#include "sys.h"
#include "hashtable.h"
#include "hash.h"
#include "math.h"
#include "time.h"
#include "index_pool.h"
#include "array.h"
#include "poolallocator.h"
#include "path.h"
#include <dlib/mutex.h>

namespace dmHttpCache
{
    // Magic file header for index file
    const uint32_t MAGIC = 0xCAAAAAAC;
    // Current index file version
    const uint32_t VERSION = 8;

    // Maximum number of cache entry creations in flight
    const uint32_t MAX_CACHE_CREATORS = 16;

    // Index header struct
    struct IndexHeader
    {
        // Magic number, see MAGIC
        uint32_t m_Magic;
        // Index file version number
        uint32_t m_Version;
        // Checksum of the index payload, ie the data that follows the header
        uint64_t m_Checksum;
        uint32_t m_SizeOfEntry;     // Making sure the size is double checked
        uint32_t m_SizeOfFileEntry; // Making sure the size is double checked
    };

    /*
     * In-memory representation of a cache entry
     */
    struct Entry
    {
        Entry()
        {
            memset(this, 0, sizeof(*this));
        }
        EntryInfo m_Info;
        uint8_t  m_ReadLockCount : 8;
        uint8_t  m_WriteLock : 1;
    };

    /*
     * Disk (index) representation of a cache entry
     */
    struct FileEntry
    {
        uint64_t m_UriHash;
        char     m_ETag[MAX_TAG_LEN];   // ETag string
        char     m_URI[MAX_URI_LEN];    // cache key (e.g. url + range)
        // The content hash is the hash of URI and ETag.
        uint64_t m_IdentifierHash;
        uint64_t m_LastAccessed;    // Last accessed time
        uint64_t m_Expires;
        uint64_t m_Checksum;
        uint32_t m_RangeStart;      // The bytes range start
        uint32_t m_RangeEnd;        // The bytes range end (inclusive)
        uint32_t m_DocumentSize;    // The actual document size
    };

    /*
     * Cache entry creation state
     */
    struct CacheCreator
    {
        char*       m_Filename;
        FILE*       m_File;
        HashState64 m_ChecksumState;
        uint64_t    m_IdentifierHash;
        uint64_t    m_UriHash;
        uint16_t    m_Index;
        uint32_t    m_Error : 1;
    };

    /*
     * The cache database
     */
    struct Cache
    {
        Cache(const char* path, uint64_t max_entry_age)
        {
            m_Path = strdup(path);
            m_MaxCacheEntryAge = max_entry_age;
            m_CacheTable.SetCapacity(11, 32);
            m_Mutex = dmMutex::New();
            m_Policy = CONSISTENCY_POLICY_VERIFY;
            m_StringAllocator = dmPoolAllocator::New(4096);
            m_Dirty = false;
        }

        ~Cache()
        {
            free(m_Path);
            dmMutex::Delete(m_Mutex);
            dmPoolAllocator::Delete(m_StringAllocator);
        }

        char*                m_Path;
        uint64_t             m_MaxCacheEntryAge;
        dmHashTable64<Entry> m_CacheTable;
        dmMutex::HMutex      m_Mutex;
        dmIndexPool16        m_CacheCreatorsPool;
        dmArray<CacheCreator> m_CacheCreators;
        ConsistencyPolicy    m_Policy;
        dmPoolAllocator::HPool m_StringAllocator;
        bool                 m_Dirty;
    };

    void SetDefaultParams(NewParams* params)
    {
        memset(params, 0, sizeof(*params));
        params->m_MaxCacheEntryAge = 60 * 60 * 24 * 5;
    }

    static void HashToString(uint64_t hash, char* str)
    {
        static const char hex_chars[] = "0123456789abcdef";
        for (int i = 0; i < 8; ++i)
        {
            uint32_t x = (hash >> 8 * (7 - i)) & 0xff;
            *str++ = hex_chars[x >> 4];
            *str++ = hex_chars[x & 0xf];
        }
        *str = 0;
    }

    static void ContentFilePath(HCache cache, uint64_t identifier_hash, char* path, int path_len)
    {
        char identifier_string[8 * 2 + 1];
        identifier_string[sizeof(identifier_string)-1] = '\0';
        HashToString(identifier_hash, &identifier_string[0]);
        dmSnPrintf(path, path_len, "%s/%c%c/%s",
                    cache->m_Path,
                    identifier_string[0],
                    identifier_string[1],
                    &identifier_string[2]);
    }

    static void RemoveCachedContentFile(HCache cache, uint64_t identifier_hash)
    {
        char path[DMPATH_MAX_PATH];
        ContentFilePath(cache, identifier_hash, path, sizeof(path));
        dmSys::Result r = dmSys::Unlink(path);
        if (r != dmSys::RESULT_OK)
        {
            dmLogWarning("Unable to remove %s", path);
            cache->m_Dirty = true;
        }
    }

    static bool IsValidHeader(IndexHeader* header)
    {
         return header->m_Magic == MAGIC &&
                header->m_Version == VERSION &&
                header->m_SizeOfEntry == (uint32_t)sizeof(Entry) &&
                header->m_SizeOfFileEntry == (uint32_t)sizeof(FileEntry);
    }

    Result Open(NewParams* params, HCache* cache)
    {
        DM_MEMORY_SCOPE("Network");
        DM_MEMORY_SCOPE("HttpCache");
        const char* path = params->m_Path;
        if (dmSys::Exists(path))
        {
            if (dmSys::RESULT_OK != dmSys::IsDir(path))
            {
                dmLogError("Unable to use '%s' as http cache directory. Path exists and is not a directory.", path);
                return RESULT_INVALID_PATH;
            }
        }
        else
        {
            dmSys::Result r = dmSys::Mkdir(path, 0755);
            if (r != dmSys::RESULT_OK)
            {
                dmLogError("Unable to create directory '%s' (%d)", path, r);
                return RESULT_IO_ERROR;
            }
        }

        Cache* c = new Cache(path, params->m_MaxCacheEntryAge * 1000000);
        c->m_CacheCreatorsPool.SetCapacity(MAX_CACHE_CREATORS);
        c->m_CacheCreators.SetCapacity(MAX_CACHE_CREATORS);
        c->m_CacheCreators.SetSize(MAX_CACHE_CREATORS);

        for (uint32_t i = 0; i < MAX_CACHE_CREATORS; ++i)
        {
            CacheCreator* h = &c->m_CacheCreators[i];
            memset(h, 0, sizeof(*h));
        }

        char cache_file[DMPATH_MAX_PATH];
        dmSnPrintf(cache_file, sizeof(cache_file), "%s/%s", path, "index");
        FILE* f = fopen(cache_file, "rb");
        if (f)
        {
            fseek(f, 0, SEEK_END);
            size_t size = ftell(f);
            fseek(f, 0, SEEK_SET);
            void* buffer = malloc(size);
            (void)fread(buffer, 1, size, f);
            IndexHeader* header = (IndexHeader*) buffer;
            if (size < (sizeof(IndexHeader)) || !IsValidHeader(header))
            {
                dmLogError("Invalid cache index file '%s'. Removing file.", cache_file);
                // We remove the file and return RESULT_OK
                dmSys::Unlink(cache_file);
            }
            else
            {
                uint64_t checksum = dmHashBuffer64((void*) (((uintptr_t) buffer) + sizeof(IndexHeader)), size - sizeof(IndexHeader));
                if (checksum != header->m_Checksum)
                {
                    dmLogError("Corrupt cache index file '%s'. Removing file.", cache_file);
                }
                else
                {
                    uint32_t n_entries = (size - sizeof(IndexHeader)) / sizeof(FileEntry);
                    FileEntry* entries = (FileEntry*) (((uintptr_t) buffer) + sizeof(IndexHeader));
                    uint32_t capacity = n_entries + 128;
                    c->m_CacheTable.SetCapacity(2 * capacity / 3, capacity);
                    uint64_t current_time = dmTime::GetTime();
                    for (uint32_t i = 0; i < n_entries; ++i)
                    {
                        if (entries[i].m_LastAccessed + c->m_MaxCacheEntryAge >= current_time)
                        {
                            // Keep cache entry, ie within max age
                            Entry e;
                            memcpy(e.m_Info.m_ETag, entries[i].m_ETag, sizeof(e.m_Info.m_ETag));
                            e.m_Info.m_URI = dmPoolAllocator::Duplicate(c->m_StringAllocator, entries[i].m_URI);
                            e.m_Info.m_IdentifierHash = entries[i].m_IdentifierHash;
                            e.m_Info.m_LastAccessed = entries[i].m_LastAccessed;
                            e.m_Info.m_Expires = entries[i].m_Expires;
                            e.m_Info.m_Checksum = entries[i].m_Checksum;
                            e.m_Info.m_RangeStart = entries[i].m_RangeStart;
                            e.m_Info.m_RangeEnd = entries[i].m_RangeEnd;
                            e.m_Info.m_DocumentSize = entries[i].m_DocumentSize;
                            c->m_CacheTable.Put(entries[i].m_UriHash, e);
                        }
                        else
                        {
                            // Remove old cache entry
                            RemoveCachedContentFile(c, entries[i].m_IdentifierHash);
                        }
                    }
                }
            }
            free(buffer);
            fclose(f);
        }

        *cache = c;
        return RESULT_OK;
    }

    struct WriteEntryContext
    {
        FILE* m_File;
        bool m_Error;
        HashState64 m_HashState;
        WriteEntryContext(FILE* f)
        {
            m_File = f;
            m_Error = false;
            dmHashInit64(&m_HashState, false);
        }
    };

    static void WriteEntry(WriteEntryContext* context, const uint64_t* key, Entry* entry)
    {
        if (context->m_Error)
            return;

        if(entry->m_WriteLock)
        {
            dmLogWarning("Invalid http cache state. Not yet flushed cache entry (etag: %s).", entry->m_Info.m_ETag);
            return;
        }

        FileEntry file_entry;
        memset(&file_entry, 0, sizeof(file_entry));

        file_entry.m_UriHash = *key;
        memcpy(file_entry.m_ETag, entry->m_Info.m_ETag, sizeof(file_entry.m_ETag));
        dmStrlCpy(file_entry.m_URI, entry->m_Info.m_URI, sizeof(file_entry.m_URI));
        file_entry.m_IdentifierHash = entry->m_Info.m_IdentifierHash;
        file_entry.m_LastAccessed = entry->m_Info.m_LastAccessed;
        file_entry.m_Expires = entry->m_Info.m_Expires;
        file_entry.m_Checksum = entry->m_Info.m_Checksum;
        file_entry.m_RangeStart = entry->m_Info.m_RangeStart;
        file_entry.m_RangeEnd = entry->m_Info.m_RangeEnd;
        file_entry.m_DocumentSize = entry->m_Info.m_DocumentSize;

        dmHashUpdateBuffer64(&context->m_HashState, &file_entry, sizeof(file_entry));
        size_t n_written = fwrite(&file_entry, 1, sizeof(file_entry), context->m_File);
        if (n_written != sizeof(file_entry))
        {
            context->m_Error = true;
        }
    }

    static Result WriteIndex(HCache cache, FILE* f)
    {
        IndexHeader header;

        header.m_Magic = MAGIC;
        header.m_Version = VERSION;
        header.m_Checksum = 0;
        header.m_SizeOfEntry = (uint32_t)sizeof(Entry);
        header.m_SizeOfFileEntry = (uint32_t)sizeof(FileEntry);
        size_t n_written = fwrite(&header, 1, sizeof(header), f);
        if (n_written != sizeof(header))
        {
            return RESULT_IO_ERROR;
        }
        else
        {
            WriteEntryContext context(f);
            cache->m_CacheTable.Iterate(&WriteEntry, &context);
            if (context.m_Error)
            {
                return RESULT_IO_ERROR;
            }
            else
            {
                // Rewrite header with checksum
                fseek(f, 0, SEEK_SET);
                header.m_Checksum = dmHashFinal64(&context.m_HashState);
                size_t n_written = fwrite(&header, 1, sizeof(header), f);
                if (n_written != sizeof(header))
                {
                    return RESULT_IO_ERROR;
                }
            }
        }
        return RESULT_OK;
    }

    Result Flush(HCache cache)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        if (!cache->m_Dirty) {
            return RESULT_OK;
        }

        cache->m_Dirty = false;
        dmLogInfo("Flushing http cache to disk");

        char cache_file[DMPATH_MAX_PATH];
        dmSnPrintf(cache_file, sizeof(cache_file), "%s/%s", cache->m_Path, "index");
        FILE* f = fopen(cache_file, "wb");
        if (f) {
            Result r = WriteIndex(cache, f);
            fclose(f);
            if (r != RESULT_OK) {
                dmLogError("Error writing to index file '%s'", cache_file);
                dmSys::Unlink(cache_file);
                return RESULT_IO_ERROR;
            }
        } else {
            dmLogError("Unable to open index file '%s'", cache_file);
            return RESULT_IO_ERROR;
        }

        return RESULT_OK;
    }

    Result Close(HCache cache)
    {
        for (uint32_t i = 0; i < MAX_CACHE_CREATORS; ++i)
        {
            CacheCreator* h = &cache->m_CacheCreators[i];
            if (h->m_Filename)
            {
                free(h->m_Filename);
            }

            if (h->m_File)
            {
                fclose(h->m_File);
            }
        }

        Flush(cache);
        delete cache;
        return RESULT_OK;
    }

    Result Begin(HCache cache, const char* uri, const char* etag, uint32_t max_age,
                uint32_t range_start, uint32_t range_end, uint32_t document_size, HCacheCreator* cache_creator)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        *cache_creator = 0;

        if (etag[0] == '\0' && max_age == 0) {
            return RESULT_INVAL;
        }

        uint64_t uri_hash = dmHashString64(uri);

        HashState64 hash_state;
        dmHashInit64(&hash_state, false);
        dmHashUpdateBuffer64(&hash_state, uri, strlen(uri));
        dmHashUpdateBuffer64(&hash_state, etag, strlen(etag));
        uint64_t identifier_hash = dmHashFinal64(&hash_state);

        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        if (entry)
        {
            // NOTE: Empty string is "no" etag so cache updates with identical tag is valid only for empty etag
            if (entry->m_Info.m_IdentifierHash == identifier_hash && etag[0])
            {
                dmLogWarning("Trying to update existing cache entry for uri: '%s' with etag: '%s'.", uri, etag);
                return RESULT_ALREADY_CACHED;
            }
            else
            {
                if (entry->m_ReadLockCount > 0)
                {
                    dmLogWarning("Cache entry for uri: '%s' with etag: '%s' is locked. Cannot update.", uri, etag);
                    return RESULT_LOCKED;
                }
                else if (entry->m_WriteLock)
                {
                    dmLogWarning("Cache entry for uri: '%s' with etag: '%s' is already locked for update.", uri, etag);
                    return RESULT_LOCKED;
                }
            }
        }
        else
        {
            // New entry
            Entry new_entry;
            if (cache->m_CacheTable.Full())
            {
                uint32_t new_capacity = cache->m_CacheTable.Capacity() + 128;
                cache->m_CacheTable.SetCapacity(dmMath::Max(1U, 2 * new_capacity / 3), new_capacity);
            }
            cache->m_CacheTable.Put(uri_hash, new_entry);
        }

        entry = cache->m_CacheTable.Get(uri_hash);
        dmStrlCpy(entry->m_Info.m_ETag, etag, sizeof(entry->m_Info.m_ETag));
        entry->m_Info.m_URI = dmPoolAllocator::Duplicate(cache->m_StringAllocator, uri);
        entry->m_Info.m_IdentifierHash = identifier_hash;
        entry->m_Info.m_LastAccessed = dmTime::GetTime();
        entry->m_Info.m_RangeStart = range_start;
        entry->m_Info.m_RangeEnd = range_end;
        entry->m_Info.m_DocumentSize = document_size;
        if (max_age > 0) {
            entry->m_Info.m_Expires = dmTime::GetTime() + max_age * 1000000U;
        } else {
            // For clarity set m_Expries to 0 when max_age is 0 (i.e expires 1970..)
            entry->m_Info.m_Expires = 0;
        }
        entry->m_WriteLock = 1;

        if (cache->m_CacheCreatorsPool.Remaining() == 0)
        {
            return RESULT_OUT_OF_RESOURCES;
        }
        uint16_t index = cache->m_CacheCreatorsPool.Pop();

        int file_name_len = strlen(cache->m_Path) + 1 /* slash */ + 8 /* tempXXXX */ + 1 /* '\0' */;
        char* file_name = (char*) malloc(file_name_len);
        dmSnPrintf(file_name, file_name_len, "%s/temp%04d", cache->m_Path, (int) index);
        FILE* f = fopen(file_name, "wb");
        if (f == 0)
        {
            dmLogError("Unable to open temporary file: '%s'", file_name);
            free(file_name);
            cache->m_CacheCreatorsPool.Push(index);
            return RESULT_IO_ERROR;
        }

        CacheCreator* handle = &cache->m_CacheCreators[index];
        handle->m_Index = index;
        dmHashInit64(&handle->m_ChecksumState, false);
        handle->m_File = f;
        handle->m_Filename = file_name;
        handle->m_IdentifierHash = identifier_hash;
        handle->m_UriHash = dmHashString64(uri);
        handle->m_Error = 0;
        *cache_creator = handle;

        return RESULT_OK;
    }

    static void FreeCacheCreator(HCache cache, HCacheCreator cache_creator)
    {
        if (cache_creator->m_File)
        {
            fclose(cache_creator->m_File);
        }

        if (cache_creator->m_Filename)
        {
            dmSys::Unlink(cache_creator->m_Filename);
            free(cache_creator->m_Filename);
        }

        cache->m_CacheCreatorsPool.Push(cache_creator->m_Index);

        cache_creator->m_File = 0;
        cache_creator->m_Filename = 0;
        cache_creator->m_Index = 0xffff;
    }

    Result Add(HCache cache, HCacheCreator cache_creator, const void* content, uint32_t content_len)
    {
        assert(cache_creator->m_File && cache_creator->m_Filename);
        dmHashUpdateBuffer64(&cache_creator->m_ChecksumState, content, content_len);

        if (cache_creator->m_Error)
        {
            return RESULT_IO_ERROR;
        }

        size_t nwritten = fwrite(content, 1, content_len, cache_creator->m_File);
        if (nwritten != content_len)
        {
            dmLogError("Error writing to cache file: '%s'", cache_creator->m_Filename);
            cache_creator->m_Error = 1;
            return RESULT_IO_ERROR;
        }

        return RESULT_OK;
    }

    void SetError(HCache cache, HCacheCreator cache_creator)
    {
        cache_creator->m_Error = 1;
    }

    Result End(HCache cache, HCacheCreator cache_creator)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        assert(cache_creator->m_File && cache_creator->m_Filename);
        uint64_t identifier_hash = cache_creator->m_IdentifierHash;

        fclose(cache_creator->m_File);
        cache_creator->m_File = 0;

        uint64_t uri_hash = cache_creator->m_UriHash;
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        assert(entry);

        if (cache_creator->m_Error)
        {
            dmSys::Unlink(cache_creator->m_Filename);
            FreeCacheCreator(cache, cache_creator);
            cache->m_CacheTable.Erase(uri_hash);
            return RESULT_IO_ERROR;
        }

        char path[DMPATH_MAX_PATH];
        ContentFilePath(cache, identifier_hash, path, sizeof(path));
        if (dmSys::Exists(path))
        {
            dmSys::Result r = dmSys::Unlink(path);
            if (r != dmSys::RESULT_OK)
            {
                dmLogError("Unable to remove cache file: %s", path);
                FreeCacheCreator(cache, cache_creator);
                cache->m_CacheTable.Erase(uri_hash);
                return RESULT_IO_ERROR;
            }
        }
        else
        {
            // Modify path and remove last part of hash temporarily
            // ie, .../5d/a7b8fa56d18877 to .../5d
            char* last_slash = strrchr(path, '/');
            char save = *last_slash;
            *last_slash = '\0';
            if (!dmSys::Exists(path))
            {
                dmSys::Result r = dmSys::Mkdir(path, 0755);
                if (r != dmSys::RESULT_OK)
                {
                    dmLogError("Unable to create directory '%s'", path);
                    FreeCacheCreator(cache, cache_creator);
                    cache->m_CacheTable.Erase(uri_hash);
                    return RESULT_IO_ERROR;
                }
            }
            *last_slash = save;
        }

        assert(entry->m_WriteLock);
        assert(entry->m_Info.m_IdentifierHash == identifier_hash);
        entry->m_WriteLock = 0;
        entry->m_Info.m_Checksum = dmHashFinal64(&cache_creator->m_ChecksumState);

        if (dmSys::RESULT_OK != dmSys::Rename(path, cache_creator->m_Filename))
        {
            char errmsg[128] = {};
            dmStrError(errmsg, sizeof(errmsg), errno);
            dmLogError("Unable to rename temporary cache file from '%s' to '%s'. %s (%d)", cache_creator->m_Filename, path, errmsg, errno);
            FreeCacheCreator(cache, cache_creator);
            cache->m_CacheTable.Erase(uri_hash);
            return RESULT_IO_ERROR;
        }

        FreeCacheCreator(cache, cache_creator);
        cache->m_Dirty = true;

        return RESULT_OK;
    }

    Result GetETag(HCache cache, const char* uri, char* tag_buffer, uint32_t tag_buffer_len)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        uint64_t uri_hash = dmHashString64(uri);
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        if (entry != 0)
        {
            if (entry->m_Info.m_ETag[0]) {
                dmStrlCpy(tag_buffer, entry->m_Info.m_ETag, tag_buffer_len);
                return RESULT_OK;
            } else {
                return RESULT_NO_ETAG;
            }
        }
        else
        {
            return RESULT_NO_ENTRY;
        }
    }

    Result GetInfo(HCache cache, const char* uri, EntryInfo* info)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        uint64_t uri_hash = dmHashString64(uri);
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        if (entry != 0)
        {
            memcpy(info, &entry->m_Info, sizeof(*info));
            info->m_Valid = dmTime::GetTime() < info->m_Expires;
            return RESULT_OK;
        }
        else
        {
            return RESULT_NO_ENTRY;
        }
    }

    Result Get(HCache cache, const char* uri, const char* etag, FILE** file, uint32_t* file_size, uint64_t* checksum,
                uint32_t* range_start, uint32_t* range_end, uint32_t* document_size)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        HashState64 hash_state;
        dmHashInit64(&hash_state, false);
        dmHashUpdateBuffer64(&hash_state, uri, strlen(uri));
        dmHashUpdateBuffer64(&hash_state, etag, strlen(etag));
        uint64_t identifier_hash = dmHashFinal64(&hash_state);

        uint64_t uri_hash = dmHashString64(uri);
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        if (entry != 0 && entry->m_Info.m_IdentifierHash == identifier_hash)
        {
            if (entry->m_WriteLock)
            {
                dmLogWarning("Cache entry locked.");
                return RESULT_LOCKED;
            }

            entry->m_Info.m_LastAccessed = dmTime::GetTime();

            char path[DMPATH_MAX_PATH];
            ContentFilePath(cache, identifier_hash, path, sizeof(path));
            FILE* f = fopen(path, "rb");
            if (f)
            {
                if (file_size)
                {
                    fseek(f, 0L, SEEK_END);
                    *file_size = ftell(f);
                    fseek(f, 0L, SEEK_SET);
                }

                *file = f;
                entry->m_ReadLockCount++;
                *checksum = entry->m_Info.m_Checksum;

                *range_start = entry->m_Info.m_RangeStart;
                *range_end = entry->m_Info.m_RangeEnd;
                *document_size = entry->m_Info.m_DocumentSize;

                return RESULT_OK;
            }
            else
            {
                dmLogError("Unable to open %s", path);
                // Remove invalid cache entry
                cache->m_CacheTable.Erase(uri_hash);
                return RESULT_NO_ENTRY;
            }
        }

        return RESULT_NO_ENTRY;
    }

    Result SetVerified(HCache cache, const char* uri, bool verified)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        uint64_t uri_hash = dmHashString64(uri);
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        if (entry != 0)
        {
            entry->m_Info.m_Verified = verified;
            return RESULT_OK;
        }
        else
        {
            return RESULT_NO_ENTRY;
        }
    }

    Result Release(HCache cache, const char* uri, const char* etag, FILE* file)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);

        HashState64 hash_state;
        dmHashInit64(&hash_state, false);
        dmHashUpdateBuffer64(&hash_state, uri, strlen(uri));
        dmHashUpdateBuffer64(&hash_state, etag, strlen(etag));
        uint64_t identifier_hash = dmHashFinal64(&hash_state);

        uint64_t uri_hash = dmHashString64(uri);
        Entry* entry = cache->m_CacheTable.Get(uri_hash);
        assert(entry);
        assert(entry->m_Info.m_IdentifierHash == identifier_hash);
        assert(strcmp(uri, entry->m_Info.m_URI) == 0);
        assert(entry->m_ReadLockCount > 0);
        --entry->m_ReadLockCount;

        fclose(file);
        return RESULT_OK;
    }

    uint32_t GetEntryCount(HCache cache)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        return cache->m_CacheTable.Size();
    }

    struct IterateContext
    {
        IterateContext(HCache cache, void* context, void (*callback)(void* context, const EntryInfo* entry_info))
        {
            m_Cache = cache;
            m_Context = context;
            m_Callback = callback;
        }

        HCache m_Cache;
        void*  m_Context;
        void (*m_Callback)(void* context, const EntryInfo* entry_info);
    };

    static void IterateCallback(IterateContext *context, const uint64_t* key, Entry* value)
    {
        context->m_Callback(context->m_Context, &value->m_Info);
    }

    void SetConsistencyPolicy(HCache cache, ConsistencyPolicy policy)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        cache->m_Policy = policy;
    }

    ConsistencyPolicy GetConsistencyPolicy(HCache cache)
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        return cache->m_Policy;
    }

    void Iterate(HCache cache, void* context, void (*call_back)(void* context, const EntryInfo* entry_info))
    {
        dmMutex::ScopedLock lock(cache->m_Mutex);
        IterateContext iterate_context(cache, context, call_back);
        cache->m_CacheTable.Iterate(&IterateCallback, &iterate_context);
    }

}
