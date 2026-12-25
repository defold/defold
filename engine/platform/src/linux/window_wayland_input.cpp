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

#include "window_wayland.h"
#include "../window_desktop.h"

#include <dlib/time.h>
#include <linux/input-event-codes.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <dlib/math.h>

namespace dmPlatform
{
    static void ReleaseKeymap(LinuxWayland* wl)
    {
        if (wl->m_KeyState)
        {
            g_WaylandClient.xkb_state_unref_(wl->m_KeyState);
        }

        if (wl->m_Keymap)
        {
            g_WaylandClient.xkb_keymap_unref_(wl->m_Keymap);
        }

        wl->m_KeyState = 0;
        wl->m_Keymap = 0;
        WaylandResetKeyboard(wl);
    }

    static void Keymap(void* data, wl_keyboard*, uint32_t format, int fd, uint32_t size)
    {
        LinuxWayland* wl = ((HWindow)data)->m_Wayland;
        ReleaseKeymap(wl);
        if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size && wl->m_Xkb)
        {
            char* map = (char*)mmap(0, size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (map != MAP_FAILED)
            {
                if (map[size - 1] == 0)
                {
                    wl->m_Keymap = g_WaylandClient.xkb_keymap_new_from_string_(wl->m_Xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
                }

                munmap(map, size);
                if (wl->m_Keymap)
                {
                    wl->m_KeyState = g_WaylandClient.xkb_state_new_(wl->m_Keymap);
                }
            }
        }

        close(fd);
    }

    static void PhysicalKey(HWindow w, uint32_t key, bool down)
    {
        // The ISO key beside left Shift has historically used the second non-US key code on Wayland.
        int code = key == KEY_102ND ? PLATFORM_KEY_NON_US_2 : LinuxKeyCode(key);
        if (code >= 0 && code < (int)sizeof(w->m_Keys))
        {
            w->m_Keys[code] = down;
        }
    }

    static void KeyEnter(void* data, wl_keyboard*, uint32_t serial, wl_surface* surface, wl_array* keys)
    {
        HWindow w = (HWindow)data;
        if (!surface || surface != w->m_Surface || w->m_DeletePending)
        {
            return;
        }

        // The focus callback can claim the clipboard before the first key or button press.
        w->m_Wayland->m_InputSerial = serial;
        const uint32_t* key = (uint32_t*)keys->data;
        for (size_t i = 0; i < keys->size / sizeof(*key); ++i)
        {
            PhysicalKey(w, key[i], true);
        }

        // The shared seat queue can dispatch input to a window other than the one being polled.
        ++w->m_DispatchDepth;
        LinuxFocus(w, true);
        LinuxEndWindowDispatch(w);
    }

    void WaylandResetKeyboard(LinuxWayland* wl)
    {
        wl->m_NextRepeat = 0;
        if (wl->m_Compose)
        {
            g_WaylandClient.xkb_compose_state_reset_(wl->m_Compose);
        }
    }

    static void KeyLeave(void* data, wl_keyboard*, uint32_t, wl_surface* surface)
    {
        HWindow w = (HWindow)data;
        if (surface && surface == w->m_Surface && !w->m_DeletePending)
        {
            WaylandResetKeyboard(w->m_Wayland);
            ++w->m_DispatchDepth;
            LinuxFocus(w, false);
            LinuxEndWindowDispatch(w);
        }
    }

    static void KeyText(HWindow w, uint32_t key)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (!wl->m_KeyState)
        {
            return;
        }

        char text[128];
        int length = 0;
        if (wl->m_Compose)
        {
            xkb_keysym_t sym = g_WaylandClient.xkb_state_key_get_one_sym_(wl->m_KeyState, key + 8);
            g_WaylandClient.xkb_compose_state_feed_(wl->m_Compose, sym);
            switch (g_WaylandClient.xkb_compose_state_get_status_(wl->m_Compose))
            {
                case XKB_COMPOSE_COMPOSING:
                {
                    return;
                }
                case XKB_COMPOSE_CANCELLED:
                {
                    g_WaylandClient.xkb_compose_state_reset_(wl->m_Compose);
                    return;
                }
                case XKB_COMPOSE_COMPOSED:
                {
                    length = g_WaylandClient.xkb_compose_state_get_utf8_(wl->m_Compose, text, sizeof(text));
                    g_WaylandClient.xkb_compose_state_reset_(wl->m_Compose);
                    break;
                }
                default:
                {
                    break;
                }
            }
        }

        // A shortcut consumes pending compose keys even though it emits no text.
        if (g_WaylandClient.xkb_state_mod_name_is_active_(wl->m_KeyState, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 ||
            g_WaylandClient.xkb_state_mod_name_is_active_(wl->m_KeyState, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0)
        {
            return;
        }

        if (!length)
        {
            length = g_WaylandClient.xkb_state_key_get_utf8_(wl->m_KeyState, key + 8, text, sizeof(text));
        }

        if (length > 0 && length < (int)sizeof(text))
        {
            ++w->m_DispatchDepth;
            LinuxText(w, text, length);
            LinuxEndWindowDispatch(w);
        }
    }

    static void Key(void* data, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key, uint32_t state)
    {
        HWindow w = (HWindow)data;
        // Key events carry no surface. Queued presses belong to the old focus until the replacement gets an enter.
        if (!w->m_Focused || !w->m_Surface || w->m_DeletePending)
        {
            return;
        }

        LinuxWayland* wl = w->m_Wayland;
        wl->m_InputSerial = serial;
        bool down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
        PhysicalKey(w, key, down);
        if (down)
        {
            if (wl->m_RepeatRate > 0 && wl->m_Keymap && g_WaylandClient.xkb_keymap_key_repeats_(wl->m_Keymap, key + 8))
            {
                wl->m_RepeatKey = key;
                wl->m_NextRepeat = dmTime::GetMonotonicTime() + 1000ULL * wl->m_RepeatDelay;
            }

            // Closing the window from the character callback cancels the repeat set up for this press.
            KeyText(w, key);
        }
        else if (key == wl->m_RepeatKey)
        {
            wl->m_NextRepeat = 0;
        }
    }

    void WaylandRepeat(HWindow w, uint64_t now)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_RepeatRate <= 0)
        {
            return;
        }

        uint64_t interval = dmMath::Max(1, 1000000 / wl->m_RepeatRate);
        while (wl->m_NextRepeat && wl->m_NextRepeat <= now)
        {
            wl->m_NextRepeat += interval;
            KeyText(w, wl->m_RepeatKey);
        }
    }

