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

#include <string.h>
#include <dlib/log.h>
#include "../gamesys.h"
#include <script/script.h>
#include <hid/hid.h>
#include <platform/window.hpp>

#include "script_window.h"

namespace dmGameSystem
{
    /*# Window API documentation
     *
     * Functions and constants to access the window, window event listeners
     * and screen dimming.
     *
     * @document
     * @name Window
     * @namespace window
     * @language Lua
     */

    /*# Screen-dimming modes
     * @enum
     * @name window.DIMMING
     * @member window.DIMMING_OFF dimming mode off Dimming mode is used to control whether or not a mobile device should dim the screen after a period without user interaction.
     * @member window.DIMMING_ON dimming mode on Dimming mode is used to control whether or not a mobile device should dim the screen after a period without user interaction.
     * @member window.DIMMING_UNKNOWN dimming mode unknown Dimming mode is used to control whether or not a mobile device should dim the screen after a period without user interaction. This mode indicates that the dim mode can't be determined, or that the platform doesn't support dimming.
     */

    /*# Window events
     * @enum
     * @name window.WINDOW_EVENT
     * @member window.WINDOW_EVENT_DEICONIFIED deiconified window event [icon:osx] [icon:windows] [icon:linux] This event is sent to a window event listener when the game window or app screen is restored after being iconified.
     * @member window.WINDOW_EVENT_FOCUS_GAINED focus gained window event This event is sent to a window event listener when the game window or app screen has gained focus. This event is also sent at game startup and the engine gives focus to the game.
     * @member window.WINDOW_EVENT_FOCUS_LOST focus lost window event This event is sent to a window event listener when the game window or app screen has lost focus.
     * @member window.WINDOW_EVENT_ICONIFIED iconify window event [icon:osx] [icon:windows] [icon:linux] This event is sent to a window event listener when the game window or app screen is iconified (reduced to an application icon in a toolbar, application tray or similar).
     * @member window.WINDOW_EVENT_RESIZED resized window event This event is sent to a window event listener when the game window or app screen is resized. On iOS, it is also sent after orientation transitions and safe-area inset changes, even when the size is unchanged. After [ref:window.get_reserved_areas] has been queried, changes to reserved areas also trigger this event on supported platforms. The current size is passed along in the data field to the event listener.
     */

    /*# Window event data
     *
     * Width and height are present for [ref:window.WINDOW_EVENT_RESIZED] and
     * absent for other window events.
     *
     * @struct
     * @name window.event_data
     * @member width? [type:integer] Window width after a resize.
     * @member height? [type:integer] Window height after a resize.
     */

    /*# Window safe-area data
     * @struct
     * @name window.safe_area
     * @member x [type:integer] Safe-area x-coordinate.
     * @member y [type:integer] Safe-area y-coordinate.
     * @member width [type:integer] Safe-area width.
     * @member height [type:integer] Safe-area height.
     * @member inset_left [type:integer] Inset from the left window edge.
     * @member inset_top [type:integer] Inset from the top window edge.
     * @member inset_right [type:integer] Inset from the right window edge.
     * @member inset_bottom [type:integer] Inset from the bottom window edge.
     */

    /*# Window reserved-area data
     * @struct
     * @name window.reserved_area
     * @member x [type:integer] Left edge in window pixels.
     * @member y [type:integer] Bottom edge in window pixels.
     * @member width [type:integer] Rectangle width in window pixels.
     * @member height [type:integer] Rectangle height in window pixels.
     */

enum WindowEvent
{
    WINDOW_EVENT_FOCUS_LOST = 0,
    WINDOW_EVENT_FOCUS_GAINED = 1,
    WINDOW_EVENT_RESIZED = 2,
    WINDOW_EVENT_ICONFIED = 3,
    WINDOW_EVENT_ICONIFIED = 3,
    WINDOW_EVENT_DEICONIFIED = 4,
};


struct WindowInfo
{
    dmHID::HContext m_HidContext;
    HWindow m_Window;
    dmScript::LuaCallbackInfo* m_Callback;
    int m_Width;
    int m_Height;
};

struct CallbackInfo
{
    WindowInfo*     m_Info;
    WindowEvent     m_Event;
    int             m_Size[2]; // valid if type == WINDOW_EVENT_RESIZED

