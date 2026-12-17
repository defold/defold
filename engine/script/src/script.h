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

#ifndef DM_SCRIPT_H
#define DM_SCRIPT_H

#include <stdint.h>
#include "script_extension.h"
#include <dmsdk/script/script.h>
#include <dmsdk/graphics/graphics.h>

#include <dlib/vmath.h>
#include <dlib/hash.h>
#include <dlib/message.h>
#include <dlib/configfile.h>
#include <dlib/log.h>
#include <resource/resource.h>
#include <ddf/ddf.h>

extern "C"
{
#include <lua/lua.h>
#include <lua/lauxlib.h>
}


namespace dmLuaDDF
{
    struct LuaSource;
}

namespace dmScript
{
    struct ScriptInstance;

    typedef struct ScriptWorld* HScriptWorld;
    typedef struct ScriptExtension* HScriptExtension;

    enum Result
    {
        RESULT_OK = 0,
        RESULT_LUA_ERROR = -1,
        RESULT_ARGVAL = -2,
        RESULT_MODULE_NOT_LOADED = -3,
        RESULT_MODULE_NAME_HASH_COLLISION = -4,
    };

    extern const char META_TABLE_RESOLVE_PATH[];
    extern const char META_TABLE_GET_URL[];
    extern const char META_TABLE_GET_USER_DATA[];
    extern const char META_TABLE_IS_VALID[];
    extern const char META_GET_INSTANCE_DATA_TABLE_REF[];
    extern const char META_GET_UNIQUE_SCRIPT_ID[];

    /**
     * Implementor should return a Ref to the instance context table.
     *
     * CAUTION! The implementation should *NOT* create a new ref, it
     * should return an existing one. If it does not have one, it should
     * return LUA_NOREF
     *
     * Lua stack on entry
     *  [-1] instance
     *
     * Lua stack on exit
     *  [-1] ref to instance context table or LUA_NOREF
     *
     */
    extern const char META_GET_INSTANCE_CONTEXT_TABLE_REF[];

    /**
     * We keep a constant here, in order to easier make the messaging more uniform.
     * (Also it reduces the number of unique strings in the executable).
     * Use like so:
     *    dmLogOnceWarning(dmScript::DEPRECATION_FUNCTION_FMT, "module_name", "old_fn", "module_name", "new_fn");
     */
    static const char* DEPRECATION_FUNCTION_FMT = "Function '%s.%s' is deprecated. Please use '%s.%s' instead.";

    struct ContextParams
    {
        dmConfigFile::HConfig m_ConfigFile;
        dmResource::HFactory  m_Factory;
        dmGraphics::HContext  m_GraphicsContext;
    };

    /**
     * Create and return a new context.
     * @param params context creation params
     * @return context
     */
    HContext NewContext(const ContextParams& params);

    /**
     * Delete an existing context.
     */
    void DeleteContext(HContext context);

    /**
     * Sets the value at top of stack as a global accessible value
     * under the name supplied and under the hash of the name
     * @param L lua state
     * @param name name of the global value
     * @return name_hash the hash of the name
     */
    uint32_t SetGlobal(lua_State* L, const char* name);

    /**
     * Gets the global value and puts it at top of stack
     * @param L lua state
     * @param name_hash the hash of the name returned by SetGlobal
     */
    void GetGlobal(lua_State* L, uint32_t name_hash);

    /**
     * Push the stored instance or nil without invoking __index. Used for debugger
     * inspection and callback setup outside a protected Lua call.
     */
    void GetInstanceRaw(lua_State* L);

    /**
     * Pop and store the instance or nil without invoking __newindex.
     */
    void SetInstanceRaw(lua_State* L);

    /**
     * Callback used to resolve paths.
     * Implementations of this callback are expected to resolve the path given the user data.
     * @param resolve_user_data user data passed to the callback
     * @param path
     * @return hashed resolved path
     */
    typedef dmhash_t (*ResolvePathCallback)(uintptr_t resolve_user_data, const char* path);

    /**
     * Callback used to retrieve url
     * Implementations of this callback are expected to fill out the url appropriately given the lua state.
     * @param L lua state
     * @param out_url Pointer to the url that should be filled with information
     */
    typedef void (*GetURLCallback)(lua_State* L, dmMessage::URL* out_url);

