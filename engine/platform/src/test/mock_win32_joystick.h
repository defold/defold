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

#ifndef DM_TEST_MOCK_WIN32_JOYSTICK_H
#define DM_TEST_MOCK_WIN32_JOYSTICK_H

#define CINTERFACE
#include "../win32/joystick_driver.h"

static bool g_Connected[XUSER_MAX_COUNT];
static XINPUT_STATE g_State[XUSER_MAX_COUNT];
static DWORD g_StateResult[XUSER_MAX_COUNT];
static WORD g_XInputProduct[XUSER_MAX_COUNT] = { 0, 0, 0, 0x028e };
static bool g_ExtendedAvailable = true;
static DWORD g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
static uint32_t g_XInputReads[XUSER_MAX_COUNT];
static uint32_t g_XInputIdentityReads[XUSER_MAX_COUNT];
static IDirectInput8W* g_DirectInput;
static IDirectInputDevice8W g_DirectDevices[16];
static WORD g_DirectProducts[16] = { 0x028e, 0x028e };
static uint32_t g_DirectDeviceCount;
static bool g_ReverseDirectOrder;
enum MockDirectLayout
{
    MOCK_DIRECT_JOYSTICK,
    MOCK_DIRECT_XBOX,
    MOCK_DIRECT_PS5,
};
static MockDirectLayout g_DirectLayout;
static HRESULT g_DirectStatus, g_DirectRead, g_DirectEnumResult;
static uint32_t g_DirectReads;
static uint32_t g_DirectEnumerations;
static uint32_t g_CreateAttempts;
static uint32_t g_FailCreateAttempt;
static uint32_t g_DirectButtonCount;
static uint32_t g_DirectHatCount;
static DIJOYSTATE2 g_DirectStates[DM_ARRAY_SIZE(g_DirectDevices)];
static UINT g_RawInputDeviceCount;
static UINT g_FirstRawInputDevice;
static UINT g_RawInputListReads;
static bool g_SecondDeviceIsXInput;

static DWORD WINAPI State(DWORD user, XINPUT_STATE* state)
{
    ++g_XInputReads[user];
    *state = g_State[user];
    return g_Connected[user] ? g_StateResult[user] : ERROR_DEVICE_NOT_CONNECTED;
}