    CallbackInfo() { memset(this, 0, sizeof(*this)); }
};

WindowInfo g_Window = {};

static void PushNumberOrNil(lua_State* L, const char* name, bool expression, lua_Number number)
{
    lua_pushstring(L, name);
    if( expression ) {
        lua_pushnumber(L, number);
    } else {
        lua_pushnil(L);
    }
    lua_rawset(L, -3);
}

static void RunCallback(CallbackInfo* cbinfo)
{
    if (!cbinfo->m_Info->m_Callback) // no callback set
        return;

    dmScript::LuaCallbackInfo* callback = cbinfo->m_Info->m_Callback;
    lua_State* L = dmScript::GetCallbackLuaContext(callback);
    DM_LUA_STACK_CHECK(L, 0);

    if (!dmScript::SetupCallback(callback))
    {
        return;
    }

    lua_pushnumber(L, (lua_Number)cbinfo->m_Event);

    lua_newtable(L);

    PushNumberOrNil(L, "width", cbinfo->m_Event == WINDOW_EVENT_RESIZED, cbinfo->m_Size[0]);
    PushNumberOrNil(L, "height", cbinfo->m_Event == WINDOW_EVENT_RESIZED, cbinfo->m_Size[1]);

    dmScript::PCall(L, 3, 0); // self + # user arguments

    dmScript::TeardownCallback(callback);
}

/*# sets a window event listener
 * Sets a window event listener. Only one window event listener can be set at a time.
 *
 * @name window.set_listener
 *
 * @param callback [type:fun(self:script_instance, event:window.WINDOW_EVENT, data:window.event_data)|nil] A callback which receives info about window events. Pass an empty function or `nil` if you no longer wish to receive callbacks.
 *
 * @examples
 *
 * ```lua
 * function window_callback(self, event, data)
 *     if event == window.WINDOW_EVENT_FOCUS_LOST then
 *         print("window.WINDOW_EVENT_FOCUS_LOST")
 *     elseif event == window.WINDOW_EVENT_FOCUS_GAINED then
 *         print("window.WINDOW_EVENT_FOCUS_GAINED")
 *     elseif event == window.WINDOW_EVENT_ICONIFIED then
 *         print("window.WINDOW_EVENT_ICONIFIED")
 *     elseif event == window.WINDOW_EVENT_DEICONIFIED then
 *         print("window.WINDOW_EVENT_DEICONIFIED")
 *     elseif event == window.WINDOW_EVENT_RESIZED then
 *         print("Window resized: ", data.width, data.height)
 *     end
 * end
 *
 * function init(self)
 *     window.set_listener(window_callback)
 * end
 * ```
 */
static int SetListener(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    WindowInfo* window_info = &g_Window;

    int type = lua_type(L, 1);
    if (type == LUA_TNIL || type == LUA_TFUNCTION)
    {
        if (window_info->m_Callback != 0x0)
        {
            dmScript::DestroyCallback(window_info->m_Callback);
            window_info->m_Callback = 0;
        }
    }
    else
    {
        return DM_LUA_ERROR("argument 1 to window.set_listener() must be either nil or function");
    }

    if (type == LUA_TFUNCTION)
    {
        window_info->m_Callback = dmScript::CreateCallback(L, 1);
        if (!dmScript::IsCallbackValid(window_info->m_Callback))
            return luaL_error(L, "Failed to create callback");
    }

    return 0;
}

/*# set the locking state for current mouse cursor
 *
 * Set the locking state for current mouse cursor on a PC platform.
 *
 * This function locks or unlocks the mouse cursor to the center point of the window. While the cursor is locked,
 * mouse position updates will still be sent to the scripts as usual.
 *
 * @name window.set_mouse_lock
 * @param flag [type:boolean] The lock state for the mouse cursor
 */
static int SetMouseLock(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    bool flag = dmScript::CheckBoolean(L, 1);

    // Hiding the cursor is the same thing as locking it currently
    if (flag)
    {
        dmHID::HideMouseCursor(g_Window.m_HidContext);
    }
    else
    {
        dmHID::ShowMouseCursor(g_Window.m_HidContext);
    }

    return 0;
}

/*# set the mode for screen dimming
 *
 * [icon:ios] [icon:android] Sets the dimming mode on a mobile device.
 *
 * The dimming mode specifies whether or not a mobile device should dim the screen after a period without user interaction. The dimming mode will only affect the mobile device while the game is in focus on the device, but not when the game is running in the background.
 *
 * This function has no effect on platforms that does not support dimming.
 *
 * @name window.set_dim_mode
 * @param mode [type:window.DIMMING] The mode for screen dimming
 */

static int SetDimMode(lua_State* L)
{
    int top = lua_gettop(L);

    DimMode mode = (DimMode) luaL_checkint(L, 1);
    if (mode == DIMMING_ON)
    {
        dmGameSystem::PlatformSetDimMode(DIMMING_ON);
    }
    else if (mode == DIMMING_OFF)
    {
        dmGameSystem::PlatformSetDimMode(DIMMING_OFF);
    }
    else
    {
        assert(top == lua_gettop(L));
        return luaL_error(L, "The dim mode specified is not supported.");
    }

    assert(top == lua_gettop(L));
    return 0;
}

/*# get the mode for screen dimming
 *
 * [icon:ios] [icon:android] Returns the current dimming mode set on a mobile device.
 *
 * The dimming mode specifies whether or not a mobile device should dim the screen after a period without user interaction.
 *
 * On platforms that does not support dimming, `window.DIMMING_UNKNOWN` is always returned.
 *
 * @name window.get_dim_mode
 * @return mode [type:window.DIMMING] The mode for screen dimming
 */
static int GetDimMode(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    DimMode mode = dmGameSystem::PlatformGetDimMode();
    lua_pushnumber(L, (lua_Number) mode);

    return 1;
}

/*# get the window size
 *
 * This returns the current window size (width and height).
 *
 * @name window.get_size
 * @return width [type:integer] The window width
 * @return height [type:integer] The window height
 */
static int GetSize(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 2);