    /**
     * Callback used to validate the state instance, assumed to be fetchable by GetInstance.
     * This callback is mandatory, it must be supplied in order for the IsInstanceValid function to be callable.
     * @param L lua state
     * @return whether the instance is valid or not
     */
    typedef bool (*ValidateInstanceCallback)(lua_State* L);

    /**
     * Callback used to retrieve message user data
     * Implementations of this callback are expected to return appropriate user data given the lua state.
     * @param L lua state
     * @return User data pointer
     */
    typedef uintptr_t (*GetUserDataCallback)(lua_State* L);

    /**
     * DDF to Lua decoder. Useful for custom interpretation of field, e.g. pointers.
     * By convention the decoder can also be responsible to free allocated memory
     * refererred in the message
     * @param L Lua state
     * @param desc DDF descriptor
     * @param data Data to decode
     * @return RESULT_OK on success
     */
    typedef Result (*MessageDecoder)(lua_State* L, const dmDDF::Descriptor* desc, const char* data);

    /**
     * Register the script libraries into the supplied script context.
     * @param context script context
     */
    void Initialize(HContext context);

    /**
     * Register a script extension to the context.
     * The script_extensions lifetime should wrap the lifetime of the context,
     * usually you would supply a pointer to a static instance of the script_extension
     *
     * @param context script context
     * @param script_extension the implementation of the HScriptExtension
     */
    void RegisterScriptExtension(HContext context, HScriptExtension script_extension);

    /**
     * Updates the script extensions initalized in this script context.
     * @param context script contetx
     */
    void Update(HContext context);

    /**
     * Finalize script libraries
     * @param context script context
     */
    void Finalize(HContext context);

    /**
     * Set value by key using in the context table of active HContext
     *
     * Expects Initialize(context) to have been called
     *
     * @param L Lua state
     *
     * Lua stack on entry
     *  [-2] key
     *  [-1] value
     *
     * Lua stack on exit
    */
    void SetContextValue(HContext context);

    /**
     * Get value by key using from context table of active HContext
     *
     * Expects Initialize(context) to have been called
     *
     * @param L Lua state
     *
     * Lua stack on entry
     *  [-1] key
     *
     * Lua stack on exit
     *  [-1] value or LUA_NIL
    */
    void GetContextValue(HContext context);

    /**
     * Retrieve a ddf structure from a lua state.
     * @param L Lua state
     * @param descriptor DDF descriptor
     * @param buffer Buffer that will be written to
     * @param buffer_size Buffer size
     * @param index Index of the table
     * @return Number of bytes used in the buffer
     */
    uint32_t CheckDDF(lua_State* L, const dmDDF::Descriptor* descriptor, char* buffer, uint32_t buffer_size, int index);

    /**
     * Push DDF message to Lua stack
     * @param L Lua state
     * @param descriptor Field descriptor
     * @param data DDF data
     * @param pointers_are_offets True if pointers are offsets
     */
    void PushDDFNoDecoder(lua_State* L, const dmDDF::Descriptor* descriptor, const char* data, bool pointers_are_offsets);

    /**
     * Push DDF message to Lua stack. Invokes any registered decoder
     * @note the pointers_are_offsets is set as false
     * @param L Lua state
     * @param descriptor Field descriptor
     * @param data DDF data
     */
    void PushDDF(lua_State* L, const dmDDF::Descriptor* descriptor, const char* data);

    void RegisterDDFDecoder(void* descriptor, MessageDecoder decoder);

    /**
     * Removes a hash value from the currently known hashes.
     * @param L Lua state
     * @param hash Hash value to release
     */
    void ReleaseHash(lua_State* L, dmhash_t hash);

    /**
     * Check if the value at #index is a FloatVector
     * @param L Lua state
     * @param index Index of the value
     * @return true if value at #index is a FloatVector
     */
    bool IsVector(lua_State *L, int index);

    /** get the value at index as a dmVMath::FloatVector*
     * Get the value at index as a dmVMath::FloatVector*
     * @param L [type:lua_State*] Lua state
     * @param index [type:int] Index of the value
     * @return v [type:dmVMath::FloatVector*] The pointer to the value, or 0 if not correct type
     */
    dmVMath::FloatVector* ToVector(lua_State *L, int index);

    /**
     * Push a FloatVector value onto the supplied lua state, will increase the stack by 1.
     * @param L Lua state
     * @param v Vector3 value to push
     */
    void PushVector(lua_State* L, dmVMath::FloatVector* v);