    static void Modifiers(void* data, wl_keyboard*, uint32_t, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
    {
        xkb_state* state = ((HWindow)data)->m_Wayland->m_KeyState;
        if (state)
        {
            g_WaylandClient.xkb_state_update_mask_(state, depressed, latched, locked, 0, 0, group);
        }
    }

    static void RepeatInfo(void* data, wl_keyboard*, int32_t rate, int32_t delay)
    {
        LinuxWayland* wl = ((HWindow)data)->m_Wayland;
        wl->m_RepeatRate = rate;
        wl->m_RepeatDelay = dmMath::Max(delay, 0);
        if (rate <= 0)
        {
            wl->m_NextRepeat = 0;
        }
    }

    const wl_keyboard_listener g_WaylandKeyboardListener = { Keymap, KeyEnter, KeyLeave, Key, Modifiers, RepeatInfo };

    static void Relative(void* data, zwp_relative_pointer_v1*, uint32_t, uint32_t, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t, wl_fixed_t)
    {
        HWindow w = (HWindow)data;
        if (w->m_Wayland->m_PointerLocked)
        {
            w->m_MouseX += wl_fixed_to_double(dx);
            w->m_MouseY += wl_fixed_to_double(dy);
        }
    }

    const zwp_relative_pointer_v1_listener g_WaylandRelativePointerListener = { Relative };
    static void Locked(void* data, zwp_locked_pointer_v1*)
    {
        HWindow w = (HWindow)data;
        w->m_Wayland->m_UnlockedX = w->m_MouseX;
        w->m_Wayland->m_UnlockedY = w->m_MouseY;
        w->m_Wayland->m_PointerLocked = true;
    }

    static void RestorePointerPosition(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_PointerLocked)
        {
            w->m_MouseX = wl->m_UnlockedX;
            w->m_MouseY = wl->m_UnlockedY;
            wl->m_PointerLocked = false;
        }
    }

    static void Unlocked(void* data, zwp_locked_pointer_v1*)
    {
        RestorePointerPosition((HWindow)data);
    }

    const zwp_locked_pointer_v1_listener g_WaylandLockedPointerListener = { Locked, Unlocked };
    void WaylandReleaseCursor(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_Lock)
        {
            zwp_locked_pointer_v1_destroy(wl->m_Lock);
        }

        if (wl->m_Relative)
        {
            zwp_relative_pointer_v1_destroy(wl->m_Relative);
        }

