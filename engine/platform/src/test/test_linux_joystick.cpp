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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#if defined(DM_TEST_HID)
// linux/input.h defines key macros that overlap the HID enum names.
#include <hid.h>
#endif
#include "../linux/window_linux.h"
#include <linux/input.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

static const char DIRECTORY_TEMPLATE[] = "/tmp/defold-evdev-XXXXXX";
static char g_Directory[sizeof(DIRECTORY_TEMPLATE)];
static char g_Fifo[128];
static int g_DeviceFd = -1;
static input_id g_DeviceId;
static unsigned g_DeviceReads;
static unsigned g_Connected, g_Disconnected;
static bool g_HatOnly;
static int g_StandaloneAxis = -1;
static unsigned g_StandaloneAxisCount;
static int g_StandaloneButton = -1;
static unsigned g_ButtonCount;
static int g_Property = -1;

enum DiscoveryFailure
{
    FAIL_NONE,
    FAIL_SCAN,
    FAIL_OPEN,
    FAIL_ID,
};

static DiscoveryFailure g_DiscoveryFailure;
static unsigned g_Scans;
static unsigned g_FailQuery;
static int g_QueryError;

// Only the device identity and capability ioctls are synthetic. Discovery,
// hotplug notification, nonblocking event reads and removal use kernel objects.
static void SetBit(uint8_t* bits, unsigned code)
{
    bits[code / 8] |= 1 << (code % 8);
}