    /**
     * Check if the value in the supplied index on the lua stack is a Vector.
     * @param L Lua state
     * @param index Index of the value
     * @return The FloatVector value
     */
    dmVMath::FloatVector* CheckVector(lua_State* L, int index);

    /**
     * Check if the value in the supplied index on the lua stack is a boolean.
     * @param L Lua state
     * @param index Index of the value
     * @return The boolean value
     */
    bool CheckBoolean(lua_State* L, int index);

    /**
     * Push a Boolean value onto the supplied lua state, will increase the stack by 1.
     * @param L Lua state
     * @param v boolean value to push
     */
    void PushBoolean(lua_State* L, bool v);

    /**
     * Check if the value at #index is a URL
     * @param L Lua state
     * @param index Index of the value
     * @return true is value at #index is a URL
     */
    bool IsURL(lua_State *L, int index);

    /**
     * Push a URL value onto the supplied lua state, will increase the stack by 1
     * @param L Lua state
     * @param a URL value to push
     */
    void PushURL(lua_State* L, const dmMessage::URL& m);

    /**
     * Check if the value in the supplied index on the lua stack is a URL
     * @param L Lua state
     * @param index Index of the value
     * @return The URL value
     */
    dmMessage::URL* CheckURL(lua_State* L, int index);

    /**
     * Returns the URL of a script currently operating on the given lua state.
     * @param L Lua state
     * @param out_url Pointer to a URL to be written to
     * @return true if a URL could be found
     */
    bool GetURL(lua_State* L, dmMessage::URL* out_url);

    /**
     * Returns the user data of a script currently operating on the given lua state.
     * @param L Lua state
     * @param out_user_data Pointer to a uintptr_t to be written to
     * @return true if the user data could be found
     */
    bool GetUserData(lua_State* L, uintptr_t* out_user_data, uint32_t user_type_hash);


    /**
     * Returns an identifier that identifies the current instance set by SetInstance().
     * The id is guarranteed to be unique among the currently alive script instances.
     *
     * @param L Lua state
     * @return unique identifier for the instance
     */
    uintptr_t GetInstanceId(lua_State* L);

    /**
     * Create a "world" for this script, normally this matches a GO collection,
     * GUI scene or a RenderWorld.
     *
     * @param context Script context
     * @return the script world
     */
    HScriptWorld NewScriptWorld(HContext context);

    /**
     * Delete the script world
     *
     * @param script_world The script world created with NewScriptWorld
     */
    void DeleteScriptWorld(HScriptWorld script_world);

    /**
     * Update the script extensions
     *
     * @param script_world the script world created with NewScriptWorld
     * @param dt the delta time in the world in seconds
     */
    void UpdateScriptWorld(HScriptWorld script_world, float dt);

    /**
     * Update the script extensions using the fixed timestep
     *
     * @param script_world the script world created with NewScriptWorld
     * @param dt the delta time in the world in seconds
     */
    void FixedUpdateScriptWorld(HScriptWorld script_world, float dt);

    /**
     * Sets up the instance with associated data, expects SetInstance to have been
     * called prior to this function
     *
     * @param script_world the script world
     */
    void InitializeInstance(HScriptWorld script_world);

    /**
     * Removes the instance associated data, expects SetInstance to have been
     * called prior to this function
     *
     * @param script_world the script world
     */
    void FinalizeInstance(HScriptWorld script_world);

    /**
     * Set value by key using the META_GET_INSTANCE_CONTEXT_TABLE_REF meta table function
     *
     * Expects SetInstance() to have been set with an value that has a meta table
     * with META_GET_INSTANCE_CONTEXT_TABLE_REF method.
     *
     * @param L Lua state
     * @return true if the value could be store under the key
     *
     * Lua stack on entry
     *  [-2] key
     *  [-1] value
     *
     * Lua stack on exit
    */
    bool SetInstanceContextValue(lua_State* L);

    /**
     * Get value by key using the META_GET_INSTANCE_CONTEXT_TABLE_REF meta table function
     *
     * Expects SetInstance() to have been set with an value that has a meta table
     * with META_GET_INSTANCE_CONTEXT_TABLE_REF method.
     *
     * @param L Lua state
     *
     * Lua stack on entry
     *  [-1] key
     *
     * Lua stack on exit
     *  [-1] value or LUA_NIL
    */
    void GetInstanceContextValue(lua_State* L);