static DWORD WINAPI Capabilities(DWORD user, DWORD, XINPUT_CAPABILITIES* caps)
{
    caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    return g_Connected[user] ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

static DWORD WINAPI Extended(DWORD, DWORD user, DWORD, dmPlatform::Win32XInputCapabilities* caps)
{
    ++g_XInputIdentityReads[user];
    if (!g_XInputProduct[user])
    {
        return g_MissingIdentityResult;
    }

    caps->m_Vendor = 0x045e;
    caps->m_Product = g_XInputProduct[user];
    return ERROR_SUCCESS;
}

static UINT WINAPI MockGetRawInputDeviceList(PRAWINPUTDEVICELIST devices, PUINT count, UINT)
{
    if (!devices)
    {
        *count = g_RawInputDeviceCount;
        return 0;
    }

    // The XInput device arrives after the caller counted only the mouse.
    ++g_RawInputListReads;
    if (*count < 2)
    {
        *count = g_RawInputDeviceCount = 2;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }

    devices[0].dwType = RIM_TYPEMOUSE;
    for (UINT i = 1; i < g_RawInputDeviceCount; ++i)
    {
        devices[i].dwType = RIM_TYPEHID;
        devices[i].hDevice = &g_DirectDevices[g_FirstRawInputDevice + i - 1];
    }

    return g_RawInputDeviceCount;
}

static DWORD MockDirectProductId(uint32_t index)
{
    if (g_DirectLayout == MOCK_DIRECT_PS5)
    {
        return MAKELONG(0x054c, 0x0ce6);
    }

    return MAKELONG(0x045e, g_DirectProducts[index]);
}

static UINT WINAPI MockGetRawInputDeviceInfo(HANDLE device, UINT command, LPVOID data, PUINT size)
{
    if (command == RIDI_DEVICEINFO && *size >= sizeof(RID_DEVICE_INFO))
    {
        RID_DEVICE_INFO* info = (RID_DEVICE_INFO*)data;
        DWORD product = MockDirectProductId((uint32_t)((IDirectInputDevice8W*)device - g_DirectDevices));
        info->hid.dwVendorId = LOWORD(product);
        info->hid.dwProductId = HIWORD(product);
        return sizeof(*info);
    }

    wchar_t path[] = L"IG_00";
    if (device == &g_DirectDevices[1])
    {
        path[4] = L'1';
        if (!g_SecondDeviceIsXInput)
        {
            path[0] = L'M';
            path[1] = L'I';
        }
    }

    if (command == RIDI_DEVICENAME && *size >= sizeof(path) / sizeof(path[0]))
    {
        memcpy(data, path, sizeof(path));
        return sizeof(path) / sizeof(path[0]) - 1;
    }

    return (UINT)-1;
}

// Replace the OS drivers at link time. Window notifications, slot allocation and polling are real.
namespace dmPlatform
{
    void Win32OpenJoystickDrivers(HINSTANCE, Win32JoystickDrivers* drivers)
    {
        drivers->m_Direct = g_DirectInput;
        drivers->m_State = State;
        drivers->m_Capabilities = Capabilities;
        drivers->m_Extended = g_ExtendedAvailable ? Extended : 0;
        drivers->m_GetRawInputDeviceList = MockGetRawInputDeviceList;
        drivers->m_GetRawInputDeviceInfo = MockGetRawInputDeviceInfo;
    }

}

static HRESULT STDMETHODCALLTYPE MockSetDataFormat(IDirectInputDevice8W*, LPCDIDATAFORMAT)
{
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockSetCooperativeLevel(IDirectInputDevice8W*, HWND, DWORD)
{
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockEnumObjects(IDirectInputDevice8W*, LPDIENUMDEVICEOBJECTSCALLBACKW callback, void* data, DWORD)
{
    DIDEVICEOBJECTINSTANCEW control = {};
    control.dwType = DIDFT_ABSAXIS;
    const GUID* axes[] = { &GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis };
    uint32_t count = 1;
    if (g_DirectLayout == MOCK_DIRECT_XBOX)
    {
        count = 5;
    }
    else if (g_DirectLayout == MOCK_DIRECT_PS5)
    {
        count = DM_ARRAY_SIZE(axes);
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        control.guidType = *axes[i];
        callback(&control, data);
    }

    control.dwType = DIDFT_BUTTON;
    for (uint32_t i = 0; i < g_DirectButtonCount; ++i)
    {
        callback(&control, data);
    }

    control.dwType = DIDFT_POV;
    for (uint32_t i = 0; i < g_DirectHatCount; ++i)
    {
        callback(&control, data);
    }

    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockSetProperty(IDirectInputDevice8W*, REFGUID, LPCDIPROPHEADER)
{
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockDeviceReady(IDirectInputDevice8W*)
{
    return DI_OK;
}

static ULONG STDMETHODCALLTYPE MockReleaseDevice(IDirectInputDevice8W*)
{
    return 0;
}

static HRESULT STDMETHODCALLTYPE MockGetDeviceState(IDirectInputDevice8W* device, DWORD size, void* data)
{
    ++g_DirectReads;
    if (size != sizeof(DIJOYSTATE2))
    {
        return DIERR_INVALIDPARAM;
    }

    *(DIJOYSTATE2*)data = g_DirectStates[device - g_DirectDevices];
    return g_DirectRead;
}

static HRESULT STDMETHODCALLTYPE MockCreateDevice(IDirectInput8W*, REFGUID instance, IDirectInputDevice8W** result, IUnknown*)
{
    if (++g_CreateAttempts == g_FailCreateAttempt)
    {
        *result = 0;
        return DIERR_GENERIC;
    }

    *result = &g_DirectDevices[instance.Data1 - 1];
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockEnumDevices(IDirectInput8W*, DWORD, LPDIENUMDEVICESCALLBACKW callback, void* data, DWORD)
{
    ++g_DirectEnumerations;
    if (FAILED(g_DirectEnumResult))
    {
        return g_DirectEnumResult;
    }

    if (g_DirectStatus == DI_OK)
    {
        DIDEVICEINSTANCEW instance = {};
        instance.dwSize = sizeof(instance);
        instance.tszInstanceName[0] = L'J';
        if (g_DirectLayout != MOCK_DIRECT_JOYSTICK)
        {
            memcpy(instance.guidProduct.Data4 + 2, "PIDVID", 6);
        }

        for (uint32_t i = 0; i < g_DirectDeviceCount; ++i)
        {
            uint32_t index = g_ReverseDirectOrder ? g_DirectDeviceCount - 1 - i : i;
            instance.guidProduct.Data1 = MockDirectProductId(index);
            instance.guidInstance.Data1 = index + 1;
            if (callback(&instance, data) == DIENUM_STOP)
            {
                break;
            }
        }
    }

    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockGetDeviceStatus(IDirectInput8W*, REFGUID instance)
{
    return instance.Data1 > g_DirectDeviceCount ? DI_NOTATTACHED : g_DirectStatus;
}

static ULONG STDMETHODCALLTYPE MockReleaseDriver(IDirectInput8W*)
{
    return 0;
}

static void InitMockDirectInput()
{
    static IDirectInputDevice8WVtbl device = {};
    device.SetDataFormat = MockSetDataFormat;
    device.SetCooperativeLevel = MockSetCooperativeLevel;
    device.EnumObjects = MockEnumObjects;
    device.SetProperty = MockSetProperty;
    device.Acquire = MockDeviceReady;
    device.Unacquire = MockDeviceReady;
    device.Poll = MockDeviceReady;
    device.Release = MockReleaseDevice;
    device.GetDeviceState = MockGetDeviceState;
    for (unsigned i = 0; i < DM_ARRAY_SIZE(g_DirectDevices); ++i)
    {
        g_DirectDevices[i].lpVtbl = &device;
        g_DirectStates[i] = DIJOYSTATE2();
    }

    g_DirectDeviceCount = 1;
    g_ReverseDirectOrder = false;
    g_DirectLayout = MOCK_DIRECT_JOYSTICK;
    static IDirectInput8WVtbl driver = {};
    driver.CreateDevice = MockCreateDevice;
    driver.EnumDevices = MockEnumDevices;
    driver.GetDeviceStatus = MockGetDeviceStatus;
    driver.Release = MockReleaseDriver;
    static IDirectInput8W direct = { &driver };
    g_DirectInput = &direct;
    g_DirectRead = g_DirectStatus = g_DirectEnumResult = DI_OK;
    g_DirectReads = 0;
    g_DirectEnumerations = 0;
    g_CreateAttempts = 0;
    g_FailCreateAttempt = 0;
    g_FirstRawInputDevice = 0;
    g_RawInputListReads = 0;
    g_SecondDeviceIsXInput = true;
    g_DirectButtonCount = 1;
    g_DirectHatCount = 1;
    g_DirectStates[0].lX = 32767;
    g_DirectStates[0].rgbButtons[0] = 0x80;
    g_DirectStates[0].rgdwPOV[0] = 9000;
}

#endif