    // The drawable can already have resized while its event is still queued.
    HWindow window = g_Window.m_Window;
    lua_pushnumber(L, window ? dmPlatform::GetWindowWidth(window) : g_Window.m_Width);
    lua_pushnumber(L, window ? dmPlatform::GetWindowHeight(window) : g_Window.m_Height);

    return 2;
}

/*# get the safe area
 *
 * This returns the safe area rectangle (x, y, width, height) and the inset
 * values relative to the window edges. On platforms without a safe area,
 * this returns the full window size and zero insets.
 *
 * @name window.get_safe_area
 * @return safe_area [type:window.safe_area] safe area data
 */
static int GetSafeArea(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    WindowSafeArea safe_area;
    if (!dmPlatform::GetSafeArea(g_Window.m_Window, &safe_area))
    {
        safe_area.m_X = 0;
        safe_area.m_Y = 0;
        safe_area.m_Width = g_Window.m_Width;
        safe_area.m_Height = g_Window.m_Height;
        safe_area.m_InsetLeft = 0;
        safe_area.m_InsetTop = 0;
        safe_area.m_InsetRight = 0;
        safe_area.m_InsetBottom = 0;
    }

    lua_newtable(L);

    lua_pushstring(L, "x");
    lua_pushnumber(L, safe_area.m_X);
    lua_rawset(L, -3);

    lua_pushstring(L, "y");
    lua_pushnumber(L, safe_area.m_Y);
    lua_rawset(L, -3);

    lua_pushstring(L, "width");
    lua_pushnumber(L, safe_area.m_Width);
    lua_rawset(L, -3);

    lua_pushstring(L, "height");
    lua_pushnumber(L, safe_area.m_Height);
    lua_rawset(L, -3);

    lua_pushstring(L, "inset_left");
    lua_pushnumber(L, safe_area.m_InsetLeft);
    lua_rawset(L, -3);

    lua_pushstring(L, "inset_top");
    lua_pushnumber(L, safe_area.m_InsetTop);
    lua_rawset(L, -3);

    lua_pushstring(L, "inset_right");
    lua_pushnumber(L, safe_area.m_InsetRight);
    lua_rawset(L, -3);

    lua_pushstring(L, "inset_bottom");
    lua_pushnumber(L, safe_area.m_InsetBottom);
    lua_rawset(L, -3);

    return 1;
}