extern "C"
{
    ssize_t __real_read(int, void*, size_t);
    ssize_t __wrap_read(int fd, void* buffer, size_t count)
    {
        if (fd == g_DeviceFd)
        {
            ++g_DeviceReads;
        }

        return __real_read(fd, buffer, count);
    }

    int __real_open(const char*, int, ...);
    int __wrap_open(const char* path, int flags, ...)
    {
        if (!strcmp(path, "/dev/input/event5"))
        {
            if (g_DiscoveryFailure == FAIL_OPEN)
            {
                g_DiscoveryFailure = FAIL_NONE;
                errno = EBUSY;
                return -1;
            }

            return g_DeviceFd = __real_open(g_Fifo, flags);
        }

        if (flags & O_CREAT)
        {
            va_list args;
            va_start(args, flags);
            int mode = va_arg(args, int);
            va_end(args);
            return __real_open(path, flags, mode);
        }

        return __real_open(path, flags);
    }

    int __real_inotify_add_watch(int, const char*, uint32_t);
    int __wrap_inotify_add_watch(int fd, const char* path, uint32_t flags)
    {
        return __real_inotify_add_watch(fd, !strcmp(path, "/dev/input") ? g_Directory : path, flags);
    }

    int __real_scandir(const char*, dirent***, int (*)(const dirent*), int (*)(const dirent**, const dirent**));
    int __wrap_scandir(const char* path, dirent*** entries, int (*filter)(const dirent*), int (*compare)(const dirent**, const dirent**))
    {
        if (!strcmp(path, "/dev/input"))
        {
            ++g_Scans;
            if (g_DiscoveryFailure == FAIL_SCAN)
            {
                g_DiscoveryFailure = FAIL_NONE;
                errno = EINTR;
                return -1;
            }

            path = g_Directory;
        }

        return __real_scandir(path, entries, filter, compare);
    }

    int __real_ioctl(int, unsigned long, ...);
    int __wrap_ioctl(int fd, unsigned long request, ...)
    {
        va_list args;
        va_start(args, request);
        void* value = va_arg(args, void*);
        va_end(args);
        if (fd != g_DeviceFd)
        {
            return __real_ioctl(fd, request, value);
        }

        const unsigned query = _IOC_NR(request);
        if (query == g_FailQuery)
        {
            g_FailQuery = 0;
            errno = g_QueryError;
            return -1;
        }

        if (g_StandaloneAxis >= 0)
        {
            const unsigned first = _IOC_NR(EVIOCGABS(g_StandaloneAxis));
            const bool axis = query >= _IOC_NR(EVIOCGABS(0)) && query <= _IOC_NR(EVIOCGABS(ABS_MAX));
            if ((query == _IOC_NR(EVIOCGKEY(0)) && g_StandaloneButton < 0) ||
                (axis && (query < first || query >= first + g_StandaloneAxisCount)))
            {
                errno = EINVAL;
                return -1;
            }
        }

        memset(value, 0, _IOC_SIZE(request));
        uint8_t* bits = (uint8_t*)value;
        switch (query)
        {
            case _IOC_NR(EVIOCGPROP(0)):
            {
                if (g_Property >= 0)
                {
                    SetBit(bits, g_Property);
                }

                break;
            }
            case _IOC_NR(EVIOCGBIT(0, 0)):
            {
                if (g_StandaloneAxis < 0 || g_StandaloneButton >= 0)
                {
                    SetBit(bits, EV_KEY);
                }

                SetBit(bits, EV_ABS);
                break;
            }
            case _IOC_NR(EVIOCGBIT(EV_KEY, 0)):
            {
                if (g_StandaloneAxis >= 0 && g_StandaloneButton < 0)
                {
                    return -1;
                }

                for (unsigned i = 0; i < g_ButtonCount; ++i)
                {
                    SetBit(bits, (g_StandaloneAxis < 0 ? BTN_A : g_StandaloneButton) + i);
                }

                break;
            }
            case _IOC_NR(EVIOCGBIT(EV_ABS, 0)):
            {
                if (g_StandaloneAxis >= 0)
                {
                    for (unsigned axis = 0; axis < g_StandaloneAxisCount; ++axis)
                    {
                        SetBit(bits, g_StandaloneAxis + axis);
                    }

                    break;
                }

                SetBit(bits, g_HatOnly ? ABS_HAT0X : ABS_X);
                SetBit(bits, g_HatOnly ? ABS_HAT0Y : ABS_Y);
                break;
            }
            case _IOC_NR(EVIOCGID):
            {
                if (g_DiscoveryFailure == FAIL_ID)
                {
                    g_DiscoveryFailure = FAIL_NONE;
                    errno = EAGAIN;
                    return -1;
                }

                *(input_id*)value = g_DeviceId;
                break;
            }
            case _IOC_NR(EVIOCGNAME(0)):
            {
                strcpy((char*)value, "Fixture");
                break;
            }
            case _IOC_NR(EVIOCGABS(ABS_X)):
            case _IOC_NR(EVIOCGABS(ABS_Y)):
            case _IOC_NR(EVIOCGABS(ABS_Z)):
            case _IOC_NR(EVIOCGABS(ABS_RX)):
            case _IOC_NR(EVIOCGABS(ABS_RY)):
            case _IOC_NR(EVIOCGABS(ABS_RZ)):
            case _IOC_NR(EVIOCGABS(ABS_WHEEL)):
            case _IOC_NR(EVIOCGABS(ABS_THROTTLE)):
            case _IOC_NR(EVIOCGABS(ABS_MISC)):
            {
                ((input_absinfo*)value)->maximum = 255;
                break;
            }
        }

        return 0;
    }

}

static void Event(void*, int index, WindowGamepadEvent event)
{
    if (index == 0 && event == WINDOW_GAMEPAD_EVENT_CONNECTED)
    {
        ++g_Connected;
    }

    if (index == 0 && event == WINDOW_GAMEPAD_EVENT_DISCONNECTED)
    {
        ++g_Disconnected;
    }

    dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, index);
}

class LinuxJoystick : public jc_test_base_class
{
    protected:
    void SetUp()
    {
        memcpy(g_Directory, DIRECTORY_TEMPLATE, sizeof(g_Directory));
        ASSERT_NE((char*)0, mkdtemp(g_Directory));
        snprintf(g_Fifo, sizeof(g_Fifo), "%s/event5", g_Directory);
        g_DeviceFd = -1;
        g_DiscoveryFailure = FAIL_NONE;
        g_Scans = 0;
        g_FailQuery = 0;
        g_QueryError = EINTR;
        g_DeviceId = { BUS_USB, 0x045e, 0x028e, 0x0114 };
        g_Connected = g_Disconnected = 0;
        g_HatOnly = false;
        g_Property = -1;
        g_StandaloneAxis = g_StandaloneButton = -1;
        g_StandaloneAxisCount = 0;
        g_ButtonCount = 1;
    }

