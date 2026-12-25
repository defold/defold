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

#include "window_linux.h"
#include "joystick_linux.h"
#include "../joystick_filter.h"
#include <dmsdk/dlib/align.h>
#include <dlib/time.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/math.h>

namespace dmPlatform
{
    enum SyncState
    {
        SYNC_CURRENT,
        SYNC_WAIT_FOR_REPORT,
        SYNC_REFRESH,
    };

    struct Device
    {
        EvdevPacket m_Packet;
        int         m_Fd;
        char        m_Node[256];
        char        m_Name[256];
        char        m_Guid[33];
        SyncState   m_Sync;
    };
    struct JoystickContext
    {
        JoystickContext() : m_Watch(-1)
        {
        }

        Device*                     m_Devices[16];
        HWindow                     m_CallbackWindow;
        FWindowGamepadEventCallback m_Callback;
        void*                       m_UserData;
        uint64_t                    m_Retry;
        int                         m_Watch;
        uint8_t                     m_Polling : 1;
        uint8_t                     m_Rescan : 1;
    };

    static JoystickContext g_Joysticks;

    static bool RetryTransientDiscoveryError()
    {
        // A transient failure need not generate another inotify event. Permission
        // changes, on the other hand, are already covered by IN_ATTRIB.
        if (errno == EINTR || errno == EAGAIN || errno == EBUSY || errno == EMFILE || errno == ENFILE || errno == ENOMEM)
        {
            g_Joysticks.m_Rescan = true;
            return true;
        }

        return false;
    }

    static bool DiscoveryFailed(int result)
    {
        if (result >= 0)
        {
            return false;
        }

        RetryTransientDiscoveryError();
        return true;
    }

    static bool Bit(const uint8_t* bits, unsigned code)
    {
        return (bits[code / 8] & (1u << (code % 8))) != 0;
    }

    static bool AnyBit(const uint8_t* bits, unsigned first, unsigned last)
    {
        for (unsigned code = first; code <= last; ++code)
        {
            if (Bit(bits, code))
            {
                return true;
            }
        }

        return false;
    }

    static bool HasJoystickControls(int fd, const uint8_t* absolute, const uint8_t* keys, bool has_keys)
    {
        // Dedicated controller axes also identify buttonless devices and single-axis hats.
        if (Bit(absolute, ABS_WHEEL) || Bit(absolute, ABS_THROTTLE) || Bit(absolute, ABS_RUDDER) ||
            Bit(absolute, ABS_GAS) || Bit(absolute, ABS_BRAKE) || AnyBit(absolute, ABS_HAT0X, ABS_HAT3Y))
        {
            return true;
        }

        // A controller can have a touch surface alongside its dedicated buttons.
        if ((AnyBit(absolute, ABS_X, ABS_RZ) || Bit(absolute, ABS_MISC)) &&
            (AnyBit(keys, BTN_0, BTN_9) || AnyBit(keys, BTN_JOYSTICK, BTN_THUMBR) ||
             AnyBit(keys, BTN_GEAR_DOWN, BTN_GEAR_UP) || AnyBit(keys, BTN_DPAD_UP, BTN_DPAD_RIGHT) ||
             AnyBit(keys, BTN_TRIGGER_HAPPY1, BTN_TRIGGER_HAPPY40)))
        {
            return true;
        }

        // Generic X/Y axes are also common on touchpads, tablets and sensors.
        uint8_t properties[(INPUT_PROP_CNT + 7) / 8] = {};
        if (ioctl(fd, EVIOCGPROP(sizeof(properties)), properties) < 0 && RetryTransientDiscoveryError())
        {
            return false;
        }

        if (Bit(properties, INPUT_PROP_ACCELEROMETER) || Bit(properties, INPUT_PROP_DIRECT) ||
            Bit(properties, INPUT_PROP_POINTER) || AnyBit(keys, BTN_TOOL_PEN, BTN_TOOL_QUADTAP))
        {
            return false;
        }

        if (has_keys)
        {
            return Bit(absolute, ABS_X) && Bit(absolute, ABS_Y);
        }

        // Buttonless pedals can expose one generic position axis per pedal.
        return AnyBit(absolute, ABS_X, ABS_RZ) && !AnyBit(absolute, ABS_RZ + 1, ABS_MAX);
    }

