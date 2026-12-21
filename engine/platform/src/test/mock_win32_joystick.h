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
static WORD g_XInputVendor = 0x045e;
static WORD g_XInputProduct[XUSER_MAX_COUNT] = { 0, 0, 0, 0x028e };
static DWORD g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
static bool g_XInputAvailable = true;
static bool g_ExtendedAvailable = true;
static uint32_t g_XInputReads[XUSER_MAX_COUNT];
static uint32_t g_XInputIdentityReads[XUSER_MAX_COUNT];
static IDirectInput8W* g_DirectInput;
static IDirectInputDevice8W g_DirectDevices[16];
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
static uint32_t g_DirectReleases;
static uint32_t g_DirectButtonCount;
static uint32_t g_DirectHatCount;
static DIJOYSTATE2 g_DirectStates[DM_ARRAY_SIZE(g_DirectDevices)];
static const wchar_t* g_DirectPaths[DM_ARRAY_SIZE(g_DirectDevices)];
static HRESULT g_DirectPathResult;
static HRESULT g_PathResults[DM_ARRAY_SIZE(g_DirectDevices)];
static WORD g_InstanceGeneration[DM_ARRAY_SIZE(g_DirectDevices)];
static DWORD g_DirectDeviceTypes[DM_ARRAY_SIZE(g_DirectDevices)];
static DWORD g_DirectProducts[DM_ARRAY_SIZE(g_DirectDevices)];
static GUID g_DirectClasses[DM_ARRAY_SIZE(g_DirectDevices)];
static const wchar_t* g_XInputHidPath;
static DWORD g_RawXInputOnlyProduct;
static bool g_RawQueryFailed;
static bool g_RawListEmpty;
static uint16_t g_RawDeviceMask;
static uint32_t g_RawQueryCount;
static bool g_FilterLookupFailed;
static const char* g_RawIdentityName;
static uint32_t g_RawIdentityQueries;
static uint32_t g_RawIdentityAvailableAt;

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

    caps->m_Vendor = g_XInputVendor;
    caps->m_Product = g_XInputProduct[user];
    return ERROR_SUCCESS;
}

static DWORD MockDirectProductId()
{
    if (g_DirectLayout == MOCK_DIRECT_PS5)
    {
        return MAKELONG(0x054c, 0x0ce6);
    }

    return MAKELONG(0x045e, 0x028e);
}

// Replace the OS drivers at link time. Window notifications, slot allocation and polling are real.
namespace dmPlatform
{
    Win32JoystickInterface Win32GetHidInterfaceType(const wchar_t* path)
    {
        if (g_FilterLookupFailed)
        {
            return JOYSTICK_INTERFACE_UNKNOWN;
        }

        return g_XInputHidPath && wcscmp(g_XInputHidPath, path) == 0 ? JOYSTICK_INTERFACE_XINPUT : JOYSTICK_INTERFACE_DIRECTINPUT;
    }

    bool Win32GetRawInputInterfaces(DWORD product, Win32RawInputInterfaces* interfaces)
    {
        ++g_RawQueryCount;
        *interfaces = Win32RawInputInterfaces();
        if (g_RawQueryFailed)
        {
            return false;
        }

        if (g_RawListEmpty)
        {
            return true;
        }

        if (g_RawXInputOnlyProduct == product)
        {
            interfaces->m_XInput = 1;
            return true;
        }

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(g_DirectDevices); ++i)
        {
            // A partial Raw Input list may contain a different set of devices than DirectInput.
            if (g_RawDeviceMask ? !(g_RawDeviceMask & (1U << i)) : i >= g_DirectDeviceCount)
            {
                continue;
            }

            if ((g_DirectProducts[i] ? g_DirectProducts[i] : MockDirectProductId()) == product)
            {
                Win32JoystickInterface type = Win32GetJoystickInterfaceType(g_DirectPaths[i]);
                if (type == JOYSTICK_INTERFACE_UNKNOWN)
                {
                    return false;
                }

                if (type == JOYSTICK_INTERFACE_XINPUT)
                {
                    ++interfaces->m_XInput;
                }
                else
                {
                    ++interfaces->m_DirectInput;
                }
            }
        }