        wl->m_Lock = 0;
        RestorePointerPosition(w);
        wl->m_Relative = 0;
    }

    static wl_cursor_theme* LoadCursorTheme(wl_shm* shm, uint32_t scale)
    {
        int size = 24;
        const char* setting = getenv("XCURSOR_SIZE");
        if (setting)
        {
            char* end;
            long pixels = strtol(setting, &end, 10);
            if (*end == '\0' && pixels > 0 && pixels <= INT_MAX / 4 / pixels)
            {
                size = (int)pixels;
            }
        }

        // The initial ARGB cursor buffer must fit in a Wayland shared memory pool.
        int64_t pixels = (int64_t)size * scale;
        return pixels <= INT_MAX / 4 / pixels ? g_WaylandClient.wl_cursor_theme_load_(getenv("XCURSOR_THEME"), (int)pixels, shm) : 0;
    }

    static wl_cursor* FindCursor(wl_cursor_theme* theme, const char* name, const char* fallback, uint32_t scale)
    {
        wl_cursor* cursor = theme ? g_WaylandClient.wl_cursor_theme_get_cursor_(theme, name) : 0;
        if (theme && !cursor && fallback)
        {
            cursor = g_WaylandClient.wl_cursor_theme_get_cursor_(theme, fallback);
        }

        if (!cursor || !cursor->image_count)
        {
            return 0;
        }

        // Wayland requires each attached buffer's dimensions to be exact multiples of its scale.
        if (scale > 1)
        {
            for (unsigned i = 0; i < cursor->image_count; ++i)
            {
                if (cursor->images[i]->width % scale || cursor->images[i]->height % scale)
                {
                    return 0;
                }
            }
        }

        return cursor;
    }

    static void SetCursorFrame(LinuxWayland* wl, wl_cursor* cursor, uint32_t frame, uint64_t now)
    {
        wl_cursor_image* img = cursor->images[frame];
        wl_buffer* buffer = g_WaylandClient.wl_cursor_image_get_buffer_(img);
        if (!buffer)
        {
            wl->m_AnimatedCursor = 0;
            return;
        }

        const uint32_t scale = wl->m_CursorBufferScale;
        wl_pointer_set_cursor(wl->m_Pointer, wl->m_EnterSerial, wl->m_CursorSurface, img->hotspot_x / scale, img->hotspot_y / scale);
        wl_surface_attach(wl->m_CursorSurface, buffer, 0, 0);
        wl_surface_damage(wl->m_CursorSurface, 0, 0, img->width / scale, img->height / scale);
        wl_surface_commit(wl->m_CursorSurface);
        wl->m_CursorFrame = frame;
        wl->m_NextCursorFrame = img->delay ? now + 1000ULL * img->delay : 0;
    }

    void WaylandAnimateCursor(HWindow w, uint64_t now)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_AnimatedCursor && wl->m_NextCursorFrame && now >= wl->m_NextCursorFrame)
        {
            const uint32_t frame = (wl->m_CursorFrame + 1) % wl->m_AnimatedCursor->image_count;
            SetCursorFrame(wl, wl->m_AnimatedCursor, frame, now);
        }
    }

    void WaylandSetCursor(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        wl->m_AnimatedCursor = 0;
        if (!w->m_Locked || !w->m_Focused)
        {
            WaylandReleaseCursor(w);
        }

        if (!wl->m_Pointer || !w->m_Surface || !wl->m_EnterSerial)
        {
            return;
        }

        const WaylandFrameCursor* frame_cursor = WaylandGetFrameCursor(wl);
        if (wl->m_PointerSurface != w->m_Surface && !frame_cursor)
        {
            return;
        }

        if (!frame_cursor && w->m_Locked && w->m_Focused)
        {
            if (!wl->m_Lock && wl->m_Constraints && wl->m_RelativeManager)
            {
                // The manager proxies have no events. Their children must follow the seat's pointer event order.
                g_WaylandClient.wl_proxy_set_queue_((wl_proxy*)wl->m_Constraints, wl->m_Input->m_Queue);
                g_WaylandClient.wl_proxy_set_queue_((wl_proxy*)wl->m_RelativeManager, wl->m_Input->m_Queue);
                wl->m_Lock = zwp_pointer_constraints_v1_lock_pointer(wl->m_Constraints, w->m_Surface, wl->m_Pointer, 0, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
                zwp_locked_pointer_v1_add_listener(wl->m_Lock, &g_WaylandLockedPointerListener, w);
                wl->m_Relative = zwp_relative_pointer_manager_v1_get_relative_pointer(wl->m_RelativeManager, wl->m_Pointer);
                zwp_relative_pointer_v1_add_listener(wl->m_Relative, &g_WaylandRelativePointerListener, w);
            }

            wl_pointer_set_cursor(wl->m_Pointer, wl->m_EnterSerial, 0, 0, 0);
            return;
        }

        if (!wl->m_Shm || !g_WaylandClient.wl_cursor_theme_load_)
        {
            return;
        }

        const bool link = !frame_cursor && w->m_LinkCursor;
        const char* name = frame_cursor ? frame_cursor->m_Name : (link ? "pointer" : "left_ptr");
        const char* fallback = frame_cursor ? frame_cursor->m_Fallback : (link ? "hand2" : 0);
        uint32_t scale = (uint32_t)ceilf(dmMath::Max(w->m_Scale, 1.0f));
        wl_cursor* cursor = 0;
        if (scale > 1 && wl_surface_get_version(w->m_Surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
        {
            if (wl->m_CursorThemeScale != scale)
            {
                if (wl->m_ScaledCursorTheme)
                {
                    g_WaylandClient.wl_cursor_theme_destroy_(wl->m_ScaledCursorTheme);
                }

                wl->m_ScaledCursorTheme = LoadCursorTheme(wl->m_Shm, scale);
                wl->m_CursorThemeScale = scale;
            }

            cursor = FindCursor(wl->m_ScaledCursorTheme, name, fallback, scale);
        }

        if (!cursor)
        {
            scale = 1;
            if (!wl->m_CursorTheme)
            {
                wl->m_CursorTheme = LoadCursorTheme(wl->m_Shm, scale);
            }

            cursor = FindCursor(wl->m_CursorTheme, name, fallback, scale);
            if (!cursor)
            {
                return;
            }
        }

        if (!wl->m_CursorSurface)
        {
            wl->m_CursorSurface = wl_compositor_create_surface(wl->m_Compositor);
        }

        if (wl_surface_get_version(wl->m_CursorSurface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
        {
            wl_surface_set_buffer_scale(wl->m_CursorSurface, scale);
        }

        wl->m_CursorBufferScale = scale;
        wl->m_AnimatedCursor = link && cursor->image_count > 1 ? cursor : 0;
        SetCursorFrame(wl, cursor, 0, wl->m_AnimatedCursor ? dmTime::GetMonotonicTime() : 0);
    }

    static void Enter(void* data, wl_pointer*, uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y)
    {
        HWindow w = (HWindow)data;
        w->m_Wayland->m_PointerSurface = surface;
        if (surface != w->m_Surface)
        {
            LinuxWayland* wl = w->m_Wayland;
            wl->m_FramePointerX = wl_fixed_to_int(x);
            wl->m_FramePointerY = wl_fixed_to_int(y);
            if (WaylandGetFrameCursor(wl))
            {
                wl->m_EnterSerial = serial;
                WaylandSetCursor(w);
            }

            return;
        }

        w->m_Wayland->m_EnterSerial = serial;
        w->m_MouseX = wl_fixed_to_double(x);
        w->m_MouseY = wl_fixed_to_double(y);
        WaylandSetCursor(w);
    }

    static void Leave(void* data, wl_pointer*, uint32_t, wl_surface*)
    {
        HWindow w = (HWindow)data;
        w->m_Wayland->m_AnimatedCursor = 0;
        w->m_Wayland->m_PointerSurface = 0;
        w->m_Wayland->m_EnterSerial = 0;
        memset(w->m_Buttons, 0, sizeof(w->m_Buttons));
    }

    static bool PointerOverContent(HWindow w)
    {
        return w->m_Surface && w->m_Wayland->m_PointerSurface == w->m_Surface;
    }

    static void Motion(void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y)
    {
        HWindow w = (HWindow)data;
        if (PointerOverContent(w) && !w->m_Wayland->m_PointerLocked)
        {
            w->m_MouseX = wl_fixed_to_double(x);
            w->m_MouseY = wl_fixed_to_double(y);
        }
        else
        {
            LinuxWayland* wl = w->m_Wayland;
            const WaylandFrameCursor* cursor = WaylandGetFrameCursor(wl);
            if (cursor)
            {
                wl->m_FramePointerX = wl_fixed_to_int(x);
                wl->m_FramePointerY = wl_fixed_to_int(y);
                if (cursor != WaylandGetFrameCursor(wl))
                {
                    WaylandSetCursor(w);
                }
            }
        }
    }

    static void Button(void* data, wl_pointer*, uint32_t serial, uint32_t, uint32_t button, uint32_t state)
    {
        HWindow w = (HWindow)data;
        if (!PointerOverContent(w))
        {
            if (state == WL_POINTER_BUTTON_STATE_PRESSED)
            {
                WaylandFrameButton(w, serial, button);
            }

            return;
        }

        w->m_Wayland->m_InputSerial = serial;
        if (button >= BTN_LEFT && button < BTN_LEFT + sizeof(w->m_Buttons))
        {
            w->m_Buttons[button - BTN_LEFT] = state == WL_POINTER_BUTTON_STATE_PRESSED;
        }
    }

    static void Axis(void* data, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value)
    {
        HWindow w = (HWindow)data;
        if (PointerOverContent(w) && axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        {
            // Keep the compositor's scroll distance, in engine steps of ten Wayland axis units.
            w->m_Wheel -= wl_fixed_to_double(value) / 10.0;
        }
    }

    static void Frame(void*, wl_pointer*)
    {
    }

    static void AxisSource(void*, wl_pointer*, uint32_t)
    {
    }

    static void AxisStop(void*, wl_pointer*, uint32_t, uint32_t)
    {
    }

    static void Discrete(void*, wl_pointer*, uint32_t, int32_t)
    {
        // The paired axis event reports the same motion.
    }

    const wl_pointer_listener g_WaylandPointerListener = { Enter, Leave, Motion, Button, Axis, Frame, AxisSource, AxisStop, Discrete };
    static void Capabilities(void* data, wl_seat* seat, uint32_t caps)
    {
        HWindow w = (HWindow)data;
        LinuxWayland* wl = w->m_Wayland;
        if (caps)
        {
            // Create both devices on the seat input queue before another reader can receive their first events.
            wl_seat* input_seat = (wl_seat*)g_WaylandClient.wl_proxy_create_wrapper_(seat);
            if (input_seat)
            {
                g_WaylandClient.wl_proxy_set_queue_((wl_proxy*)input_seat, wl->m_Input->m_Queue);
                if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->m_Keyboard)
                {
                    wl->m_Keyboard = wl_seat_get_keyboard(input_seat);
                    wl_keyboard_add_listener(wl->m_Keyboard, &g_WaylandKeyboardListener, w);
                }

                if ((caps & WL_SEAT_CAPABILITY_POINTER) && !wl->m_Pointer)
                {
                    wl->m_Pointer = wl_seat_get_pointer(input_seat);
                    wl_pointer_add_listener(wl->m_Pointer, &g_WaylandPointerListener, w);
                }

                g_WaylandClient.wl_proxy_wrapper_destroy_(input_seat);
            }
        }

        if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl->m_Keyboard)
        {
            KeyLeave(w, wl->m_Keyboard, 0, w->m_Surface);
            if (wl_keyboard_get_version(wl->m_Keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
            {
                wl_keyboard_release(wl->m_Keyboard);
            }
            else
            {
                wl_keyboard_destroy(wl->m_Keyboard);
            }

            wl->m_Keyboard = 0;
            ReleaseKeymap(wl);
        }

        if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl->m_Pointer)
        {
            WaylandReleaseCursor(w);
            if (wl_pointer_get_version(wl->m_Pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
            {
                wl_pointer_release(wl->m_Pointer);
            }
            else
            {
                wl_pointer_destroy(wl->m_Pointer);
            }

            wl->m_Pointer = 0;
            Leave(w, 0, 0, wl->m_PointerSurface);
        }
    }

    static void SeatName(void*, wl_seat*, const char*)
    {
    }

    static const wl_seat_listener g_Seat = { Capabilities, SeatName };
    void WaylandBindSeat(HWindow w, uint32_t name, uint32_t version)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_Seat)
        {
            return;
        }

        wl->m_SeatName = name;
        wl->m_Seat = (wl_seat*)wl_registry_bind(wl->m_Registry, name, &wl_seat_interface, dmMath::Min(version, 5u));
        wl_seat_add_listener(wl->m_Seat, &g_Seat, w);
        WaylandInitDataDevice(w);
    }

    static void ReleaseDataDevice(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        WaylandDataDevice* device = wl->m_DataDevice;
        if (!device)
        {
            return;
        }

        WaylandCloseDataOffers(w);
        wl->m_DataDevice = 0;
        if (--device->m_Users)
        {
            return;
        }

        WaylandDataDevice** link = &wl->m_Connection->m_DataDevices;
        while (*link != device)
        {
            link = &(*link)->m_Next;
        }

        *link = device->m_Next;
        if (wl_data_device_get_version(device->m_Device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
        {
            wl_data_device_release(device->m_Device);
        }
        else
        {
            wl_data_device_destroy(device->m_Device);
        }

        delete device;
    }

    struct ClipboardWrite
    {
        ClipboardWrite* m_Next;
        LinuxWayland*   m_Owner;
        int             m_Fd;
        int             m_Cancel[2];
        unsigned        m_Length;
        char            m_Text[1];
    };

    static pthread_mutex_t g_ClipboardMutex = PTHREAD_MUTEX_INITIALIZER;
    static ClipboardWrite* g_ClipboardWrites;

    // Called under the mutex. The newest eight readers per owner keep their pipes.
    // Transfers whose seats have gone away share a separate set of eight slots.
    static void LimitClipboardWriters(LinuxWayland* owner)
    {
        unsigned count = 0;
        for (ClipboardWrite* writer = g_ClipboardWrites; writer; writer = writer->m_Next)
        {
            if (writer->m_Owner == owner && writer->m_Cancel[1] >= 0 && ++count > LinuxWayland::MAX_CLIPBOARD_WRITERS)
            {
                close(writer->m_Cancel[1]);
                writer->m_Cancel[1] = -1;
            }
        }
    }

    void WaylandReleaseSeat(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        pthread_mutex_lock(&g_ClipboardMutex);
        for (ClipboardWrite* writer = g_ClipboardWrites; writer; writer = writer->m_Next)
        {
            if (writer->m_Owner == wl)
            {
                writer->m_Owner = 0;
            }
        }

        LimitClipboardWriters(0);
        pthread_mutex_unlock(&g_ClipboardMutex);
        if (!wl->m_Seat)
        {
            return;
        }

        Capabilities(w, wl->m_Seat, 0);
        if (wl->m_DataSource)
        {
            wl_data_source_destroy(wl->m_DataSource);
        }

        ReleaseDataDevice(w);
        wl->m_DataSource = 0;
        wl->m_InputSerial = 0;
        if (wl_seat_get_version(wl->m_Seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
        {
            wl_seat_release(wl->m_Seat);
        }
        else
        {
            wl_seat_destroy(wl->m_Seat);
        }

        wl->m_Seat = 0;
    }

    static const char* const FILE_DROP_MIME = "text/uri-list";

    static void ReleaseDragOffer(WaylandDataDevice* device)
    {
        if (device->m_DragOffer)
        {
            wl_data_offer_destroy(device->m_DragOffer);
            device->m_DragOffer = 0;
            device->m_DragWindow = 0;
        }
    }

    static void ReleaseDataOffers(WaylandDataDevice* device)
    {
        ReleaseDragOffer(device);
        for (uint32_t i = 0; i < device->m_PendingOffers.Size(); ++i)
        {
            wl_data_offer_destroy(device->m_PendingOffers[i].m_Offer);
        }

        device->m_PendingOffers.SetSize(0);
    }

    void WaylandCloseDataOffers(HWindow w)
    {
        WaylandDataDevice* device = w->m_Wayland->m_DataDevice;
        if (device && device->m_Users == 1)
        {
            ReleaseDataOffers(device);
        }
        else if (device && device->m_DragWindow == w)
        {
            ReleaseDragOffer(device);
        }
    }

    static int FindPendingOffer(WaylandDataDevice* device, wl_data_offer* offer)
    {
        for (uint32_t i = 0; i < device->m_PendingOffers.Size(); ++i)
        {
            if (device->m_PendingOffers[i].m_Offer == offer)
            {
                return i;
            }
        }

        return -1;
    }

    static void OfferMime(void* data, wl_data_offer* offer, const char* mime)
    {
        if (strcmp(mime, FILE_DROP_MIME) == 0)
        {
            WaylandDataDevice* device = (WaylandDataDevice*)data;
            int index = FindPendingOffer(device, offer);
            if (index >= 0)
            {
                device->m_PendingOffers[index].m_UriList = true;
            }
        }
    }

    static const wl_data_offer_listener g_DataOffer = { OfferMime, 0, 0 };
    static void Offer(void* data, wl_data_device*, wl_data_offer* offer)
    {
        // The compositor announces the MIME types before it identifies the offer as a drag or selection.
        WaylandDataDevice* device = (WaylandDataDevice*)data;
        if (device->m_PendingOffers.Full())
        {
            device->m_PendingOffers.OffsetCapacity(4);
        }

        WaylandDataOffer pending = { offer, false };
        device->m_PendingOffers.Push(pending);
        wl_data_offer_add_listener(offer, &g_DataOffer, device);
    }

    static void DragEnter(void* data, wl_data_device*, uint32_t serial, wl_surface* surface, wl_fixed_t, wl_fixed_t, wl_data_offer* offer)
    {
        WaylandDataDevice* device = (WaylandDataDevice*)data;
        ReleaseDragOffer(device);
        int index = FindPendingOffer(device, offer);
        if (index < 0)
        {
            return;
        }

        // A shared connection receives drops for every game surface on its seat.
        HWindow target = device->m_SingleWindow ? device->m_SingleWindow : LinuxActiveWindow();
        while (target && target->m_Surface != surface)
        {
            target = target->m_Next;
        }

        const bool accept = surface && target && !target->m_DeletePending && device->m_PendingOffers[index].m_UriList;
        device->m_PendingOffers.EraseSwap(index);
        wl_data_offer_accept(offer, serial, accept ? FILE_DROP_MIME : 0);
        if (accept)
        {
            device->m_DragOffer = offer;
            device->m_DragWindow = target;
        }
        else
        {
            wl_data_offer_destroy(offer);
        }
    }

    static void DragLeave(void* data, wl_data_device*)
    {
        ReleaseDragOffer((WaylandDataDevice*)data);
    }

    static void DragMotion(void*, wl_data_device*, uint32_t, wl_fixed_t, wl_fixed_t)
    {
    }

    static void DragDrop(void* data, wl_data_device*)
    {
        WaylandDataDevice* device = (WaylandDataDevice*)data;
        if (device->m_DragOffer)
        {
            // The window API has no path callback. Let the source complete the transfer without blocking the event thread.
            int fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
            if (fd >= 0)
            {
                wl_data_offer_receive(device->m_DragOffer, FILE_DROP_MIME, fd);
                close(fd);
            }

            ReleaseDragOffer(device);
        }
    }

    static void Selection(void* data, wl_data_device*, wl_data_offer* offer)
    {
        WaylandDataDevice* device = (WaylandDataDevice*)data;
        int index = FindPendingOffer(device, offer);
        if (index >= 0)
        {
            device->m_PendingOffers.EraseSwap(index);
            wl_data_offer_destroy(offer);
        }
    }

    const wl_data_device_listener g_WaylandDataDeviceListener = { Offer, DragEnter, DragLeave, DragMotion, DragDrop, Selection };
    void WaylandInitDataDevice(HWindow w)
    {
        LinuxWayland* wl = w->m_Wayland;
        if (!wl->m_DataManager || !wl->m_Seat || wl->m_DataDevice)
        {
            return;
        }

        WaylandDataDevice* device = wl->m_Connection->m_DataDevices;
        while (device && device->m_SeatName != wl->m_SeatName)
        {
            device = device->m_Next;
        }

        if (!device)
        {
            wl_data_device* native_device = wl_data_device_manager_get_data_device(wl->m_DataManager, wl->m_Seat);
            if (!native_device)
            {
                return;
            }

            device = new WaylandDataDevice();
            device->m_SeatName = wl->m_SeatName;
            device->m_Device = native_device;
            // Clipboard and drag offers belong to the connection's seat and can outlive an individual window queue.
            g_WaylandClient.wl_proxy_set_queue_((wl_proxy*)device->m_Device, 0);
            wl_data_device_add_listener(device->m_Device, &g_WaylandDataDeviceListener, device);
            device->m_Next = wl->m_Connection->m_DataDevices;
            wl->m_Connection->m_DataDevices = device;
        }

        device->m_SingleWindow = device->m_Users ? 0 : w;
        ++device->m_Users;
        wl->m_DataDevice = device;
    }

    static void Target(void*, wl_data_source*, const char*)
    {
    }

    // Do not block the event queue when a clipboard consumer stalls or closes its pipe.
    static void* WriteClipboard(void* data)
    {
        ClipboardWrite* request = (ClipboardWrite*)data;
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &signals, 0);
        pollfd descriptors[] = { { request->m_Fd, POLLOUT, 0 }, { request->m_Cancel[0], 0, 0 } };
        unsigned offset = 0;
        while (offset < request->m_Length)
        {
            const int ready = poll(descriptors, 2, -1);
            if (ready < 0 && errno == EINTR)
            {
                continue;
            }

            if (ready <= 0 || ((descriptors[0].revents | descriptors[1].revents) & (POLLERR | POLLHUP | POLLNVAL)))
            {
                break;
            }

            if (!(descriptors[0].revents & POLLOUT))
            {
                continue;
            }

            ssize_t sent = write(request->m_Fd, request->m_Text + offset, request->m_Length - offset);
            if (sent < 0 && (errno == EINTR || errno == EAGAIN))
            {
                continue;
            }

            if (sent <= 0)
            {
                break;
            }

            offset += sent;
        }

        close(request->m_Fd);
        close(request->m_Cancel[0]);
        pthread_mutex_lock(&g_ClipboardMutex);
        ClipboardWrite** link = &g_ClipboardWrites;
        while (*link != request)
        {
            link = &(*link)->m_Next;
        }

        *link = request->m_Next;
        if (request->m_Cancel[1] >= 0)
        {
            close(request->m_Cancel[1]);
        }

        pthread_mutex_unlock(&g_ClipboardMutex);
        free(request);
        return 0;
    }

    static void Send(void* data, wl_data_source*, const char*, int fd)
    {
        LinuxWayland* wl = ((HWindow)data)->m_Wayland;
        const dmArray<char>& text = wl->m_Clipboard;
        const int flags = fcntl(fd, F_GETFL);
        int cancel[2];
        if (text.Empty() || flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
            pipe2(cancel, O_CLOEXEC) == -1)
        {
            close(fd);
            return;
        }

        ClipboardWrite* request = (ClipboardWrite*)malloc(sizeof(ClipboardWrite) + text.Size());
        if (request)
        {
            request->m_Fd = fd;
            request->m_Owner = wl;
            request->m_Cancel[0] = cancel[0];
            request->m_Cancel[1] = cancel[1];
            request->m_Length = text.Size();
            memcpy(request->m_Text, text.Begin(), text.Size());
            pthread_t thread;
            pthread_mutex_lock(&g_ClipboardMutex);
            if (pthread_create(&thread, 0, WriteClipboard, request) == 0)
            {
                pthread_detach(thread);
                request->m_Next = g_ClipboardWrites;
                g_ClipboardWrites = request;
                LimitClipboardWriters(wl);
                pthread_mutex_unlock(&g_ClipboardMutex);
                return;
            }

            pthread_mutex_unlock(&g_ClipboardMutex);
            free(request);
        }

        close(cancel[0]);
        close(cancel[1]);
        close(fd);
    }

    static void Cancelled(void* data, wl_data_source* source)
    {
        LinuxWayland* wl = ((HWindow)data)->m_Wayland;
        if (wl->m_DataSource == source)
        {
            wl->m_DataSource = 0;
        }

        wl_data_source_destroy(source);
    }

    const wl_data_source_listener g_WaylandDataSourceListener = { Target, Send, Cancelled };

    static bool SameCompositor(wl_display* a, wl_display* b)
    {
        if (a == b)
        {
            return true;
        }

        // Display sockets opened under different names can still reach the same compositor.
        sockaddr_un first = {}, second = {};
        socklen_t first_size = sizeof(first), second_size = sizeof(second);
        return getpeername(g_WaylandClient.wl_display_get_fd_(a), (sockaddr*)&first, &first_size) == 0 &&
               getpeername(g_WaylandClient.wl_display_get_fd_(b), (sockaddr*)&second, &second_size) == 0 &&
               first_size > offsetof(sockaddr_un, sun_path) && first_size == second_size &&
               memcmp(&first, &second, sizeof(first)) == 0;
    }

    static HWindow ClipboardOwner(HWindow window)
    {
        HWindow owner = 0;
        for (HWindow w = LinuxActiveWindow(); w; w = w->m_Next)
        {
            LinuxWayland* wl = w->m_Wayland;
            if (!w->m_Open || w->m_DeletePending || !pthread_equal(w->m_EventThread, window->m_EventThread) ||
                !wl || wl->m_Lost || !wl->m_DataDevice || !wl->m_InputSerial ||
                wl->m_SeatName != window->m_Wayland->m_SeatName || !SameCompositor(w->m_WlDisplay, window->m_WlDisplay))
            {
                continue;
            }

            // Selection belongs to the seat's focused client. Input serials order events across window queues.
            if (!owner || (w->m_Focused && !owner->m_Focused) ||
                (w->m_Focused == owner->m_Focused && (int32_t)(wl->m_InputSerial - owner->m_Wayland->m_InputSerial) > 0))
            {
                owner = w;
            }
        }

        return owner;
    }

    void WaylandSetClipboard(HWindow window, const char* text, unsigned length)
    {
        HWindow w = ClipboardOwner(window);
        if (!w)
        {
            return;
        }

        LinuxWayland* wl = w->m_Wayland;
        if (wl->m_DataSource)
        {
            wl_data_source_destroy(wl->m_DataSource);
        }

        wl->m_Clipboard.EnsureSize(length);
        if (length)
        {
            memcpy(wl->m_Clipboard.Begin(), text, length);
        }

        wl->m_DataSource = wl_data_device_manager_create_data_source(wl->m_DataManager);
        wl_data_source_add_listener(wl->m_DataSource, &g_WaylandDataSourceListener, w);
        wl_data_source_offer(wl->m_DataSource, "text/plain;charset=utf-8");
        wl_data_source_offer(wl->m_DataSource, "text/plain");
        wl_data_device_set_selection(wl->m_DataDevice->m_Device, wl->m_DataSource, wl->m_InputSerial);
        g_WaylandClient.wl_display_flush_(w->m_WlDisplay);
    }

}