/*# get reserved areas
 *
 * Returns an array of active occlusion rectangles intersecting the game window,
 * such as camera cutouts and the Dynamic Island. Each rectangle is clipped to
 * the window and uses a bottom-left origin and pixel units matching
 * [ref:window.get_size]. These coordinates are independent of GUI adjustment
 * and the project's logical resolution.
 *
 * Supported on iOS 27.1+ and Android 9 (API level 28)+. On iOS, rectangles
 * include the interaction margins supplied by UIKit. On Android, rectangles
 * describe display cutouts. Folds, system bars, keyboards, and gesture areas
 * are not reported by this API.
 *
 * Unsupported platforms and windows with no reported occlusions return an
 * empty table. An empty result does not guarantee that the whole window is
 * safe; use [ref:window.get_safe_area] when a safe layout rectangle is needed.
 *
 * Query once during initialization and again following
 * [ref:window.WINDOW_EVENT_RESIZED]. On supported platforms this event also
 * refreshes reserved areas when their geometry changes without a size change.
 * The returned table is a snapshot and is not modified by subsequent events.
 *
 * @name window.get_reserved_areas
 * @return areas [type:window.reserved_area[]] array of [ref:window.reserved_area] rectangles
 * @examples
 *
 * ```lua
 * local function update_reserved_areas(self)
 *     self.reserved_areas = window.get_reserved_areas()
 * end
 *
 * function init(self)
 *     update_reserved_areas(self)
 *     window.set_listener(function(self, event, data)
 *         if event == window.WINDOW_EVENT_RESIZED then
 *             update_reserved_areas(self)
 *         end
 *     end)
 * end
 * ```
 */
static int GetReservedAreas(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    const WindowReservedArea* areas;
    uint32_t count = dmPlatform::GetReservedAreas(g_Window.m_Window, &areas);
    lua_createtable(L, count, 0);
    for (uint32_t i = 0; i < count; ++i)
    {
        lua_createtable(L, 0, 4);
        lua_pushnumber(L, areas[i].m_X);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, areas[i].m_Y);
        lua_setfield(L, -2, "y");
        lua_pushnumber(L, areas[i].m_Width);
        lua_setfield(L, -2, "width");
        lua_pushnumber(L, areas[i].m_Height);
        lua_setfield(L, -2, "height");
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

/*# get the cursor lock state
 *
 * This returns the current lock state of the mouse cursor
 *
 * @name window.get_mouse_lock
 * @return state [type:boolean] The lock state
 */
static int GetMouseLock(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    bool cursor_visible = dmHID::GetCursorVisible(g_Window.m_HidContext);
    // If cursor is visible, it is not locked
    lua_pushboolean(L, !cursor_visible);

    return 1;
}

/*# get the display scale
 *
 * This returns the content scale of the current display.
 * On HTML5, the scale respects `display.high_dpi`, `html5.min_pixel_ratio`
 * and `html5.max_pixel_ratio`. When High DPI is disabled, the scale is 1.
 *
 * @name window.get_display_scale
 * @return scale [type:number] The display scale
 */
static int GetDisplayScale(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    float scale = dmPlatform::GetDisplayScaleFactor(g_Window.m_Window);
    lua_pushnumber(L, scale);

    return 1;
}

/*# get the display density
 *
 * Returns a platform specific estimate of the display density, in dots per inch. Returns 96 on
 * platforms that do not support it. This is not the same value as `window.get_display_scale()`,
 * which reports the ratio between framebuffer pixels and logical pixels and is therefore 1 on most
 * mobile devices.
 *
 * The value is a logical density used for pixel scaling rather than a measurement of the display:
 * the density bucket on Android, which a user or an OEM can override and which `densityDpi` reports,
 * the native scale of the screen expressed as dpi on iOS, the device pixel ratio expressed as dpi on
 * HTML5 and the monitor size on desktop platforms.
 *
 * Use it together with `window.get_display_density_scale()` to scale sizes against a reference
 * density rather than to measure the display.
 *
 * @name window.get_display_density
 * @return density [type:number] platform specific display density estimate in dots per inch
 */
static int GetDisplayDensity(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    float density = dmPlatform::GetDisplayDensity(g_Window.m_Window);
    lua_pushnumber(L, density);

    return 1;
}

/*# get the display density relative to a reference density
 *
 * Returns the display density divided by a reference density, which is the multiplier UI code
 * multiplies its sizes with. A common reference is 160 dots per inch, the Android mdpi baseline that
 * density values are normally expressed against; a project tuned against another baseline passes
 * that one instead.
 *
 * @name window.get_display_density_scale
 * @param reference_dpi [type:number] reference density in dots per inch
 * @return scale [type:number] display density divided by the reference density
 */
static int GetDisplayDensityScale(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    float reference_dpi = (float) luaL_checknumber(L, 1);
    if (reference_dpi <= 0.0f)
    {
        return DM_LUA_ERROR("reference_dpi must be greater than 0");
    }

    float density = dmPlatform::GetDisplayDensity(g_Window.m_Window);
    lua_pushnumber(L, density / reference_dpi);

    return 1;
}

/*# On-screen keyboard types
 * @enum
 * @name window.KEYBOARD_TYPE
 * @member window.KEYBOARD_TYPE_DEFAULT default keyboard
 * @member window.KEYBOARD_TYPE_NUMBER_PAD numeric keypad
 * @member window.KEYBOARD_TYPE_EMAIL email address keyboard
 * @member window.KEYBOARD_TYPE_PASSWORD keyboard suitable for passwords
 */

/*# shows the on-screen keyboard
 *
 * [icon:android] [icon:ios] [icon:html5] Shows the on-screen keyboard and focuses it, so that typed
 * characters are delivered through the `text` trigger of the `.input_binding` file. This is the same
 * keyboard `gui.show_keyboard()` operates, available to scripts that do not own a gui scene: the gui
 * functions require a gui scene instance to reach the input context.
 *
 * The keyboard type selects the layout the platform presents. On HTML5 the browser derives the layout
 * from the `inputmode` of the canvas, so a password field shows the plain text layout, and `autoclose`
 * has no effect because the browser decides when the keyboard closes. On platforms without an
 * on-screen keyboard this function has no effect.
 *
 * @name window.show_soft_keyboard
 * @param [type] [type:window.KEYBOARD_TYPE] keyboard layout to show (default: window.KEYBOARD_TYPE_DEFAULT)
 * @param [autoclose] [type:boolean] close the keyboard when the user taps outside of it (default: true)
 */
static int ShowSoftKeyboard(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    dmHID::KeyboardType type = dmHID::KEYBOARD_TYPE_DEFAULT;
    bool autoclose = true;

    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1))
    {
        type = (dmHID::KeyboardType) luaL_checkinteger(L, 1);
    }
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2))
    {
        autoclose = dmScript::CheckBoolean(L, 2);
    }

    dmHID::ShowKeyboard(g_Window.m_HidContext, type, autoclose);

    return 0;
}