    void EvdevGuid(const input_id& id, const char* name, char guid[33])
    {
        uint8_t bytes[16] = {};
        const uint16_t fields[] = { id.bustype, id.vendor, id.product, id.version };
        for (unsigned i = 0; i < 4; ++i)
        {
            bytes[i * 4] = fields[i] & 255;
            bytes[i * 4 + 1] = fields[i] >> 8;
        }

        if (!id.vendor || !id.product || !id.version)
        {
            memset(bytes + 4, 0, 12);
            memcpy(bytes + 4, name, dmMath::Min((size_t)11, strlen(name)));
        }

        for (unsigned i = 0; i < sizeof(bytes); ++i)
        {
            snprintf(guid + i * 2, 3, "%02x", bytes[i]);
        }
    }

    void InitEvdevPacket(EvdevPacket* p, const uint8_t* keys, const uint8_t* absolute)
    {
        memset(p, 0, sizeof(*p));
        memset(p->m_ButtonsByCode, -1, sizeof(p->m_ButtonsByCode));
        memset(p->m_AxesByCode, -1, sizeof(p->m_AxesByCode));
        for (unsigned code = BTN_MISC; code < KEY_CNT; ++code)
        {
            if (Bit(keys, code))
            {
                p->m_ButtonsByCode[code - BTN_MISC] = p->m_ButtonCount++;
            }
        }

        for (int code = 0; code < ABS_CNT; ++code)
        {
            if (!Bit(absolute, code))
            {
                continue;
            }

            if (code >= ABS_HAT0X && code <= ABS_HAT3Y)
            {
                // Share a hat index without making the missing half of a one-axis hat queryable.
                const bool paired = (code & 1) && Bit(absolute, code - 1);
                p->m_AxesByCode[code] = paired ? p->m_AxesByCode[code - 1] : p->m_HatCount++;
            }
            else
            {
                p->m_AxesByCode[code] = p->m_AxisCount++;
            }
        }
    }

    void ApplyEvdevEvent(EvdevPacket* p, unsigned type, unsigned code, int value)
    {
        if (type == EV_KEY && code >= BTN_MISC && code < KEY_CNT)
        {
            int index = p->m_ButtonsByCode[code - BTN_MISC];
            if (index >= 0)
            {
                p->m_Buttons[index] = value != 0;
            }
        }

        if (type != EV_ABS || code >= ABS_CNT || p->m_AxesByCode[code] < 0)
        {
            return;
        }

        int index = p->m_AxesByCode[code];
        if (code >= ABS_HAT0X && code <= ABS_HAT3Y)
        {
            unsigned neg = (code & 1) ? 1 : 8;
            unsigned pos = (code & 1) ? 4 : 2;
            p->m_Hats[index] = (p->m_Hats[index] & ~(neg | pos)) | (value < 0 ? neg : value > 0 ? pos : 0);
            for (unsigned i = 0; i < 4; ++i)
            {
                p->m_Buttons[p->m_ButtonCount + index * 4 + i] = (p->m_Hats[index] >> i) & 1;
            }
        }
        else
        {
            const input_absinfo& range = p->m_Ranges[code];
            double span = (double)range.maximum - range.minimum;
            p->m_Axes[index] = span > 0 ? (float)(2.0 * ((double)value - range.minimum) / span - 1.0) : (float)value;
        }
    }

    static int Refresh(Device* d)
    {
        // Keep the last complete sample if any part of the snapshot fails.
        EvdevPacket packet = d->m_Packet;
        if (packet.m_ButtonCount)
        {
            uint8_t keys[(KEY_CNT + 7) / 8] = {};
            if (ioctl(d->m_Fd, EVIOCGKEY(sizeof(keys)), keys) < 0)
            {
                return -1;
            }

            for (unsigned c = BTN_MISC; c < KEY_CNT; ++c)
            {
                ApplyEvdevEvent(&packet, EV_KEY, c, Bit(keys, c));
            }
        }

        for (unsigned c = 0; c < ABS_CNT; ++c)
        {
            if (packet.m_AxesByCode[c] < 0)
            {
                continue;
            }

            input_absinfo& info = packet.m_Ranges[c];
            if (ioctl(d->m_Fd, EVIOCGABS(c), &info) < 0)
            {
                return -1;
            }

            ApplyEvdevEvent(&packet, EV_ABS, c, info.value);
        }

        d->m_Packet = packet;
        return 0;
    }