    /**
     * Resolves the instance local ref and pushes it to top of stack
     *
     * Expects SetInstance() to have been set with an value that has a meta table
     * with META_GET_INSTANCE_CONTEXT_TABLE_REF method.
     *
     * @param L Lua state
     * @param ref the instance local ref
     *
     * Lua stack on entry
     *
     * Lua stack on exit
     *  [-1] value or LUA_NIL
     */
    void ResolveInInstance(lua_State* L, int ref);

    HContext GetScriptWorldContext(HScriptWorld script_world);

    /**
     * Set value by key in the context table associated with the script world
     *
     * @param script_world the script world created with NewScriptWorld
     *
     * Lua stack on entry
     *  [-2] key
     *  [-1] value
     *
     * Lua stack on exit
    */
    void SetScriptWorldContextValue(HScriptWorld script_world);

    /**
     * Get value by key from the context table associated with the script world
     *
     * @param script_world the script world created with NewScriptWorld
     *
     * Lua stack on entry
     *  [-1] key
     *
     * Lua stack on exit
     *  [-1] value
    */
    void GetScriptWorldContextValue(HScriptWorld script_world);

    /**
     * Generate a new unique script ID.
     *
     * This function is responsible for producing a unique 32-bit identifier
     * that can be used to uniquely identify a script instance during its lifetime.
     * The returned ID is guaranteed to never be INVALID_SCRIPT_ID.
     *
     * @return a unique non-zero uint32_t script identifier
     */
    uint32_t GenerateUniqueScriptId();

    /**
     * Write the current Lua traceback to a bounded character buffer. Elided and
     * truncated frames are identified explicitly in the resulting string.
     * @param lua context
     * @param header the text written before the traceback entries
     * @param buffer the buffer to write the traceback to
     * @param buffer_size the size of the buffer. A non-empty buffer is always
     *                    null-terminated.
     */
    void WriteLuaTraceback(lua_State* L, const char* header, char* buffer, uint32_t buffer_size);

    /**
     * Retrieve config file handle from the context
     * @param context script context
     * @return config file handle
     */
    dmConfigFile::HConfig GetConfigFile(HContext context);

    /**
     * Retrieve resource factory handle from the context
     * @param context script context
     * @return factory Resource factory handle
     */
    dmResource::HFactory GetResourceFactory(HContext context);

    /**
     * Add (load) module
     * @param context script context
     * @param source lua script to load; its executable bytes are copied
     * @param script_name script-name. Should be in lua require-format, i.e. syntax use for the require statement. e.g. x.y.z without any extension
     * @param resource the resource will be released throught the resource system at finalization
     * @param path_hash hashed path of the originating resource
     * @return RESULT_OK on success
     */
    Result AddModule(HContext context, dmLuaDDF::LuaSource *source, const char *script_name, void* resource, dmhash_t path_hash);

    /**
     * Prepare a compiled module chunk on L during registration, returning zero on success, or an error message and a nonzero Lua status on failure.
     * Syntax errors are retained until require; other failures abort registration.
     * The module registry retains the resource until the context is finalized.
     */
    typedef int (*ModuleLoader)(HContext context, lua_State* L, void* resource);

    /**
     * Register and prepare a module. Its body executes when required.
     * @param context script context
     * @param source executable bytes and diagnostic filename when loader is null; otherwise unused
     * @param script_name module name in require format
     * @param resource resource passed to loader and released at finalization
     * @param path_hash hashed path of the originating resource
     * @param loader prepares a compiled chunk or an error message during registration without executing the chunk
     * @return RESULT_OK on success
     */
    Result AddModule(HContext context, dmLuaDDF::LuaSource* source, const char* script_name, void* resource, dmhash_t path_hash, ModuleLoader loader);

    /**
     * Reload loaded module
     * @param context script context
     * @param source lua source to load
     * @param path_hash hashed path, see AddModule
     * @return RESULT_OK on success
     */
    Result ReloadModule(HContext context, dmLuaDDF::LuaSource *source, dmhash_t path_hash);

    /**
     * Check if a module is loaded
     * @param context script context
     * @param script_name script name, see AddModule
     * @return true if loaded
     */
    bool ModuleLoaded(HContext context, const char* script_name);

    /**
     * Check if a module is loaded by hash
     * @param context script context
     * @param path_hash hashed path, see AddModule
     * @return true if loaded
     */
    bool ModuleLoaded(HContext context, dmhash_t path_hash);