        return true;
    }

    bool Win32GetRawInputIdentity(uint16_t, uint16_t, Win32JoystickIdentity* identity)
    {
        ++g_RawIdentityQueries;
        if (!g_RawIdentityAvailableAt || g_RawIdentityQueries < g_RawIdentityAvailableAt)
        {
            return false;
        }

        memcpy(identity->m_ProductName, g_RawIdentityName, strlen(g_RawIdentityName) + 1);
        identity->m_Version = 0x0114;
        return true;
    }

    void Win32OpenJoystickDrivers(HINSTANCE, Win32JoystickDrivers* drivers)
    {
        drivers->m_Direct = g_DirectInput;
        if (g_XInputAvailable)
        {
            drivers->m_State = State;
            drivers->m_Capabilities = Capabilities;
            drivers->m_Extended = g_ExtendedAvailable ? Extended : 0;
        }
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

static HRESULT STDMETHODCALLTYPE MockGetProperty(IDirectInputDevice8W* device, REFGUID property, LPDIPROPHEADER header)
{
    if (&property != &DIPROP_GUIDANDPATH || header->dwSize != sizeof(DIPROPGUIDANDPATH) ||
        header->dwHeaderSize != sizeof(*header) || header->dwHow != DIPH_DEVICE || header->dwObj)
    {
        return DIERR_INVALIDPARAM;
    }

    HRESULT result = g_PathResults[device - g_DirectDevices];
    if (FAILED(result))
    {
        return result;
    }

    if (FAILED(g_DirectPathResult))
    {
        return g_DirectPathResult;
    }

    DIPROPGUIDANDPATH* path = (DIPROPGUIDANDPATH*)header;
    path->guidClass = g_DirectClasses[device - g_DirectDevices];
    const wchar_t* name = g_DirectPaths[device - g_DirectDevices];
    size_t length = wcslen(name) + 1;
    if (length > DM_ARRAY_SIZE(path->wszPath))
    {
        return DIERR_INVALIDPARAM;
    }

    memcpy(path->wszPath, name, length * sizeof(wchar_t));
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
    ++g_DirectReleases;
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
            instance.dwDevType = g_DirectDeviceTypes[index];
            instance.guidProduct.Data1 = g_DirectProducts[index] ? g_DirectProducts[index] : MockDirectProductId();
            instance.guidInstance.Data1 = index + 1;
            instance.guidInstance.Data2 = g_InstanceGeneration[index];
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
    device.GetProperty = MockGetProperty;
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
        g_DirectProducts[i] = 0;
        g_InstanceGeneration[i] = 0;
        g_PathResults[i] = DI_OK;
        g_DirectDeviceTypes[i] = DIDEVTYPE_HID;
        g_DirectClasses[i] = GUID();
        g_DirectPaths[i] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#device";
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
    g_DirectReleases = 0;
    g_DirectPathResult = DI_OK;
    g_XInputHidPath = 0;
    g_RawXInputOnlyProduct = 0;
    g_RawQueryFailed = false;
    g_RawListEmpty = false;
    g_RawDeviceMask = 0;
    g_RawQueryCount = 0;
    g_FilterLookupFailed = false;
    g_RawIdentityName = "Mock Xbox";
    g_RawIdentityQueries = 0;
    g_XInputVendor = 0x045e;
    g_RawIdentityAvailableAt = 0;
    g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    g_XInputAvailable = true;
    g_DirectButtonCount = 1;
    g_DirectHatCount = 1;
    g_DirectStates[0].lX = 32767;
    g_DirectStates[0].rgbButtons[0] = 0x80;
    g_DirectStates[0].rgdwPOV[0] = 9000;
}

#endif