    void TearDown()
    {
        dmPlatform::LinuxCloseJoysticks();
        unlink(g_Fifo);
        EXPECT_EQ(0, rmdir(g_Directory));
    }

};

// A transient discovery failure must recover without a new filesystem event and then stop scanning.
TEST_F(LinuxJoystick, RetryDiscoveryWithActiveWatch)
{
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    const DiscoveryFailure failures[] = { FAIL_SCAN, FAIL_OPEN, FAIL_ID };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(failures); ++i)
    {
        dmPlatform::SetGamepadEventCallback(0, Event, 0);
        g_DiscoveryFailure = failures[i];
        g_Scans = 0;
        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(FAIL_NONE, g_DiscoveryFailure);
        ASSERT_EQ(i, g_Connected);
        ASSERT_EQ(1u, g_Scans);

        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(i + 1, g_Connected);
        EXPECT_TRUE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
        EXPECT_EQ(2u, g_Scans);
        dmPlatform::LinuxCloseJoysticks();
    }

    close(writer);
}

// Interrupted optional queries must not expose a sensor as a gamepad or permanently replace a controller name.
TEST_F(LinuxJoystick, RetryOptionalDiscoveryQueries)
{
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    g_StandaloneAxis = ABS_X;
    g_StandaloneAxisCount = 1;
    g_Property = INPUT_PROP_ACCELEROMETER;
    g_FailQuery = _IOC_NR(EVIOCGPROP(0));
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(0u, g_FailQuery);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(2u, g_Scans);
    EXPECT_EQ(0u, g_Connected);
    dmPlatform::LinuxCloseJoysticks();

    g_Property = -1;
    g_FailQuery = _IOC_NR(EVIOCGNAME(0));
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(0u, g_FailQuery);
    ASSERT_EQ(0u, g_Connected);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(1u, g_Connected);
    EXPECT_STREQ("Fixture", dmPlatform::GetJoystickDeviceName(0, 0));
    dmPlatform::LinuxCloseJoysticks();

    // A device without a name must remain usable with the fallback identity.
    g_QueryError = EINVAL;
    g_FailQuery = _IOC_NR(EVIOCGNAME(0));
    dmPlatform::LinuxPollJoysticks();
    EXPECT_STREQ("Unknown", dmPlatform::GetJoystickDeviceName(0, 0));
    close(writer);
}

// A queued removal belongs to the old node, even when a discovery retry finds a replacement at the same path.
TEST_F(LinuxJoystick, ReuseNodeBeforeDiscoveryRetry)
{
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    g_DiscoveryFailure = FAIL_OPEN;
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(FAIL_NONE, g_DiscoveryFailure);
    ASSERT_EQ(0u, g_Connected);
    ASSERT_EQ(2u, g_Scans);

    ASSERT_EQ(0, unlink(g_Fifo));
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(1u, g_Connected);
    EXPECT_EQ(0u, g_Disconnected);
    EXPECT_EQ(3u, g_Scans);
    close(writer);
}

// Queued notifications for an old node must not disconnect a replacement first discovered during the same poll.
TEST_F(LinuxJoystick, ReuseNodeBeforeHotplugPoll)
{
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    ASSERT_EQ(0, unlink(g_Fifo));
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(1u, g_Connected);
    EXPECT_EQ(0u, g_Disconnected);
    const unsigned scans = g_Scans;
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(scans, g_Scans);
    EXPECT_EQ(1u, g_Connected);
    EXPECT_EQ(0u, g_Disconnected);
    close(writer);
}