    /**
     * Sets the type key in the table to the type name.
     * @param L lua state
     * @param meta_table_index the stack index of the meta table
     * @param name user type name
     * @return type_key the hash key registered for this user type
     */
    uint32_t SetUserType(lua_State* L, int meta_table_index, const char* name);

    /**
     * Register a user type along with methods and meta methods.
     * It registers the type in the global context
     * @param L lua state
     * @param name user type name
     * @param methods array of methods
     * @param meta array of meta methods
     * @return type_key the hash key registered for this user type
     */
    uint32_t RegisterUserType(lua_State* L, const char* name, const luaL_reg methods[], const luaL_reg meta[]);

    /**
     * Register an object oriented style user type along with methods.
     * It doesn't register the type in the global context
     * @param L lua state
     * @param name user type name
     * @param meta array of meta methods and object functions
     * @return type_key the hash key registered for this user type
     */
    uint32_t RegisterUserTypeLocal(lua_State* L, const char* name, const luaL_reg meta[]);

    /**
     * Gets the type key of a user datas meta table.
     * @param L lua state
     * @param user_data_index the stack index of the user data
     * @return type_key the hash key for the user data meta table, 0 if type is not set
     */
    uint32_t GetUserType(lua_State* L, int user_data_index);

    enum ScriptUserType
    {
        SCRIPT_TYPE_VECTOR3,
        SCRIPT_TYPE_VECTOR4,
        SCRIPT_TYPE_QUAT,
        SCRIPT_TYPE_MATRIX4,
        SCRIPT_TYPE_VECTOR,
        SCRIPT_TYPE_HASH,
        SCRIPT_TYPE_URL,
        SCRIPT_TYPE_UNKNOWN,
    };

    ScriptUserType GetBuiltinUserType(lua_State* L, int index);

    enum URLResolveResult
    {
        URL_RESOLVE_OK,
        URL_RESOLVE_NO_SENDER,
        URL_RESOLVE_INVALID_TYPE,
        URL_RESOLVE_INVALID_SOCKET,
        URL_RESOLVE_SOCKET_NOT_FOUND,
    };

    // Borrows the path from hash or URL userdata, or returns null for other types.
    // For URL userdata, out_url also points to the original URL. Both pointers
    // remain valid while the argument is on the Lua stack.
    const dmhash_t* ToURLPath(lua_State* L, int index, const dmMessage::URL** out_url);
    // Both output URLs are written on success. A sender is required.
    URLResolveResult TryResolveURL(lua_State* L, int index, dmMessage::URL* receiver, dmMessage::URL* sender);
    // Raises the Lua error for the target argument, or returns zero on success.
    int RaiseURLResolveError(lua_State* L, int index, URLResolveResult result);

    // Resolve a Lua target using the caller's native sender and path resolver.
    // The path is a borrowed slice of the URL and may end at a fragment delimiter.
    typedef void (*URLPathResolver)(void* user_data, const char* path, uint32_t path_size, dmhash_t* out_hash);
    struct URLResolveParams
    {
        dmMessage::URL  m_Sender;
        URLPathResolver m_ResolvePath;
        union
        {
            void* m_UserData;      // Context for a native path resolver.
            int   m_InstanceIndex; // Absolute stack index for Lua path resolution, or zero if the caller has no URL.
        };
    };
    // Pass the caller's absolute stack index and its GetUserType result. Keep it on the stack while resolving targets.
    void GetLuaURLResolveParams(lua_State* L, int instance_index, uint32_t user_type, URLResolveParams* params);
    // Resolve a target without fetching the caller again or raising a Lua argument error.
    URLResolveResult TryResolveURL(lua_State* L, int index, dmMessage::URL* receiver, const URLResolveParams& params);
    void             ResolveURL(lua_State* L, int index, dmMessage::URL* receiver, const URLResolveParams& params);

    /**
     * Validates type of user data and returns pointer to it.
     * @param L lua state
     * @param user_data_index the stack index of the user data
     * @param type_hash the type of the user data we require
     * @return pointer to the user data, 0 if the value at user_data_index is not the correct type
     */
    void* ToUserType(lua_State* L, int user_data_index, uint32_t type_hash);

