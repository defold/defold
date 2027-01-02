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

#ifndef SCRIPT_PRIVATE_H
#define SCRIPT_PRIVATE_H

#include <dlib/hashtable.h>
#include <dlib/index_pool.h>
#if defined(DM_MEMORY_SCOPES)
    #include <dlib/memprofile.h>
#endif

#define SCRIPT_MAIN_THREAD "__script_main_thread"
#define SCRIPT_ERROR_HANDLER_VAR "__error_handler"

namespace dmScript
{
///////////////////////////////////////////////////////////////
// NOTE: Helper functions to get more logging on issue DEF-3714
#define PUSH_TABLE_LOGGER_CAPACITY 128
#define PUSH_TABLE_LOGGER_STR_SIZE PUSH_TABLE_LOGGER_CAPACITY+1

    struct PushTableLogger
    {
        char m_Log[PUSH_TABLE_LOGGER_STR_SIZE]; // +1 for \0
        const char* m_BufferStart;
        size_t m_BufferSize;
        uint32_t m_Size;
        uint32_t m_Cursor;
        PushTableLogger() {
            memset(m_Log, 0x0, sizeof(m_Log));
            m_BufferStart = 0;
            m_BufferSize = 0;
            m_Size = 0;
            m_Cursor = 0;
        };
    };

    void PushTableLogCount(PushTableLogger& logger, uint32_t count);
    void PushTableLogString(PushTableLogger& logger, const char* s);
    void PushTableLogChar(PushTableLogger& logger, char c);
    void PushTableLogPrint(PushTableLogger& logger, char out[PUSH_TABLE_LOGGER_STR_SIZE]);
// End DEF-3714 helper functions.
///////////////////////////////////////////////////////////////

    struct Module
    {
        char*       m_Script; // Owned code for direct-source modules.
        uint32_t    m_ScriptSize;
        int         m_ChunkRef; // Prepared chunk factory or compilation error; LUA_NOREF for direct-source modules.
        char*       m_Name;
        void*       m_Resource;
        char*       m_Filename;
    };

    typedef struct ScriptExtension* HScriptExtension;

    struct HashReference
    {
        int m_StrongRef; // Lua context table reference, or LUA_NOREF after ReleaseHash.
        int m_WeakSlot;  // One-based key in the Lua weak-value table (pool index + 1).
    };

    struct Context
    {
        dmConfigFile::HConfig        m_ConfigFile;
        dmResource::HFactory         m_ResourceFactory;
        dmGraphics::HContext         m_GraphicsContext;
        dmHashTable64<Module>        m_Modules;
        dmHashTable64<dmhash_t>      m_PathToModule;
        dmHashTable64<HashReference> m_HashInstances;
        dmArray<HScriptExtension>    m_ScriptExtensions;
        lua_State*                   m_LuaState;
#if defined(DM_MEMORY_SCOPES)
        lua_Alloc                    m_LuaAllocator;
        void*                        m_LuaAllocatorData;
        dmMemProfile::Heap           m_LuaHeap;
#endif
        int                          m_ContextTableRef;
        int                          m_ContextWeakTableRef;
        uint32_t                     m_RandomSeed;
        // lua_rawgeti and lua_rawseti take int keys. m_HashInstances keeps the full 64-bit hash
        // and maps it to a slot so weak-table access avoids interning an eight-byte string.
        // This saved about 4 microseconds per new weak-table entry in the Roku 500-spawn benchmark.
        dmIndexPool32                m_HashWeakSlots;
    };

    struct TableHeader
    {
        uint32_t m_Magic;
        uint32_t m_Version;

        TableHeader() : m_Magic(0), m_Version(0)
        {
        }
    };

    const char* ReadHeader(const char* buffer, TableHeader& header);

    const uint32_t SERIALIZE_SCRATCH_SIZE = 4 * 1024;
    // Return the bytes written, or zero on overflow. Always restore the Lua stack.
    // Only set required on overflow when no fallback buffer is available.
    // When deferring large strings, copy their payloads only after the entire table fits.
    uint32_t TryWriteTable(lua_State* L, char* buffer, uint32_t capacity, int index, bool defer_large_strings, uint32_t* required, bool (*has_fallback)(lua_State*));

    char* Sys_SetupTableSerializationBuffer(int required_size);
    void  Sys_FreeTableSerializationBuffer(char* buffer);

    extern uint32_t TYPE_HASHES[SCRIPT_TYPE_UNKNOWN];

    HContext GetScriptContext(lua_State* L);

    // The caller has already checked that the value is full userdata.
    uint32_t GetUserdataTypeHash(lua_State* L, int index);

    bool ResolvePath(lua_State* L, const char* path, uint32_t path_size, dmhash_t& out_hash);
    bool ResolvePath(lua_State* L, int instance_index, const char* path, uint32_t path_size, dmhash_t& out_hash);

    bool GetURL(lua_State* L, dmMessage::URL& out_url);

    // Encode an omitted message table, applying defaults and checking for missing mandatory fields.
    uint32_t CheckDDFDefaults(lua_State* L, const dmDDF::Descriptor* descriptor, char* buffer, uint32_t buffer_size);

    bool IsValidInstance(lua_State* L);

    /**
     * Remove all modules.
     * @param context script context
     */
    void ClearModules(HContext context);
}

#endif // SCRIPT_PRIVATE_H