// Never publish an uncalibrated axis or leave a control held after a failed SYN_DROPPED recovery.
TEST_F(LinuxJoystick, RetryIncompleteSnapshots)
{
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    g_FailQuery = _IOC_NR(EVIOCGABS(ABS_X));
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(0u, g_Connected);
    dmPlatform::LinuxPollJoysticks();
    ASSERT_EQ(1u, g_Connected);

    input_event held[] = { { {}, EV_KEY, BTN_A, 1 }, { {}, EV_ABS, ABS_X, 255 } };
    input_event dropped[] = { { {}, EV_SYN, SYN_DROPPED, 0 }, { {}, EV_SYN, SYN_REPORT, 0 } };
    const unsigned queries[] = { _IOC_NR(EVIOCGKEY(0)), _IOC_NR(EVIOCGABS(ABS_X)) };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(queries); ++i)
    {
        ASSERT_EQ((ssize_t)sizeof(held), write(writer, held, sizeof(held)));
        dmPlatform::LinuxPollJoysticks();
        dmPlatform::LinuxJoystickPacket packet = dmPlatform::GetLinuxJoystickPacket(0);
        ASSERT_EQ(1u, packet.m_ButtonCount);
        ASSERT_EQ(2u, packet.m_AxisCount);
        ASSERT_EQ(1u, packet.m_Buttons[0]);
        ASSERT_EQ(1.0f, packet.m_Axes[0]);

        g_FailQuery = queries[i];
        ASSERT_EQ((ssize_t)sizeof(dropped), write(writer, dropped, sizeof(dropped)));
        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(0u, g_FailQuery);
        packet = dmPlatform::GetLinuxJoystickPacket(0);
        EXPECT_EQ(1u, packet.m_Buttons[0]);
        EXPECT_EQ(1.0f, packet.m_Axes[0]);

        dmPlatform::LinuxPollJoysticks();
        packet = dmPlatform::GetLinuxJoystickPacket(0);
        EXPECT_EQ(0u, packet.m_Buttons[0]);
        EXPECT_EQ(-1.0f, packet.m_Axes[0]);
    }

    EXPECT_EQ(1u, g_Connected);
    EXPECT_EQ(0u, g_Disconnected);
    close(writer);
}