/*# hides the on-screen keyboard
 *
 * [icon:android] [icon:ios] [icon:html5] Hides the on-screen keyboard if it is currently shown.
 * On platforms without an on-screen keyboard this function has no effect.
 *
 * @name window.hide_soft_keyboard
 */
static int HideSoftKeyboard(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    dmHID::HideKeyboard(g_Window.m_HidContext);

    return 0;
}

/*# sets how text input is reported on Android
 *
 * [icon:android] Selects how the on-screen keyboard reports text on Android, overriding the
 * `android.input_method` project setting for the rest of the session. The hidden input field is
 * required by input methods that report edits through `InputConnection` instead of key events, for
 * instance backspace through `deleteSurroundingText`. On the other platforms the setting has no
 * effect.
 *
 * @name window.set_android_input_method
 * @param use_hidden_input_field [type:boolean] true to use the hidden input field, false to use key events
 */
static int SetAndroidInputMethod(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    dmPlatform::SetAndroidInputMethod(dmScript::CheckBoolean(L, 1));

    return 0;
}

/*# set the title of the window
 *
 * Sets the window title. Works on desktop platforms.
 *
 * @name window.set_title
 * @param title [type:string] The title, encoded as UTF-8
 */
static int SetTitle(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    const char* title = luaL_checkstring(L, 1);
    dmPlatform::SetWindowTitle(g_Window.m_Window, title);

    return 0;
}

/*# set the size of the window
 *
 * Sets the window size. Works on desktop platforms only.
 *
 * @name window.set_size
 * @param width [type:integer] Width of window
 * @param height [type:integer] Height of window
 */
static int SetSize(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    int width = luaL_checkinteger(L, 1);
    int height = luaL_checkinteger(L, 2);
    dmPlatform::SetWindowSize(g_Window.m_Window, width, height);

    return 0;
}


/*# set the position of the window
 *
 * Sets the window position.
 *
 * @name window.set_position
 * @param x [type:integer] Horizontal position of window
 * @param y [type:integer] Vertical position of window
 */
static int SetPosition(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    int x = luaL_checkinteger(L, 1);
    int y = luaL_checkinteger(L, 2);
    dmPlatform::SetWindowPosition(g_Window.m_Window, x, y);

    return 0;
}

