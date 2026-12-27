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

#ifndef DMSDK_EXTENSION_H
#define DMSDK_EXTENSION_H

#include <stdbool.h>
#include <dmsdk/dlib/deprecated.h>
#include <dmsdk/resource/resource.h>

#include <dmsdk/dlib/align.h> // DM_ALIGNED
#include <dmsdk/dlib/configfile.h>
#include <dmsdk/dlib/context_registry.h>

#if defined(__cplusplus)
extern "C" {
#endif

// TODO: Try to forward declare
// TODO: Try to design away the contents of the context
#include <dmsdk/lua/lua.h>
#include <dmsdk/lua/lauxlib.h>

/*# Extension API documentation
 *
 * Functions for creating and controlling engine native extension libraries.
 *
 * @document
 * @name Extension
 * @language C
 */

/*# result enumeration
 *
 * Result enumeration.
 *
 * @enum
 * @name ExtensionResult
 * @member EXTENSION_RESULT_OK The callback succeeded.
 * @member EXTENSION_RESULT_INIT_ERROR In Initialize, skip this extension's Update and Finalize callbacks and continue startup. In Register or AppInitialize, abort startup.
 * @member EXTENSION_RESULT_INIT_FATAL_ERROR In Initialize, abort engine startup.
 * @member EXTENSION_RESULT_KEEP_REGISTERED In AppFinalize, defer unregistration across an engine reboot.
 */
typedef enum ExtensionResult
{
    EXTENSION_RESULT_OK               =  0,
    EXTENSION_RESULT_INIT_ERROR       = -1,
    EXTENSION_RESULT_INIT_FATAL_ERROR = -2,
    EXTENSION_RESULT_KEEP_REGISTERED  =  1,
} ExtensionResult;


/*# event id enumeration
 *
 * Event id enumeration.
 *
 * EVENT_ID_ICONIFYAPP and EVENT_ID_DEICONIFYAPP only available on [icon:osx] [icon:windows] [icon:linux]
 *
 * @enum
 * @name ExtensionEventID
 * @member EXTENSION_EVENT_ID_ACTIVATEAPP
 * @member EXTENSION_EVENT_ID_DEACTIVATEAPP
 * @member EXTENSION_EVENT_ID_ICONIFYAPP
 * @member EXTENSION_EVENT_ID_DEICONIFYAPP
 * @member EXTENSION_EVENT_ID_ENGINE_INITIALIZED
 * @member EXTENSION_EVENT_ID_ENGINE_DELETE
 *
 */
typedef enum ExtensionEventID
{
    EXTENSION_EVENT_ID_ACTIVATEAPP,
    EXTENSION_EVENT_ID_DEACTIVATEAPP,
    EXTENSION_EVENT_ID_ICONIFYAPP,
    EXTENSION_EVENT_ID_DEICONIFYAPP,
    EXTENSION_EVENT_ID_ENGINE_INITIALIZED,
    EXTENSION_EVENT_ID_ENGINE_DELETE,
} ExtensionEventID;

/*# extra callback type
 *
 * Extra callback type for RegisterCallback function.
 *
 * @enum
 * @name ExtensionCallbackType
 * @member EXTENSION_CALLBACK_PRE_RENDER
 * @member EXTENSION_CALLBACK_POST_RENDER
 *
 */
typedef enum ExtensionCallbackType
{
    EXTENSION_CALLBACK_PRE_RENDER,
    EXTENSION_CALLBACK_POST_RENDER,
} ExtensionCallbackType;

/*# engine exit code
 *
 * Engine exit code.
 *
 * @enum
 * @name ExtensionAppExitCode
 * @member EXTENSION_APP_EXIT_CODE_NONE
 * @member EXTENSION_APP_EXIT_CODE_REBOOT
 * @member EXTENSION_APP_EXIT_CODE_EXIT
 *
 */
typedef enum ExtensionAppExitCode
{
    EXTENSION_APP_EXIT_CODE_NONE     =  0,
    EXTENSION_APP_EXIT_CODE_REBOOT   =  1,
    EXTENSION_APP_EXIT_CODE_EXIT     = -1,
} ExtensionAppExitCode;

/*#
 * The extension app parameters
 * @struct
 * @name ExtensionAppParams
 * @member m_ConfigFile [type:HConfigFile] Deprecated
 * @member m_ExitStatus [type:ExtensionAppExitCode] App exit code
 */
typedef struct ExtensionAppParams
{
    HConfigFile                 m_ConfigFile; // Deprecated. Here for backwards compatibility
    ExtensionAppExitCode        m_ExitStatus;
    struct ExtensionParamsImpl* m_Impl;
} ExtensionAppParams;

/*#
 * Parameters for an extension's engine lifecycle, update, render and event callbacks.
 * @struct
 * @name ExtensionParams
 * @member m_ConfigFile [type:HConfigFile] The game project settings (including overrides and plugins)
 * @member m_ResourceFactory [type:HResourceFactory] The game resource factory / repository
 * @member m_L [type:lua_State*] The Lua state.
 */
typedef struct ExtensionParams
{
    // NOTE: we'd like to hide these implementation details, in favor of getting the contexts
    HConfigFile         m_ConfigFile;       //!< Deprecated. Use m_Contexts instead
    HResourceFactory    m_ResourceFactory;  //!< Deprecated. Use m_Contexts instead
    lua_State*          m_L;                //!< Deprecated. Use m_Contexts instead

    struct ExtensionParamsImpl* m_Impl;
} ExtensionParams;

/*#
 * Extension event
 * @note Deprecated. Use FExtensionEventCallback with ExtensionSetEventFn.
 * @struct
 * @name ExtensionEvent
 * @member m_Event [type:ExtensionEventID]
 */
typedef struct ExtensionEvent
{
    enum ExtensionEventID m_Event;
} ExtensionEvent;

/*# broadcast an extension event
 * Synchronously delivers an event to every eligible generic extension handler.
 * The engine accepts arbitrary event hashes and opaque payloads without event
 * or payload registration. Receivers ignore event ids they do not recognize.
 * Use extension-specific names for custom events; names beginning with `_dm_event_`
 * are reserved for engine events.
 *
 * This function is not thread-safe. Call only on the engine thread. Callbacks run
 * on the calling thread; no queuing or worker-thread marshalling occurs. Nested
 * dispatch is supported. Delivery order is unspecified; events cannot be consumed.
 * The context registry and payload are borrowed until return. Each broadcast
 * supplies callback parameters using the registry's contexts and each receiver's
 * user data. Event parameters have a delta time of zero.
 * The sender retains ownership. Data is read-only to receivers. Passing null
 * data with data_size zero sends a payload-free event. The engine forwards
 * the payload without interpreting its contents.
 * @name ExtensionBroadcastEvent
 * @param context_registry [type:HContextRegistry] borrowed engine context registry, or null for no contexts
 * @param event_id [type:dmhash_t] hash of the event name
 * @param data [type:const void*] borrowed payload, or null for a payload-free event
 * @param data_size [type:uint32_t] payload size in bytes; zero for a payload-free event
 * @examples
 * ```c
 * HContextRegistry context_registry = ExtensionParamsGetContextRegistry(params);
 * uint32_t value = 42;
 * ExtensionBroadcastEvent(context_registry, dmHashString64("my_extension.changed"), &value, sizeof(value));
 * ```
 */
void ExtensionBroadcastEvent(HContextRegistry context_registry, dmhash_t event_id, const void* data, uint32_t data_size);

/*#
 * Initializes an extension app params struct
 * NOTE: this is an opaque struct, do not use it's members directly!
 * @name ExtensionAppParamsInitialize
 * @param app_params [type:ExtensionAppParams*] the params
 */
void ExtensionAppParamsInitialize(ExtensionAppParams* app_params);

/*#
 * Finalizes an extension app params struct (deallocates internal memory)
 * @name ExtensionAppParamsFinalize
 * @param app_params [type:ExtensionAppParams*] the params
 */
void ExtensionAppParamsFinalize(ExtensionAppParams* params);


/*#
 * Initializes an extension params struct
 * NOTE: this is an opaque struct, do not use it's members directly!
 * @name ExtensionParamsInitialize
 * @param app_params [type:ExtensionParams*] the params
 */
void ExtensionParamsInitialize(ExtensionParams* app_params);

/*#
 * Finalizes an extension  params struct (deallocates internal memory)
 * @name ExtensionParamsFinalize
 * @param app_params [type:ExtensionParams*] the params
 */
void ExtensionParamsFinalize(ExtensionParams* params);

/*#
 * Gets the context registry used by the extension app params.
 * @name ExtensionAppParamsGetContextRegistry
 * @param params [type:ExtensionAppParams*] the params
 * @return context_registry [type:HContextRegistry] the context registry
 */
HContextRegistry ExtensionAppParamsGetContextRegistry(ExtensionAppParams* params);

/*#
 * Gets the context registry used by the extension params.
 * @name ExtensionParamsGetContextRegistry
 * @param params [type:ExtensionParams*] the params
 * @return context_registry [type:HContextRegistry] the context registry
 */
HContextRegistry ExtensionParamsGetContextRegistry(ExtensionParams* params);

/*# get the extension's application user data
 * Returns the pointer associated with this extension by ExtensionSetUserData.
 * Available during AppInitialize and AppFinalize, including failed initialization
 * cleanup. Returns null if no pointer was set or outside an extension callback.
 * The extension owns the memory; do not retain the borrowed parameters.
 * @name ExtensionAppParamsGetUserData
 * @param params [type:const ExtensionAppParams*] valid application callback parameters
 * @return user_data [type:void*] this extension's user data, or null
 */
void* ExtensionAppParamsGetUserData(const ExtensionAppParams* params);

/*# get the extension's user data
 * Returns the pointer associated with this extension by ExtensionSetUserData
 * during Initialize, Update, Finalize, pre/post-render and event callbacks.
 * Nested callback delivery restores the outer callback's pointer on return.
 * Returns null if no pointer was set or outside an extension callback.
 * The extension owns the memory; do not retain the borrowed parameters.
 * @name ExtensionParamsGetUserData
 * @param params [type:const ExtensionParams*] valid callback parameters
 * @return user_data [type:void*] this extension's user data, or null
 */
void* ExtensionParamsGetUserData(const ExtensionParams* params);

/*# extension parameter enumeration
 *
 * Parameters available through [ref:ExtensionParamsGetFloat].
 *
 * @enum
 * @name ExtensionParam
 * @member EXTENSION_PARAM_DT engine update delta time
 * @member EXTENSION_PARAM_TIME accumulated engine simulation time
 */
typedef enum ExtensionParam
{
    EXTENSION_PARAM_DT,
    EXTENSION_PARAM_TIME,
} ExtensionParam;

/*#
 * Gets a float from the extension callback parameters.
 *
 * Supported parameters:
 *
 * | Parameter | Description |
 * | --------- | ----------- |
 * | `EXTENSION_PARAM_DT` | Current engine update delta in seconds, before collection-proxy time scaling. Zero outside the extension update callback. |
 * | `EXTENSION_PARAM_TIME` | Accumulated engine simulation time in seconds, including the current update, before collection-proxy time scaling. Matches the time supplied to shaders. Zero outside the extension update callback. |
 *
 * Simulation time follows the engine's timestep handling, including pauses and
 * timestep clamping; it is not wall-clock elapsed time.
 *
 * @name ExtensionParamsGetFloat
 * @param params [type:const ExtensionParams*] valid parameters for the current callback
 * @param param [type:ExtensionParam] parameter to read, for example `EXTENSION_PARAM_DT`
 * @param out_value [type:float*] output value; left unchanged if the parameter is unsupported
 * @return result [type:bool] true if the parameter is supported, otherwise false
 */
bool ExtensionParamsGetFloat(const ExtensionParams* params, ExtensionParam param, float* out_value);

/*#
 * Sets a context using a specified name
 * @note Deprecated. Use [ref:ContextRegistrySet] on [ref:HContextRegistry] instead.
 * @name ExtensionAppParamsSetContext
 * @param params [type:ExtensionAppParams] the params
 * @param name [type:const char*] the context name
 * @param context [type:void*] the context
 * @return result [type:int] 0 if successful
 */
int ExtensionAppParamsSetContext(ExtensionAppParams* params, const char* name, void* context);

/*#
 * Gets a context using a specified name
 * @note Deprecated. Use [ref:ContextRegistryGet] on [ref:HContextRegistry] instead.
 * @name ExtensionAppParamsGetContextByName
 * @param params [type:ExtensionAppParams] the params
 * @param name [type:const char*] the context name
 * @return context [type:void*] The context, if it exists
 */
void* ExtensionAppParamsGetContextByName(ExtensionAppParams* params, const char* name);

/*#
 * Gets a context using a specified name hash
 * @note Deprecated. Use [ref:ContextRegistryGetByHash] on [ref:HContextRegistry] instead.
 * @name ExtensionAppParamsGetContext
 * @param params [type:ExtensionAppParams] the params
 * @param name_hash [type:dmhash_t] the context name hash
 * @return context [type:void*] The context, if it exists
 */
void* ExtensionAppParamsGetContext(ExtensionAppParams* params, dmhash_t name_hash);

/*# get the app exit code
* @name ExtensionAppParamsGetAppExitCode
* @param app_params [type:dmExtension::AppParams*] The app params sent to the extension dmExtension::AppInitialize / dmExtension::AppInitialize
* @return code [type:ExtensionAppExitCode] engine exit code
*/
ExtensionAppExitCode ExtensionAppParamsGetAppExitCode(ExtensionAppParams* app_params);

/*#
 * Sets a context using a specified name
 * @note Deprecated. Use [ref:ContextRegistrySet] on [ref:HContextRegistry] instead.
 * @name ExtensionParamsSetContext
 * @param params [type:ExtensionParams] the params
 * @param name [type:const char*] the context name
 * @param context [type:void*] the context
 * @return result [type:int] 0 if successful
 */
int ExtensionParamsSetContext(ExtensionParams* params, const char* name, void* context);

/*#
 * Gets a context using a specified name
 * @note Deprecated. Use [ref:ContextRegistryGet] on [ref:HContextRegistry] instead.
 * @name ExtensionParamsGetContextByName
 * @param params [type:ExtensionParams] the params
 * @param name [type:const char*] the context name
 * @return context [type:void*] The context, if it exists
 */
void* ExtensionParamsGetContextByName(ExtensionParams* params, const char* name);

/*#
 * Gets a context using a specified name hash
 * @note Deprecated. Use [ref:ContextRegistryGetByHash] on [ref:HContextRegistry] instead.
 * @name ExtensionParamsGetContext
 * @param params [type:ExtensionParams] the params
 * @param name_hash [type:dmhash_t] the context name hash
 * @return context [type:void*] The context, if it exists
 */
void* ExtensionParamsGetContext(ExtensionParams* params, dmhash_t name_hash);




/*#
 * Callback when the app is being initialized. Called before [ref:FExtensionInitialize]
 * @note There is no guarantuee of initialization order. If an extension requires another extension to be initialized,
 *       that should be handled in [ref:FExtensionInitialize].
 * @typedef
 * @name FExtensionAppInitialize
 * @param params [type:ExtensionAppParams]
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK if all went ok
 */
typedef ExtensionResult (*FExtensionAppInitialize)(ExtensionAppParams*);

/*#
 * Called when the app is being finalized. On EXTENSION_APP_EXIT_CODE_REBOOT,
 * extensions with register and unregister callbacks can return EXTENSION_RESULT_KEEP_REGISTERED.
 * The engine retains the callbacks and registration user data, skips the next
 * register call and runs AppInitialize with the new engine context. Release
 * references to the old engine, Lua state and context registry before returning.
 * If the next app never initializes, the session ends with one unregister call.
 * @typedef
 * @name FExtensionAppFinalize
 * @param params [type:ExtensionAppParams]
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK or EXTENSION_RESULT_KEEP_REGISTERED on reboot.
 */
typedef ExtensionResult (*FExtensionAppFinalize)(ExtensionAppParams*);

/*#
 * Callback after all extensions have been called with [ref:FExtensionAppInitialize]
 * @typedef
 * @name FExtensionInitialize
 * @param params [type:ExtensionParams]
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK on success, EXTENSION_RESULT_INIT_ERROR to continue without this extension's updates, or EXTENSION_RESULT_INIT_FATAL_ERROR to abort startup.
 */
typedef ExtensionResult (*FExtensionInitialize)(ExtensionParams*);

/*#
 * Calls for the finalization of an extension
 * @note All extensions will be called with `FExtensionFinalize` before moving on to the next step, the [ref:FExtensionAppFinalize]
 * @typedef
 * @name FExtensionFinalize
 * @param params [type:ExtensionParams]
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK if all went ok
 */
typedef ExtensionResult (*FExtensionFinalize)(ExtensionParams*);

/*#
 * Updates an extension. Called for each game frame.
 * @typedef
 * @name FExtensionUpdate
 * @param params [type:ExtensionParams]
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK if all went ok
 */
typedef ExtensionResult (*FExtensionUpdate)(ExtensionParams*);

/*#
 * Receives an event from the engine
 * @note Deprecated. Use FExtensionEventCallback with ExtensionSetEventFn. A warning is logged once per registered legacy handler.
 * @typedef
 * @name FExtensionOnEvent
 * @param params [type:ExtensionParams]
 * @param event [type:ExtensionEvent] The current event
 */
typedef void (*FExtensionOnEvent)(ExtensionParams*, const ExtensionEvent*);

/*# Extra extension callback typedef
 *
 * Callback typedef for functions passed to RegisterCallback().
 *
 * @typedef
 * @name FExtensionCallback
 * @param params [type:ExtensionParams]
 * @return [type:ExtensionResult]
 */
typedef ExtensionResult (*FExtensionCallback)(ExtensionParams* params);

/*# receive a generic engine event
 * Synchronous delivery on the engine thread, after successful AppInitialize (or
 * when it is omitted) until that extension's AppFinalize begins. Engine Initialize is not required:
 * window events and cleanup after a failed initialization may have partial contexts.
 * Engine-owned registry entries are cleared as their contexts are destroyed;
 * Lua and resource-factory parameters can be null during application finalization.
 * Event dispatch is not thread-safe. Publish events only on the engine thread.
 * Callbacks run synchronously on the calling thread; dispatch
 * does not marshal calls from worker threads. Nested dispatch on the same
 * engine thread is supported.
 * One catch-all callback receives every generic event. Parameters and data are
 * borrowed for this call only. Inspect event_id to choose which events to handle;
 * no per-event registration is required. Payload-free events pass null data and
 * data_size zero. Receivers interpret data according to the event's documented
 * payload type and size. Delivery order between extensions is unspecified.
 * All events are broadcasts; every eligible handler is called
 * and events cannot be consumed. Extensions can publish custom events through
 * ExtensionBroadcastEvent. Ignore ids you do not recognize.
 *
 * Built-in engine event definitions are available in
 * `<dmsdk/engine/engine_event.h>`.
 *
 * @typedef
 * @name FExtensionEventCallback
 * @param params [type:ExtensionParams*] callback parameters; available contexts depend on lifecycle phase
 * @param event_id [type:dmhash_t] event name hash
 * @param data [type:const void*] immutable borrowed payload, or null
 * @param data_size [type:uint32_t] payload size in bytes; zero for payload-free events
 */
typedef void (*FExtensionEventCallback)(ExtensionParams* params, dmhash_t event_id, const void* data, uint32_t data_size);

/*# extension handle
 * Opaque extension configuration handle. Borrowed during the register and
 * unregister callbacks; do not retain it. Configure callbacks only in register.
 * @typedef
 * @name HExtension
 */
typedef struct ExtensionDesc* HExtension;

/*# configure an extension
 * Called before any AppInitialize unless registration was retained on reboot.
 * Configure lifecycle callbacks through the ExtensionSet*Fn functions.
 * An update-only extension does not need an Initialize callback.
 * If registration fails, release any partially created state
 * before returning; unregister is called only after successful registration.
 * @typedef
 * @name FExtensionRegister
 * @param extension [type:HExtension] borrowed extension configuration handle
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK on success
 */
typedef ExtensionResult (*FExtensionRegister)(HExtension extension);

/*# unregister an extension
 * Called once after all AppFinalize callbacks for each successful registration,
 * including when a later initialization callback failed. A retained registration
 * can outlive several engines and is released at session end if still pending.
 * The handle remains valid for this call. Release registration-owned state here.
 * @typedef
 * @name FExtensionUnregister
 * @param extension [type:HExtension] borrowed extension configuration handle
 * @return result [type:ExtensionResult] EXTENSION_RESULT_OK on success
 */
typedef ExtensionResult (*FExtensionUnregister)(HExtension extension);

/*# associate user data with an extension
 * Call only from the register callback. The engine borrows this pointer;
 * it does not allocate, copy or free the memory. Passing null clears it.
 * Retrieve it from callback parameters with ExtensionParamsGetUserData or
 * ExtensionAppParamsGetUserData, and from the unregister callback with
 * ExtensionGetUserData. Keep it valid through all callbacks, then release
 * it in unregister. If registration fails, release it before returning because
 * unregister is not called. The pointer resets to null before each registration
 * and after unregister. It stays valid across reboots that retain registration.
 * @name ExtensionSetUserData
 * @param extension [type:HExtension] borrowed extension configuration handle
 * @param user_data [type:void*] extension-owned pointer, or null
 */
void ExtensionSetUserData(HExtension extension, void* user_data);

/*# get an extension's user data
 * Use during register or unregister to retrieve the pointer associated with
 * this extension by ExtensionSetUserData. The extension owns the memory.
 * @name ExtensionGetUserData
 * @param extension [type:HExtension] borrowed extension configuration handle
 * @return user_data [type:void*] this extension's user data, or null
 */
void* ExtensionGetUserData(HExtension extension);

/*# set the application initialization callback
 * Call only from the register callback. Passing null clears the callback.
 * @name ExtensionSetAppInitializeFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionAppInitialize] callback, or null
 */
void ExtensionSetAppInitializeFn(HExtension extension, FExtensionAppInitialize fn);

/*# set the application finalization callback
 * Call only from the register callback. Passing null clears the callback.
 * @name ExtensionSetAppFinalizeFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionAppFinalize] callback, or null
 */
void ExtensionSetAppFinalizeFn(HExtension extension, FExtensionAppFinalize fn);

/*# set the engine initialization callback
 * Call only from the register callback. Passing null clears the callback.
 * @name ExtensionSetInitializeFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionInitialize] callback, or null
 */
void ExtensionSetInitializeFn(HExtension extension, FExtensionInitialize fn);

/*# set the engine finalization callback
 * Call only from the register callback. Passing null clears the callback.
 * @name ExtensionSetFinalizeFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionFinalize] callback, or null
 */
void ExtensionSetFinalizeFn(HExtension extension, FExtensionFinalize fn);

/*# set the engine update callback
 * Call only from the register callback. Passing null clears the callback.
 * Updates begin after successful engine initialization and stop before Finalize,
 * even when no Initialize or Finalize callback is configured.
 * @name ExtensionSetUpdateFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionUpdate] callback, or null
 */
void ExtensionSetUpdateFn(HExtension extension, FExtensionUpdate fn);

/*# set the pre-render callback
 * Call only from the register callback. Passing null clears the callback.
 * Delivery requires successful AppInitialize, or no AppInitialize callback, and
 * stops before AppFinalize. It does not require an Initialize callback.
 * @name ExtensionSetPreRenderFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionCallback] callback, or null
 */
void ExtensionSetPreRenderFn(HExtension extension, FExtensionCallback fn);

/*# set the post-render callback
 * Call only from the register callback. Passing null clears the callback.
 * Delivery requires successful AppInitialize, or no AppInitialize callback, and
 * stops before AppFinalize. It does not require an Initialize callback.
 * @name ExtensionSetPostRenderFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionCallback] callback, or null
 */
void ExtensionSetPostRenderFn(HExtension extension, FExtensionCallback fn);

/*# set the generic event callback
 * Call only from the register callback. One handler receives all generic
 * events; use the callback's event_id to select events. No event-name argument
 * or per-event registration is needed. Passing null clears it.
 * A retained callback resumes after AppInitialize. Missed events are never replayed.
 * @name ExtensionSetEventFn
 * @param extension [type:HExtension] extension configuration handle
 * @param fn [type:FExtensionEventCallback] callback, or null
 */
void ExtensionSetEventFn(HExtension extension, FExtensionEventCallback fn);

/*# Used when registering new extensions
 * @constant
 * @name ExtensionDescBufferSize
 */
// internal
#define DM_EXTENSION_DESC_BUFFER_SIZE 128
static const size_t ExtensionDescBufferSize = DM_EXTENSION_DESC_BUFFER_SIZE;

/*#
 * Extension declaration helper. Internal function. Use DM_DECLARE_EXTENSION
 * @note Deprecated. Use the three-argument declaration and setters instead.
 * @name ExtensionRegister
 * @param desc [type:void*] A persistent buffer of at least 128 bytes.
 * @param desc_size [type:const char*] size of buffer holding desc. in bytes
 * @param name [type:const char*] extension name. Copied for the process lifetime, retaining at most 15 bytes plus NUL.
 * @param app_initialize [type:FExtensionAppInitialize] app-init function. May be null
 * @param app_finalize [type:FExtensionAppFinalize] app-final function. May be null
 * @param initialize [type:FExtensionInitialize] init function. May not be 0
 * @param finalize [type:FExtensionFinalize] finalize function. May not be 0
 * @param update [type:FExtensionUpdate] update function. May be null
 * @param on_event [type:FExtensionOnEvent] event callback function. May be null
 */
DM_DEPRECATED("DM_DECLARE_EXTENSION with 8 arguments is deprecated; use DM_DECLARE_EXTENSION(name, register_fn, unregister_fn)")
void ExtensionRegister(void* desc,
    uint32_t desc_size,
    const char* name,
    FExtensionAppInitialize app_initialize,
    FExtensionAppFinalize   app_finalize,
    FExtensionInitialize    initialize,
    FExtensionFinalize      finalize,
    FExtensionUpdate        update,
    FExtensionOnEvent       on_event);

/*# extension declaration helper
 * Internal function used by the three-argument DM_DECLARE_EXTENSION macro.
 * The descriptor storage and name must remain valid for the process lifetime.
 * @name ExtensionRegisterDesc
 * @param desc [type:void*] aligned descriptor buffer
 * @param desc_size [type:uint32_t] descriptor buffer size in bytes
 * @param name [type:const char*] extension name
 * @param register_fn [type:FExtensionRegister] configuration callback
 * @param unregister_fn [type:FExtensionUnregister] cleanup callback, or null
 */
void ExtensionRegisterDesc(void* desc, uint32_t desc_size, const char* name, FExtensionRegister register_fn, FExtensionUnregister unregister_fn);

/** currently internal
 * @name ExtensionRegisterCallback
 * Used for registing a pre or post render callback
 */
bool ExtensionRegisterCallback(ExtensionCallbackType callback_type, FExtensionCallback func);

/*# Register application delegate
 *
 * Register an iOS application delegate for process-level callbacks such as launch
 * and remote notification registration. Multiple delegates are supported (Max 32).
 * Use application:willFinishLaunchingWithOptions: and
 * application:didFinishLaunchingWithOptions: for launch. The older
 * applicationDidFinishLaunching: callback is not synthesized.
 * Defold uses the UIScene lifecycle. Application activity, URL and user activity
 * callbacks are not forwarded from scenes; use [ref:ExtensionRegisteriOSUISceneDelegate].
 * The game window is created after application launch. Use scene connection to
 * access it, and scene connection options for cold-launch URLs and user activities.
 *
 * application:supportedInterfaceOrientationsForWindow: can override the game's
 * orientation settings, including on iOS 27 and later. The last nonzero mask
 * containing only valid UIInterfaceOrientationMask bits in delegate dispatch
 * order is used. Invalid masks are ignored. The application, scene, and root
 * view controller share this policy, including during full-screen presentations.
 *
 * The game's default mask comes from the DefoldSupportedInterfaceOrientations
 * Info.plist array, with DefoldSupportedInterfaceOrientations~ipad taking
 * precedence on iPad. If neither contains usable orientations, Defold falls back
 * to UISupportedInterfaceOrientations~ipad on iPad, then
 * UISupportedInterfaceOrientations. Arrays contain UIKit orientation names such
 * as UIInterfaceOrientationPortrait. The default policy excludes upside-down
 * portrait on iPhone. If no array is usable, all device-supported orientations
 * are allowed. The built-in manifest keeps the UIKit arrays broad and uses the
 * Defold array for the game's orientation settings.
 *
 * UIKit may ignore orientation restrictions, including on iPhone Duo's inner
 * display. Games must still handle window size changes.
 *
 * Register before scene connection to affect the initial orientation.
 * To update the policy after scene connection, call
 * setNeedsUpdateOfSupportedInterfaceOrientations on the root view controller
 * (iOS 16+) or attemptRotationToDeviceOrientation (iOS 15).
 *
 * @note Register before UIApplicationMain to receive launch callbacks. Registration
 * does not retain the delegate; keep it alive until it is unregistered.
 * This function is only available on iOS. [icon:ios]
 * @name ExtensionRegisteriOSUIApplicationDelegate
 * @param delegate [type:void*] An id<UIApplicationDelegate>.
 */
void ExtensionRegisteriOSUIApplicationDelegate(void* delegate);

/*# Unregister an application delegate
 *
 * Deregister a previously registered iOS application delegate.
 * This function is only available on iOS. [icon:ios]
 * @name ExtensionUnregisteriOSUIApplicationDelegate
 * @param delegate [type:void*] An id<UIApplicationDelegate>.
 */
void ExtensionUnregisteriOSUIApplicationDelegate(void* delegate);

/*# Register a scene delegate
 *
 * Register an iOS scene observer. Multiple delegates are supported (Max 32).
 * Defold owns the single game window and its scene configuration. Registered
 * observers receive scene connection/disconnection, activation/deactivation,
 * foreground/background, openURLContexts, continueUserActivity,
 * willContinueUserActivityWithType, didFailToContinueUserActivityWithType:error:
 * and didUpdateUserActivity callbacks. Other optional delegate methods are not
 * forwarded. No legacy UIApplicationDelegate callbacks are synthesized.
 *
 * Register before UIApplicationMain (for example in a static constructor) to
 * receive the initial scene connection. Extension app-initialize is too late.
 * Cold-launch URLs, user activities and notification responses are available in
 * UISceneConnectionOptions. Scene connection may precede Lua initialization;
 * extensions must retain any data they need to deliver to Lua later.
 *
 * @note Register and unregister on the main thread. Registration does not retain
 * the delegate; keep it alive until unregistering. Each event retains a snapshot
 * of its observers, so unregistering during delivery affects subsequent events.
 * Duplicate registrations are ignored. Late registration does not replay events.
 * This function is only available on iOS. [icon:ios]
 * @name ExtensionRegisteriOSUISceneDelegate
 * @param delegate [type:void*] An id<UISceneDelegate>.
 * @examples
 * ```objective-c
 * // myextension_ios.mm
 * \@interface MySceneDelegate : NSObject <UISceneDelegate>
 * - (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options;
 * - (void)scene:(UIScene*)scene openURLContexts:(NSSet<UIOpenURLContext*>*)contexts;
 * \@end
 *
 * struct MySceneDelegateRegistration
 * {
 *     MySceneDelegate* m_Delegate;
 *     MySceneDelegateRegistration()
 *     {
 *         m_Delegate = [[MySceneDelegate alloc] init];
 *         dmExtension::RegisteriOSUISceneDelegate(m_Delegate);
 *     }
 *     ~MySceneDelegateRegistration()
 *     {
 *         dmExtension::UnregisteriOSUISceneDelegate(m_Delegate);
 *         [m_Delegate release];
 *     }
 * };
 * MySceneDelegateRegistration g_MySceneDelegateRegistration;
 * ```
 */
void ExtensionRegisteriOSUISceneDelegate(void* delegate);

/*# Unregister a scene delegate
 *
 * Deregister a previously registered iOS scene observer on the main thread.
 * This function is only available on iOS. [icon:ios]
 * @name ExtensionUnregisteriOSUISceneDelegate
 * @param delegate [type:void*] An id<UISceneDelegate>.
 */
void ExtensionUnregisteriOSUISceneDelegate(void* delegate);

// internal
#define DM_EXTENSION_PASTE_SYMREG(x, y) x ## y
// internal
#define DM_EXTENSION_PASTE_SYMREG2(x, y) DM_EXTENSION_PASTE_SYMREG(x, y)

// internal
#if defined(__cplusplus)
#define DM_EXTENSION_EXTERN_C extern "C"
#else
#define DM_EXTENSION_EXTERN_C extern
#endif

// internal
#define DM_REGISTER_EXTENSION(symbol, desc, desc_size, name, app_init, app_final, init, update, on_event, final) \
    DM_EXTENSION_EXTERN_C void symbol(void) \
    { \
        ExtensionRegister((void*)&desc, desc_size, name, (FExtensionAppInitialize)app_init, (FExtensionAppFinalize)app_final, (FExtensionInitialize)init, (FExtensionFinalize)final, (FExtensionUpdate)update, (FExtensionOnEvent)on_event); \
    }

/*# declare an extension
 * Declare an extension using its identifier and register/unregister
 * callbacks. The identifier is also its exported registration symbol and name.
 * Register configures lifecycle callbacks on the opaque extension handle, before
 * AppInitialize. Unregister runs after AppFinalize. Both repeat on engine reboot
 * unless AppFinalize returns EXTENSION_RESULT_KEEP_REGISTERED.
 *
 * The legacy eight-argument form remains supported and emits a compiler
 * deprecation warning: DM_DECLARE_EXTENSION(symbol, name, app_init, app_final,
 * init, update, on_event, final). It keeps its callbacks and ABI. Do not add new
 * callbacks to that form; use setters through the three-argument form.
 *
 * @macro
 * @name DM_DECLARE_EXTENSION
 * @param name [type:symbol] extension identifier, without quotes
 * @param register_fn [type:FExtensionRegister] register callback
 * @param unregister_fn [type:FExtensionUnregister] unregister callback, or null
 * @examples
 * ```c
 * static ExtensionResult RegisterMyExtension(HExtension extension)
 * {
 *     ExtensionSetUpdateFn(extension, UpdateMyExtension);
 *     return EXTENSION_RESULT_OK;
 * }
 * DM_DECLARE_EXTENSION(MyExtension, RegisterMyExtension, 0);
 * ```
 */
#define DM_DECLARE_EXTENSION_8(symbol, name, app_init, app_final, init, update, on_event, final) \
    uint8_t DM_ALIGNED(16) DM_EXTENSION_PASTE_SYMREG2(symbol, __LINE__)[DM_EXTENSION_DESC_BUFFER_SIZE]; \
    DM_REGISTER_EXTENSION(symbol, DM_EXTENSION_PASTE_SYMREG2(symbol, __LINE__), sizeof(DM_EXTENSION_PASTE_SYMREG2(symbol, __LINE__)), name, app_init, app_final, init, update, on_event, final)

// internal
#define DM_DECLARE_EXTENSION_3(name, register_fn, unregister_fn) \
    uint8_t DM_ALIGNED(16) DM_EXTENSION_PASTE_SYMREG2(name, __LINE__)[DM_EXTENSION_DESC_BUFFER_SIZE]; \
    DM_EXTENSION_EXTERN_C void name(void) \
    { \
        ExtensionRegisterDesc(DM_EXTENSION_PASTE_SYMREG2(name, __LINE__), sizeof(DM_EXTENSION_PASTE_SYMREG2(name, __LINE__)), #name, register_fn, unregister_fn); \
    }

// internal
#define DM_EXTENSION_INVALID_ARITY(...) \
    typedef char DM_DECLARE_EXTENSION_REQUIRES_3_OR_8_ARGUMENTS[-1]
// internal
#define DM_EXTENSION_SELECT_DECLARE(_1, _2, _3, _4, _5, _6, _7, _8, selected, ...) selected
// internal
#define DM_EXTENSION_EXPAND(x) x

#define DM_DECLARE_EXTENSION(...) \
    DM_EXTENSION_EXPAND(DM_EXTENSION_SELECT_DECLARE(__VA_ARGS__, \
                                                    DM_DECLARE_EXTENSION_8, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_DECLARE_EXTENSION_3, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_EXTENSION_INVALID_ARITY, \
                                                    DM_EXTENSION_INVALID_ARITY)(__VA_ARGS__))

/*# Set if the platform is iPhoneOS [icon:ios]
 *
 * Set if the platform is iPhoneOS [icon:ios]
 *
 * @macro
 * @name DM_PLATFORM_IOS
 *
 */

/*# Set if the platform is Android [icon:android]
 *
 * Set if the platform is Android [icon:android]
 *
 * @macro
 * @name DM_PLATFORM_ANDROID
 *
 */

/*# Set if the platform is Html5 [icon:html5]
 *
 * Set if the platform is Html5 [icon:html5]
 *
 * @macro
 * @name DM_PLATFORM_HTML5
 *
 */

/*# Set if the platform is OSX [icon:macos]
 *
 * Set if the platform is OSX [icon:macos]
 *
 * @macro
 * @name DM_PLATFORM_OSX
 *
 */

/*# Set if the platform is Linux [icon:linux]
 *
 * Set if the platform is Linux [icon:linux]
 *
 * @macro
 * @name DM_PLATFORM_LINUX
 *
 */

/*# Set if the platform is Windows [icon:windows] (on both x86 and x86_64)
 *
 * Set if the platform is Windows [icon:windows] (on both x86 and x86_64)
 *
 * @macro
 * @name DM_PLATFORM_WINDOWS
 *
 */

#if defined(__cplusplus)
} // extern "C"

#include "extension.hpp"

#endif
#endif // #ifndef DMSDK_EXTENSION_H