// Raw queries discover already connected sticks before the first poll. Subsequent hotplugs report their own controls.
TEST_F(LinuxJoystick, HotplugAndResync)
{
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    for (unsigned cycle = 1; cycle <= 2; ++cycle)
    {
        g_HatOnly = cycle == 2;
        ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
        int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
        ASSERT_GE(writer, 0);
        if (cycle > 1)
        {
            dmPlatform::LinuxPollJoysticks();
        }

        ASSERT_STREQ("Fixture", dmPlatform::GetJoystickDeviceName(0, 0));
        ASSERT_EQ(cycle, g_Connected);
        ASSERT_STREQ("030000005e0400008e02000014010000", dmPlatform::GetJoystickDeviceGuid(0, 0));
        // Each raw getter must read input written since the preceding call, without a window poll.
        input_event press = { {}, EV_KEY, BTN_A, 1 };
        ASSERT_EQ((ssize_t)sizeof(press), write(writer, &press, sizeof(press)));
        uint8_t buttons[5];
        ASSERT_EQ(g_HatOnly ? 5u : 1u, dmPlatform::GetJoystickButtons(0, 0, buttons, sizeof(buttons)));
        ASSERT_EQ(1u, buttons[0]);
        input_event move = { {}, EV_ABS, (uint16_t)(g_HatOnly ? ABS_HAT0X : ABS_X), g_HatOnly ? 1 : 255 };
        ASSERT_EQ((ssize_t)sizeof(move), write(writer, &move, sizeof(move)));
        if (g_HatOnly)
        {
            uint8_t hat;
            ASSERT_EQ(1u, dmPlatform::GetJoystickHats(0, 0, &hat, 1));
            ASSERT_EQ(2u, hat);
            dmPlatform::GetJoystickButtons(0, 0, buttons, sizeof(buttons));
            ASSERT_EQ(1u, buttons[2]);
        }

        float axes[2];
        ASSERT_EQ(g_HatOnly ? 0u : 2u, dmPlatform::GetJoystickAxes(0, 0, axes, 2));
        if (!g_HatOnly)
        {
            ASSERT_EQ(1.0f, axes[0]);
        }

        input_event dropped[] = { { {}, EV_SYN, SYN_DROPPED, 0 }, { {}, EV_SYN, SYN_REPORT, 0 } };
        ASSERT_EQ((ssize_t)sizeof(dropped), write(writer, dropped, sizeof(dropped)));
        dmPlatform::GetJoystickButtons(0, 0, buttons, sizeof(buttons));
        ASSERT_EQ(0u, buttons[0]);
        close(writer);
        // Each identity getter must detect removal when it is the first call after unplugging.
        const char* identity = cycle == 1 ? dmPlatform::GetJoystickDeviceName(0, 0) : dmPlatform::GetJoystickDeviceGuid(0, 0);
        ASSERT_FALSE(identity);
        ASSERT_EQ(cycle, g_Disconnected);
        ASSERT_EQ(0u, dmPlatform::GetJoystickButtons(0, 0, buttons, sizeof(buttons)));
        ASSERT_EQ(0, unlink(g_Fifo));
        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(cycle, g_Disconnected);
        ASSERT_FALSE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    }

    // VRS DirectForce Pro pedals expose X/Y/Z and Heusinkveld Sim Pedals Ultimate expose RX/RY/RZ.
    const struct
    {
        int      first;
        unsigned count;
        int      button;
    } standalone[] = {
        { ABS_WHEEL, 1, -1 }, { ABS_THROTTLE, 1, -1 }, { ABS_X, 1, -1 }, { ABS_X, 3, -1 }, { ABS_RX, 3, -1 },
        { ABS_X, 1, BTN_TRIGGER }, { ABS_RZ, 1, BTN_GEAR_UP }, { ABS_MISC, 1, BTN_TRIGGER }
    };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(standalone); ++i)
    {
        g_StandaloneAxis = standalone[i].first;
        g_StandaloneAxisCount = standalone[i].count;
        g_StandaloneButton = standalone[i].button;
        ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
        int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
        ASSERT_GE(writer, 0);
        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(3u + i, g_Connected);
        float axes[3];
        uint8_t button;
        if (g_StandaloneButton >= 0)
        {
            input_event button_event = { {}, EV_KEY, (uint16_t)g_StandaloneButton, 1 };
            ASSERT_EQ((ssize_t)sizeof(button_event), write(writer, &button_event, sizeof(button_event)));
            dmPlatform::LinuxPollJoysticks();
            ASSERT_EQ(1u, dmPlatform::GetJoystickButtons(0, 0, &button, 1));
            EXPECT_EQ(1u, button);
            button_event.value = 0;
            ASSERT_EQ((ssize_t)sizeof(button_event), write(writer, &button_event, sizeof(button_event)));
            ASSERT_EQ(1u, dmPlatform::GetJoystickButtons(0, 0, &button, 1));
            EXPECT_EQ(0u, button);
        }
        else
        {
            EXPECT_EQ(0u, dmPlatform::GetJoystickButtons(0, 0, &button, 1));
        }

        ASSERT_EQ(g_StandaloneAxisCount, dmPlatform::GetJoystickAxes(0, 0, axes, 3));
        for (unsigned axis = 0; axis < g_StandaloneAxisCount; ++axis)
        {
            EXPECT_EQ(-1.0f, axes[axis]);
        }

        input_event move = { {}, EV_ABS, (uint16_t)g_StandaloneAxis, 255 };
        ASSERT_EQ((ssize_t)sizeof(move), write(writer, &move, sizeof(move)));
        ASSERT_EQ(g_StandaloneAxisCount, dmPlatform::GetJoystickAxes(0, 0, axes, 3));
        EXPECT_EQ(1.0f, axes[0]);

        close(writer);
        ASSERT_EQ(0, unlink(g_Fifo));
        dmPlatform::LinuxPollJoysticks();
        ASSERT_EQ(3u + i, g_Disconnected);
    }
}

// A mouse with joystick controls must leave slot zero free when a working stick reuses the event node.
TEST_F(LinuxJoystick, IgnoreMouseAndKeepJoystick)
{
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    g_DeviceId = { BUS_USB, 0x0b05, 0x1908, 0 }; // Pugio II receiver without a version
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(0u, g_Connected);
    EXPECT_FALSE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    close(writer);
    ASSERT_EQ(0, unlink(g_Fifo));
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(0u, g_Disconnected);

    g_DeviceId.product = 0x18e3; // ROG Chakram
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(1u, g_Connected);
    EXPECT_TRUE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    close(writer);
}