static const luaL_reg Module_methods[] =
{
    {"set_listener",      SetListener},
    {"set_dim_mode",      SetDimMode},
    {"set_mouse_lock",    SetMouseLock},
    {"set_title",         SetTitle},
    {"get_dim_mode",      GetDimMode},
    {"get_size",          GetSize},
    {"get_safe_area",     GetSafeArea},
    {"get_reserved_areas", GetReservedAreas},
    {"set_size",          SetSize},
    {"set_position",      SetPosition},
    {"get_display_scale", GetDisplayScale},
    {"get_display_density", GetDisplayDensity},
    {"get_display_density_scale", GetDisplayDensityScale},
    {"get_mouse_lock",    GetMouseLock},
    {"show_soft_keyboard", ShowSoftKeyboard},
    {"hide_soft_keyboard", HideSoftKeyboard},
    {"set_android_input_method", SetAndroidInputMethod},
    {0, 0}
};









static void LuaInit(lua_State* L)
{
    int top = lua_gettop(L);
    luaL_register(L, "window", Module_methods);

#define SETCONSTANT(name) \
        lua_pushnumber(L, (lua_Number) name); \
        lua_setfield(L, -2, #name);\

    SETCONSTANT(WINDOW_EVENT_FOCUS_LOST)
    SETCONSTANT(WINDOW_EVENT_FOCUS_GAINED)
    SETCONSTANT(WINDOW_EVENT_RESIZED)
    SETCONSTANT(WINDOW_EVENT_ICONFIED)      // https://github.com/defold/defold/issues/12910
    SETCONSTANT(WINDOW_EVENT_ICONIFIED)
    SETCONSTANT(WINDOW_EVENT_DEICONIFIED)

    SETCONSTANT(DIMMING_UNKNOWN)
    SETCONSTANT(DIMMING_ON)
    SETCONSTANT(DIMMING_OFF)

#undef SETCONSTANT

#define SET_KEYBOARD_TYPE(name) \
        lua_pushnumber(L, (lua_Number) dmHID::KEYBOARD_TYPE_##name); \
        lua_setfield(L, -2, "KEYBOARD_TYPE_"#name);

    SET_KEYBOARD_TYPE(DEFAULT)
    SET_KEYBOARD_TYPE(NUMBER_PAD)
    SET_KEYBOARD_TYPE(EMAIL)
    SET_KEYBOARD_TYPE(PASSWORD)

#undef SET_KEYBOARD_TYPE

    lua_pop(L, 1);
    assert(top == lua_gettop(L));
}

void ScriptWindowRegister(const ScriptLibContext& context)
{
    LuaInit(context.m_LuaState);
    g_Window.m_HidContext = context.m_HidContext;
    g_Window.m_Window = context.m_Window;
}

void ScriptWindowFinalize(const ScriptLibContext& context)
{
    if (g_Window.m_Callback)
        dmScript::DestroyCallback(g_Window.m_Callback);
    g_Window.m_Callback = 0;
    g_Window.m_HidContext = 0;
    g_Window.m_Window = 0;
}

void ScriptWindowOnWindowFocus(bool focus)
{
    CallbackInfo cbinfo;
    cbinfo.m_Info = &g_Window;
    cbinfo.m_Event = focus ? WINDOW_EVENT_FOCUS_GAINED : WINDOW_EVENT_FOCUS_LOST;
    RunCallback(&cbinfo);
}

void ScriptWindowOnWindowIconify(bool iconify)
{
    CallbackInfo cbinfo;
    cbinfo.m_Info = &g_Window;
    cbinfo.m_Event = iconify ? WINDOW_EVENT_ICONIFIED : WINDOW_EVENT_DEICONIFIED;
    RunCallback(&cbinfo);
}

void ScriptWindowOnWindowCreated(int width, int height)
{
    g_Window.m_Width = width;
    g_Window.m_Height = height;
}

void ScriptWindowOnWindowResized(int width, int height)
{
    g_Window.m_Width = width;
    g_Window.m_Height = height;

    CallbackInfo cbinfo;
    cbinfo.m_Info = &g_Window;
    cbinfo.m_Event = WINDOW_EVENT_RESIZED;
    cbinfo.m_Size[0] = width;
    cbinfo.m_Size[1] = height;
    RunCallback(&cbinfo);
}


} // namespace