    /**
     * Validates type of user data and returns pointer to it.
     * @param L lua state
     * @param user_data_index the stack index of the user data
     * @param type_hash the type of the user data we require
     * @param error_message luaL_error error message to output if data is not correct type, if 0 a lua typeerror is issued
     * @return pointer to the user data, a lua error is issued if the value at user_data_index is not the correct type
     */
    void* CheckUserType(lua_State* L, int user_data_index, uint32_t type_hash, const char* error_message);

    /**
     * Wraps luaL_loadbuffer but takes dmLuaDDF::LuaSource instead of buffer directly.
     */
    int LuaLoad(lua_State *L, dmLuaDDF::LuaSource* source);

    /** Gets the number of references currently kept
     * @return the total number of references in the game
    */
    int GetLuaRefCount();

    /** Upon engine restart, the reference count should be reset
    */
    void ClearLuaRefCount();

    // Internal component requests use this value in m_UserData2 to bypass script handlers.
    const uintptr_t MESSAGE_SKIP_SCRIPT = UINTPTR_MAX;

    // Instance-local references for callbacks kept in an owning component or queued message.
    struct CallbackRef
    {
        lua_State* m_L;
        int        m_ContextTableRef;
        int        m_Callback;
        uint32_t   m_ContextTableId;
        uint32_t   m_UniqueScriptId;
    };

    // Transfer ownership with the message or release the references once with DestroyCallbackRef.
    bool CreateCallbackRef(lua_State* L, int index, CallbackRef* callback);
    void DestroyCallbackRef(CallbackRef* callback);

    // The callback must be embedded in data. On success the message owns it until delivery or disposal.
    dmMessage::Result PostCallbackMessage(const dmMessage::URL* sender, const dmMessage::URL* receiver, dmhash_t id, const CallbackRef* callback, const dmDDF::Descriptor* descriptor, const void* data, uint32_t size);

    // Transfers a one-shot reference, or returns LUA_NOREF for a stale recipient or internal request.
    int TakeMessageCallback(dmMessage::Message* message, uint32_t script_id);

    /** Gets the memory usage by lua (in kilobytes)
    * @param L lua state
    * @return the number of kilobytes lua uses
    */
    uint32_t GetLuaGCCount(lua_State* L);

// DEPRECATED
// I really don't like this callback setup (mistake on my part). It's clunky.
// Perhaps better to have a lambda function? (now that all compilers support C++11) /MAWE
    /** A helper function for the user to easily push Lua stack arguments prior to invoking the callback
     */
    typedef void (*LuaCallbackUserFn)(lua_State* L, void* user_context);

    /** Invokes a Lua callback. User can pass a custom function for pushing extra Lua arguments
     * to the stack, prior to the call
     * Returns true on success and false on failure. In case of failure, an error will be logged.
     *
     * The function takes care of setting up and restoring the current instance.
     */
    bool InvokeCallback(LuaCallbackInfo* cbk, LuaCallbackUserFn fn, void* user_context);
// END DEPRECATED

    /**
     * Get an integer value at a specific key in a table.
     * @param L lua state
     * @param table_index Index of table on Lua stack
     * @param key Key string
     * @param default_value Value to return if key is not found
     * @return Integer value at key, or the default value if not found or invalid value type.
     */
    int GetTableIntValue(lua_State* L, int table_index, const char* key, int default_value);

    /**
     * Get an string value at a specific key in a table.
     * @param L lua state
     * @param table_index Index of table on Lua stack
     * @param key Key string
     * @param default_value Value to return if key is not found
     * @return String value at key, or the default value if not found or invalid value type.
     */
    const char* GetTableStringValue(lua_State* L, int table_index, const char* key, const char* default_value);

    /**
     * Build a profiler function name string and calculate its hash.
     * @param L lua state
     * @param optional_callback_index Index of optional function ref on Lua stack - zero if no callback on stack
     * @param source_file_name Default source file name (may be overriden by callback info)
     * @param function_name Default function name (may be overriden by callback info)
     * @param optional_message_name Optional message name
     * @param buffer Buffer to receive the string
     * @param buffer_size size of buffer in bytes
     * @return Pointer to buffer
     */
    const char* GetProfilerString(lua_State* L, int optional_callback_index, const char* source_file_name, const char* function_name, const char* optional_message_name, char* buffer, uint32_t buffer_size);

    /**
     * Prints the current stack (uses dmLogInfo)
     * @param L lua state
     */
    void PrintStack(lua_State* L);

} // dmScript

#endif // DM_SCRIPT_H