// Touchscreens and trackpads report absolute axes and buttons. A gamepad may also include a touchpad.
TEST_F(LinuxJoystick, DistinguishPointersFromControllers)
{
    dmPlatform::SetGamepadEventCallback(0, Event, 0);
    const struct
    {
        int      axis;
        unsigned count;
        int      button;
        int      property;
    } nongame[] = {
        { ABS_X, 1, -1, INPUT_PROP_ACCELEROMETER },
        { ABS_X, 1, BTN_LEFT, -1 },
        { ABS_MISC, 1, -1, -1 },
        { ABS_MISC, 1, BTN_LEFT, -1 },
        { ABS_X, 2, BTN_LEFT, INPUT_PROP_POINTER },
        { ABS_X, 2, BTN_TOUCH, INPUT_PROP_DIRECT },
        { ABS_X, 2, BTN_TOOL_FINGER, -1 }
    };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(nongame); ++i)
    {
        g_StandaloneAxis = nongame[i].axis;
        g_StandaloneAxisCount = nongame[i].count;
        g_StandaloneButton = nongame[i].button;
        g_Property = nongame[i].property;
        ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
        int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
        ASSERT_GE(writer, 0);
        dmPlatform::LinuxPollJoysticks();
        EXPECT_EQ(0u, g_Connected);
        EXPECT_FALSE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
        close(writer);
        ASSERT_EQ(0, unlink(g_Fifo));
        dmPlatform::LinuxPollJoysticks();
    }

    g_StandaloneAxis = ABS_X;
    g_StandaloneAxisCount = 2;
    g_StandaloneButton = BTN_SOUTH;
    g_Property = INPUT_PROP_POINTER;
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::LinuxPollJoysticks();
    EXPECT_EQ(1u, g_Connected);
    EXPECT_TRUE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    close(writer);
}