    static void Remove(unsigned i)
    {
        Device* d = g_Joysticks.m_Devices[i];
        g_Joysticks.m_Devices[i] = 0;
        close(d->m_Fd);
        delete d;
        if (g_Joysticks.m_Callback)
        {
            g_Joysticks.m_Callback(g_Joysticks.m_UserData, i, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
        }
    }

    static bool ReadDeviceName(Device* device)
    {
        if (ioctl(device->m_Fd, EVIOCGNAME(sizeof(device->m_Name) - 1), device->m_Name) < 0)
        {
            if (RetryTransientDiscoveryError())
            {
                return false;
            }

            strcpy(device->m_Name, "Unknown");
        }

        return true;
    }

    static void Discover(const char* node)
    {
        if (strncmp(node, "event", 5) || !node[5] || node[5 + strspn(node + 5, "0123456789")])
        {
            return;
        }

        unsigned slot = 16;
        for (unsigned i = 0; i < 16; ++i)
        {
            if (g_Joysticks.m_Devices[i] && !strcmp(g_Joysticks.m_Devices[i]->m_Node, node))
            {
                return;
            }

            if (!g_Joysticks.m_Devices[i] && slot == 16)
            {
                slot = i;
            }
        }

        if (slot == 16)
        {
            return;
        }

        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", node);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (DiscoveryFailed(fd))
        {
            return;
        }

        uint8_t keys[(KEY_CNT + 7) / 8] = {}, absolute[(ABS_CNT + 7) / 8] = {};
        input_id id;
        uint8_t events[(EV_CNT + 7) / 8] = {};
        if (DiscoveryFailed(ioctl(fd, EVIOCGBIT(0, sizeof(events)), events)) || !Bit(events, EV_ABS) ||
            (Bit(events, EV_KEY) && DiscoveryFailed(ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys))) ||
            DiscoveryFailed(ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absolute)), absolute)) ||
            DiscoveryFailed(ioctl(fd, EVIOCGID, &id)) || ShouldIgnoreJoystick(id.vendor, id.product) ||
            !HasJoystickControls(fd, absolute, keys, Bit(events, EV_KEY)))
        {
            close(fd);
            return;
        }

        Device* d = new Device();
        d->m_Fd = fd;
        snprintf(d->m_Node, sizeof(d->m_Node), "%s", node);
        InitEvdevPacket(&d->m_Packet, keys, absolute);
        if (!ReadDeviceName(d) || DiscoveryFailed(Refresh(d)))
        {
            close(fd);
            delete d;
            return;
        }

        EvdevGuid(id, d->m_Name, d->m_Guid);
        g_Joysticks.m_Devices[slot] = d;
        if (g_Joysticks.m_Callback)
        {
            g_Joysticks.m_Callback(g_Joysticks.m_UserData, slot, WINDOW_GAMEPAD_EVENT_CONNECTED);
        }
    }

    static void Scan()
    {
        dirent** paths = 0;
        int count = scandir("/dev/input", &paths, 0, alphasort);
        if (DiscoveryFailed(count))
        {
            return;
        }

        for (int i = 0; i < count; ++i)
        {
            Discover(paths[i]->d_name);
            free(paths[i]);
        }

        free(paths);
    }

    static void PollDevice(unsigned i)
    {
        Device* d = g_Joysticks.m_Devices[i];
        if (!d)
        {
            return;
        }

        input_event events[32];
        ssize_t size;
        while ((size = read(d->m_Fd, events, sizeof(events))) > 0)
        {
            for (unsigned j = 0; j < size / sizeof(*events); ++j)
            {
                const input_event& e = events[j];
                if (e.type == EV_SYN && e.code == SYN_DROPPED)
                {
                    d->m_Sync = SYNC_WAIT_FOR_REPORT;
                }
                else if (d->m_Sync == SYNC_WAIT_FOR_REPORT && e.type == EV_SYN && e.code == SYN_REPORT)
                {
                    d->m_Sync = SYNC_REFRESH;
                }
                else if (d->m_Sync == SYNC_CURRENT)
                {
                    ApplyEvdevEvent(&d->m_Packet, e.type, e.code, e.value);
                }
            }
        }

        if (size == 0 || (size < 0 && errno == ENODEV))
        {
            Remove(i);
        }
        else if (d->m_Sync == SYNC_REFRESH && Refresh(d) == 0)
        {
            // Retry failed snapshots on idle polls too. A released control may never send another event.
            d->m_Sync = SYNC_CURRENT;
        }
    }

    void LinuxPollJoysticks()
    {
        // HID may query this device synchronously inside its hotplug callback.
        if (g_Joysticks.m_Polling)
        {
            return;
        }

        g_Joysticks.m_Polling = true;
        // A failure discovered during this poll is eligible for retry only on a later poll.
        bool scan = (g_Joysticks.m_Watch < 0 || g_Joysticks.m_Rescan) && dmTime::GetMonotonicTime() >= g_Joysticks.m_Retry;
        if (scan && g_Joysticks.m_Watch < 0)
        {
            g_Joysticks.m_Watch = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
            if (g_Joysticks.m_Watch >= 0 && inotify_add_watch(g_Joysticks.m_Watch, "/dev/input", IN_CREATE | IN_ATTRIB | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM) < 0)
            {
                close(g_Joysticks.m_Watch);
                g_Joysticks.m_Watch = -1;
            }
        }

        DM_ALIGNED(8) char buffer[4096];
        ssize_t size;
        while (g_Joysticks.m_Watch >= 0 && (size = read(g_Joysticks.m_Watch, buffer, sizeof(buffer))) > 0)
        {
            for (ssize_t at = 0; at < size;)
            {
                inotify_event* event = (inotify_event*)(buffer + at);
                at += sizeof(*event) + event->len;
                if (event->mask & (IN_IGNORED | IN_Q_OVERFLOW))
                {
                    close(g_Joysticks.m_Watch);
                    g_Joysticks.m_Watch = -1;
                    g_Joysticks.m_Retry = 0;
                    scan = false;
                    break;
                }

                if (event->mask & (IN_DELETE | IN_MOVED_FROM))
                {
                    for (unsigned i = 0; i < 16; ++i)
                    {
                        if (g_Joysticks.m_Devices[i] && !strcmp(event->name, g_Joysticks.m_Devices[i]->m_Node))
                        {
                            Remove(i);
                        }
                    }
                }
                else if (!scan)
                {
                    Discover(event->name);
                }
            }
        }

        // Drain removals before discovering replacements that reuse the same event node.
        if (scan)
        {
            const bool retrying = g_Joysticks.m_Rescan;
            g_Joysticks.m_Rescan = false;
            Scan();
            g_Joysticks.m_Retry = g_Joysticks.m_Watch < 0 || (retrying && g_Joysticks.m_Rescan) ? dmTime::GetMonotonicTime() + 1000000 : 0;
        }

        for (unsigned i = 0; i < 16; ++i)
        {
            PollDevice(i);
        }

        g_Joysticks.m_Polling = false;
    }

    void LinuxCloseJoysticks()
    {
        g_Joysticks.m_CallbackWindow = 0;
        g_Joysticks.m_Callback = 0;
        g_Joysticks.m_UserData = 0;
        for (unsigned i = 0; i < 16; ++i)
        {
            if (g_Joysticks.m_Devices[i])
            {
                Remove(i);
            }
        }

        if (g_Joysticks.m_Watch >= 0)
        {
            close(g_Joysticks.m_Watch);
        }

        g_Joysticks.m_Watch = -1;
        g_Joysticks.m_Retry = 0;
        g_Joysticks.m_Rescan = false;
    }

    void SetGamepadEventCallback(HWindow window, FWindowGamepadEventCallback cb, void* data)
    {
        if (cb || g_Joysticks.m_CallbackWindow == window)
        {
            g_Joysticks.m_CallbackWindow = cb ? window : 0;
            g_Joysticks.m_Callback = cb;
            g_Joysticks.m_UserData = cb ? data : 0;
        }
    }

    bool GetDeviceState(HWindow w, WindowDeviceState state, int32_t index)
    {
        if (state == WINDOW_DEVICE_STATE_CURSOR_LOCK)
        {
            return w->m_Locked;
        }

        if (state != WINDOW_DEVICE_STATE_JOYSTICK_PRESENT || (unsigned)index >= 16)
        {
            return false;
        }

        LinuxPollJoysticks();
        return g_Joysticks.m_Devices[index] != 0;
    }

    bool GetDeviceState(HWindow w, WindowDeviceState state)
    {
        return GetDeviceState(w, state, 0);
    }

    LinuxJoystickPacket GetLinuxJoystickPacket(uint32_t index)
    {
        if (index >= DM_ARRAY_SIZE(g_Joysticks.m_Devices) || !g_Joysticks.m_Devices[index])
        {
            return LinuxJoystickPacket();
        }

        const Device* device = g_Joysticks.m_Devices[index];
        const EvdevPacket& packet = device->m_Packet;
        LinuxJoystickPacket sample;
        sample.m_Name = device->m_Name;
        sample.m_Guid = device->m_Guid;
        sample.m_Axes = packet.m_Axes;
        sample.m_Hats = packet.m_Hats;
        sample.m_Buttons = packet.m_Buttons;
        sample.m_AxisCount = packet.m_AxisCount;
        sample.m_HatCount = packet.m_HatCount;
        sample.m_ButtonCount = packet.m_ButtonCount + 4U * packet.m_HatCount;
        return sample;
    }

    static Device* GetDevice(unsigned i)
    {
        if (i >= 16)
        {
            return 0;
        }

        if (g_Joysticks.m_Watch < 0)
        {
            LinuxPollJoysticks();
        }
        else if (!g_Joysticks.m_Polling)
        {
            // Both identity and input queries must observe an unplug since the last window poll.
            g_Joysticks.m_Polling = true;
            PollDevice(i);
            g_Joysticks.m_Polling = false;
        }

        return g_Joysticks.m_Devices[i];
    }

    const char* GetJoystickDeviceName(HWindow, uint32_t i)
    {
        Device* device = GetDevice(i);
        return device ? device->m_Name : 0;
    }

    const char* GetJoystickDeviceGuid(HWindow, uint32_t i)
    {
        Device* device = GetDevice(i);
        return device ? device->m_Guid : 0;
    }

    uint32_t GetJoystickAxes(HWindow, uint32_t index, float* values, uint32_t capacity)
    {
        Device* device = GetDevice(index);
        uint32_t count = device ? dmMath::Min(capacity, (uint32_t)device->m_Packet.m_AxisCount) : 0;
        if (count)
        {
            memcpy(values, device->m_Packet.m_Axes, count * sizeof(*values));
        }

        return count;
    }

    uint32_t GetJoystickHats(HWindow, uint32_t index, uint8_t* values, uint32_t capacity)
    {
        Device* device = GetDevice(index);
        uint32_t count = device ? dmMath::Min(capacity, (uint32_t)device->m_Packet.m_HatCount) : 0;
        if (count)
        {
            memcpy(values, device->m_Packet.m_Hats, count * sizeof(*values));
        }

        return count;
    }

    uint32_t GetJoystickButtons(HWindow, uint32_t index, uint8_t* values, uint32_t capacity)
    {
        Device* device = GetDevice(index);
        uint32_t count = device ? dmMath::Min(capacity, (uint32_t)(device->m_Packet.m_ButtonCount + 4 * device->m_Packet.m_HatCount)) : 0;
        if (count)
        {
            memcpy(values, device->m_Packet.m_Buttons, count * sizeof(*values));
        }

        return count;
    }

}