// Controllers with one or both hat axes must connect and report directions, including devices without buttons.
TEST_F(LinuxJoystick, DirectionalHats)
{
    const struct HatLayout
    {
        uint16_t axis;
        unsigned count;
        int      button;
        uint8_t  direction;
    } layouts[] = {
        { ABS_HAT0X, 2, -1, 2 }, { ABS_HAT0X, 1, BTN_SOUTH, 2 }, { ABS_HAT3Y, 1, -1, 4 }
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(layouts); ++i)
    {
        const HatLayout& layout = layouts[i];
        g_StandaloneAxis = layout.axis;
        g_StandaloneAxisCount = layout.count;
        g_StandaloneButton = layout.button;
        ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
        int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
        ASSERT_GE(writer, 0);
        dmPlatform::LinuxPollJoysticks();
        ASSERT_TRUE(dmPlatform::GetDeviceState(0, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
        input_event move = { {}, EV_ABS, layout.axis, 1 };
        ASSERT_EQ((ssize_t)sizeof(move), write(writer, &move, sizeof(move)));
        uint8_t hat;
        ASSERT_EQ(1u, dmPlatform::GetJoystickHats(0, 0, &hat, 1));
        EXPECT_EQ(layout.direction, hat);
        if (layout.button >= 0)
        {
            input_event press = { {}, EV_KEY, (uint16_t)layout.button, 1 };
            ASSERT_EQ((ssize_t)sizeof(press), write(writer, &press, sizeof(press)));
            uint8_t button;
            ASSERT_EQ(1u, dmPlatform::GetJoystickButtons(0, 0, &button, 1));
            EXPECT_EQ(1u, button);
        }

        close(writer);
        ASSERT_EQ(0, unlink(g_Fifo));
        dmPlatform::LinuxPollJoysticks();
    }
}

#if defined(DM_TEST_HID)
// A full button array must not turn physical buttons into legacy hat axes or retain them on unplug.
TEST_F(LinuxJoystick, HidLegacyHatWithFullButtonArray)
{
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"))
    {
        SKIP();
    }

    HWindow window = dmPlatform::NewWindow();
    ASSERT_TRUE(window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmHID::HContext context = dmHID::NewContext(dmHID::NewContextParams());
    dmHID::SetWindow(context, window);
    ASSERT_TRUE(dmHID::Init(context));

    g_ButtonCount = 32;
    g_HatOnly = true;
    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    input_event events[] = {
        { {}, EV_KEY, BTN_A + 31, 1 },
        { {}, EV_ABS, ABS_HAT0X, 1 },
        { {}, EV_ABS, ABS_HAT0Y, -1 },
    };
    ASSERT_EQ((ssize_t)sizeof(events), write(writer, events, sizeof(events)));
    dmHID::Update(context);
    dmHID::HGamepad gamepad = dmHID::GetGamepad(context, 0);
    dmHID::GamepadPacket packet;
    EXPECT_TRUE(dmHID::IsGamepadConnected(gamepad));
    EXPECT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));
    EXPECT_EQ(1U << 31, packet.m_Buttons[0]);
    EXPECT_EQ(3U, packet.m_Hat[0]);
    EXPECT_EQ(1.0f, packet.m_Axis[6]);
    EXPECT_EQ(1.0f, packet.m_Axis[7]);

    // With no new events, polling should read the empty FIFO once for the whole HID packet.
    g_DeviceReads = 0;
    dmHID::Update(context);
    EXPECT_EQ(1U, g_DeviceReads);

    // A mapping lookup must use the same sample without advancing the evdev queue.
    char name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
    dmHID::GamepadGuid guid;
    dmHID::GetGamepadDeviceName(context, gamepad, name);
    EXPECT_STREQ("Fixture", name);
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(context, gamepad, &guid));
    EXPECT_EQ(g_DeviceId.vendor, guid.m_Vendor);
    EXPECT_EQ(g_DeviceId.product, guid.m_Product);
    EXPECT_EQ(1U, g_DeviceReads);

    close(writer);
    dmHID::Update(context);
    EXPECT_FALSE(dmHID::IsGamepadConnected(gamepad));
    EXPECT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));
    EXPECT_TRUE(packet.m_GamepadDisconnected);
    EXPECT_EQ(0U, dmHID::GetGamepadAxisCount(gamepad));
    EXPECT_EQ(0U, packet.m_Buttons[0]);
    EXPECT_EQ(0U, packet.m_Hat[0]);
    EXPECT_EQ(0.0f, packet.m_Axis[6]);
    EXPECT_EQ(0.0f, packet.m_Axis[7]);
    dmHID::Final(context);
    dmHID::DeleteContext(context);
    dmPlatform::DeleteWindow(window);
}
#endif

static void CountGamepadEvent(void* data, int, WindowGamepadEvent)
{
    ++*(unsigned*)data;
}

// Deleting the previous callback owner preserves its replacement. Deleting the current owner stops further delivery.
TEST_F(LinuxJoystick, DeleteCallbackOwner)
{
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"))
    {
        SKIP();
    }

    HWindow survivor = dmPlatform::NewWindow();
    HWindow previous = dmPlatform::NewWindow();
    HWindow owner = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, survivor);
    ASSERT_NE((HWindow)0, previous);
    ASSERT_NE((HWindow)0, owner);
    unsigned previous_events = 0, owner_events = 0;
    dmPlatform::SetGamepadEventCallback(previous, CountGamepadEvent, &previous_events);
    dmPlatform::SetGamepadEventCallback(owner, CountGamepadEvent, &owner_events);
    dmPlatform::DeleteWindow(previous);

    ASSERT_EQ(0, mkfifo(g_Fifo, 0600));
    int writer = open(g_Fifo, O_RDWR | O_NONBLOCK);
    ASSERT_GE(writer, 0);
    dmPlatform::PollEvents(survivor);
    EXPECT_TRUE(dmPlatform::GetDeviceState(survivor, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ(0u, previous_events);
    EXPECT_EQ(1u, owner_events);

    dmPlatform::DeleteWindow(owner);
    close(writer);
    dmPlatform::PollEvents(survivor);
    EXPECT_FALSE(dmPlatform::GetDeviceState(survivor, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ(1u, owner_events);
    dmPlatform::DeleteWindow(survivor);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
