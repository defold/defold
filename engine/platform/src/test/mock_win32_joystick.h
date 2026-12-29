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

enum MockDirectLayout
{
    MOCK_DIRECT_JOYSTICK,
    MOCK_DIRECT_XBOX,
    MOCK_DIRECT_PS4,
    MOCK_DIRECT_PS5,
};

// XInput has no user data parameter. Each test resets the shared callback state before opening a window.
struct MockJoystickContext
{
    XINPUT_STATE m_State[XUSER_MAX_COUNT];
    DWORD        m_StateResult[XUSER_MAX_COUNT];
    DWORD        m_MissingIdentityResult;
    uint32_t     m_XInputReads[XUSER_MAX_COUNT];
    uint32_t     m_XInputIdentityReads[XUSER_MAX_COUNT];
    WORD         m_XInputProduct[XUSER_MAX_COUNT];
    WORD         m_XInputVendor;
    BYTE         m_XInputSubType;
    bool         m_Connected[XUSER_MAX_COUNT];
    bool         m_XInputAvailable;
    bool         m_ExtendedAvailable;

    IDirectInput8WVtbl       m_DriverVTable;
    IDirectInputDevice8WVtbl m_DeviceVTable;
    IDirectInput8W           m_DirectInput;
    IDirectInputDevice8W     m_DirectDevices[16];
    const wchar_t*           m_DirectName;
    const wchar_t*           m_DirectPaths[DM_ARRAY_SIZE(m_DirectDevices)];
    DIJOYSTATE2              m_DirectStates[DM_ARRAY_SIZE(m_DirectDevices)];
    GUID                     m_DirectClasses[DM_ARRAY_SIZE(m_DirectDevices)];
    DWORD                    m_DirectDeviceTypes[DM_ARRAY_SIZE(m_DirectDevices)];
    DWORD                    m_DirectProducts[DM_ARRAY_SIZE(m_DirectDevices)];
    HRESULT                  m_PathResults[DM_ARRAY_SIZE(m_DirectDevices)];
    WORD                     m_InstanceGeneration[DM_ARRAY_SIZE(m_DirectDevices)];
    MockDirectLayout         m_DirectLayout;
    HRESULT                  m_DirectStatus;
    HRESULT                  m_DirectRead;
    HRESULT                  m_DirectEnumResult;
    HRESULT                  m_DirectPathResult;
    uint32_t                 m_DirectDeviceCount;
    uint32_t                 m_DirectReads;
    uint32_t                 m_DirectEnumerations;
    uint16_t                 m_OmittedInstances;
    uint16_t                 m_LostDevices;
    uint32_t                 m_CreateAttempts;
    uint32_t                 m_FailCreateAttempt;
    uint32_t                 m_DirectReleases;
    uint32_t                 m_DirectButtonCount;
    uint32_t                 m_DirectHatCount;
    bool                     m_DirectAvailable;
    bool                     m_ReverseDirectOrder;

    const wchar_t* m_XInputHidPath;
    const char*    m_RawIdentityName;
    DWORD          m_RawXInputOnlyProduct;
    uint32_t       m_RawQueryCount;
    uint32_t       m_RawIdentityQueries;
    uint32_t       m_RawIdentityAvailableAt;
    uint16_t       m_RawDeviceMask;
    bool           m_RawQueryFailed;
    bool           m_RawListEmpty;
    bool           m_FilterLookupFailed;
};

static MockJoystickContext g_Mock;

static DWORD WINAPI State(DWORD user, XINPUT_STATE* state)
{
    ++g_Mock.m_XInputReads[user];
    *state = g_Mock.m_State[user];
    return g_Mock.m_Connected[user] ? g_Mock.m_StateResult[user] : ERROR_DEVICE_NOT_CONNECTED;
}

static DWORD WINAPI Capabilities(DWORD user, DWORD, XINPUT_CAPABILITIES* caps)
{
    caps->SubType = g_Mock.m_XInputSubType;
    return g_Mock.m_Connected[user] ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

static DWORD WINAPI Extended(DWORD, DWORD user, DWORD, dmPlatform::Win32XInputCapabilities* caps)
{
    ++g_Mock.m_XInputIdentityReads[user];
    if (!g_Mock.m_XInputProduct[user])
    {
        return g_Mock.m_MissingIdentityResult;
    }

    caps->m_Vendor = g_Mock.m_XInputVendor;
    caps->m_Product = g_Mock.m_XInputProduct[user];
    return ERROR_SUCCESS;
}

static DWORD MockDirectProductId()
{
    if (g_Mock.m_DirectLayout == MOCK_DIRECT_PS4)
    {
        return MAKELONG(0x054c, 0x05c4);
    }

    if (g_Mock.m_DirectLayout == MOCK_DIRECT_PS5)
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
        if (g_Mock.m_FilterLookupFailed)
        {
            return JOYSTICK_INTERFACE_UNKNOWN;
        }

        return g_Mock.m_XInputHidPath && wcscmp(g_Mock.m_XInputHidPath, path) == 0 ? JOYSTICK_INTERFACE_XINPUT : JOYSTICK_INTERFACE_DIRECTINPUT;
    }

    bool Win32GetRawInputInterfaces(DWORD product, Win32RawInputInterfaces* interfaces)
    {
        ++g_Mock.m_RawQueryCount;
        *interfaces = Win32RawInputInterfaces();
        if (g_Mock.m_RawQueryFailed)
        {
            return false;
        }

        if (g_Mock.m_RawListEmpty)
        {
            return true;
        }

        if (g_Mock.m_RawXInputOnlyProduct == product)
        {
            interfaces->m_XInput = 1;
            return true;
        }

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(g_Mock.m_DirectDevices); ++i)
        {
            // A partial Raw Input list may contain a different set of devices than DirectInput.
            if (g_Mock.m_RawDeviceMask ? !(g_Mock.m_RawDeviceMask & (1U << i)) : i >= g_Mock.m_DirectDeviceCount)
            {
                continue;
            }

            if ((g_Mock.m_DirectProducts[i] ? g_Mock.m_DirectProducts[i] : MockDirectProductId()) == product)
            {
                Win32JoystickInterface type = Win32GetJoystickInterfaceType(g_Mock.m_DirectPaths[i]);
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
        ++g_Mock.m_RawIdentityQueries;
        if (!g_Mock.m_RawIdentityAvailableAt || g_Mock.m_RawIdentityQueries < g_Mock.m_RawIdentityAvailableAt)
        {
            return false;
        }

        memcpy(identity->m_ProductName, g_Mock.m_RawIdentityName, strlen(g_Mock.m_RawIdentityName) + 1);
        identity->m_Version = 0x0114;
        return true;
    }

    void Win32OpenJoystickDrivers(HINSTANCE, Win32JoystickDrivers* drivers)
    {
        drivers->m_Direct = g_Mock.m_DirectAvailable ? &g_Mock.m_DirectInput : 0;
        if (g_Mock.m_XInputAvailable)
        {
            drivers->m_State = State;
            drivers->m_Capabilities = Capabilities;
            drivers->m_Extended = g_Mock.m_ExtendedAvailable ? Extended : 0;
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
    if (g_Mock.m_DirectLayout == MOCK_DIRECT_XBOX)
    {
        count = 5;
    }
    else if (g_Mock.m_DirectLayout == MOCK_DIRECT_PS4 || g_Mock.m_DirectLayout == MOCK_DIRECT_PS5)
    {
        count = DM_ARRAY_SIZE(axes);
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        control.guidType = *axes[i];
        callback(&control, data);
    }

    control.dwType = DIDFT_BUTTON;
    for (uint32_t i = 0; i < g_Mock.m_DirectButtonCount; ++i)
    {
        callback(&control, data);
    }

    control.dwType = DIDFT_POV;
    for (uint32_t i = 0; i < g_Mock.m_DirectHatCount; ++i)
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

    HRESULT result = g_Mock.m_PathResults[device - g_Mock.m_DirectDevices];
    if (FAILED(result))
    {
        return result;
    }

    if (FAILED(g_Mock.m_DirectPathResult))
    {
        return g_Mock.m_DirectPathResult;
    }

    DIPROPGUIDANDPATH* path = (DIPROPGUIDANDPATH*)header;
    path->guidClass = g_Mock.m_DirectClasses[device - g_Mock.m_DirectDevices];
    const wchar_t* name = g_Mock.m_DirectPaths[device - g_Mock.m_DirectDevices];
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
    ++g_Mock.m_DirectReleases;
    return 0;
}

static HRESULT STDMETHODCALLTYPE MockGetDeviceState(IDirectInputDevice8W* device, DWORD size, void* data)
{
    ++g_Mock.m_DirectReads;
    if (size != sizeof(DIJOYSTATE2))
    {
        return DIERR_INVALIDPARAM;
    }

    const unsigned index = (unsigned)(device - g_Mock.m_DirectDevices);
    if (g_Mock.m_LostDevices & (1U << index))
    {
        return DIERR_INPUTLOST;
    }

    *(DIJOYSTATE2*)data = g_Mock.m_DirectStates[index];
    return g_Mock.m_DirectRead;
}

static HRESULT STDMETHODCALLTYPE MockCreateDevice(IDirectInput8W*, REFGUID instance, IDirectInputDevice8W** result, IUnknown*)
{
    if (++g_Mock.m_CreateAttempts == g_Mock.m_FailCreateAttempt)
    {
        *result = 0;
        return DIERR_GENERIC;
    }

    *result = &g_Mock.m_DirectDevices[instance.Data1 - 1];
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockEnumDevices(IDirectInput8W*, DWORD, LPDIENUMDEVICESCALLBACKW callback, void* data, DWORD)
{
    ++g_Mock.m_DirectEnumerations;
    if (FAILED(g_Mock.m_DirectEnumResult))
    {
        return g_Mock.m_DirectEnumResult;
    }

    if (g_Mock.m_DirectStatus == DI_OK)
    {
        DIDEVICEINSTANCEW instance = {};
        instance.dwSize = sizeof(instance);
        wcscpy_s(instance.tszInstanceName, g_Mock.m_DirectName);
        if (g_Mock.m_DirectLayout != MOCK_DIRECT_JOYSTICK)
        {
            memcpy(instance.guidProduct.Data4 + 2, "PIDVID", 6);
        }

        for (uint32_t i = 0; i < g_Mock.m_DirectDeviceCount; ++i)
        {
            uint32_t index = g_Mock.m_ReverseDirectOrder ? g_Mock.m_DirectDeviceCount - 1 - i : i;
            if (g_Mock.m_OmittedInstances & (1U << index))
            {
                continue;
            }

            instance.dwDevType = g_Mock.m_DirectDeviceTypes[index];
            instance.guidProduct.Data1 = g_Mock.m_DirectProducts[index] ? g_Mock.m_DirectProducts[index] : MockDirectProductId();
            instance.guidInstance.Data1 = index + 1;
            instance.guidInstance.Data2 = g_Mock.m_InstanceGeneration[index];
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
    return instance.Data1 > g_Mock.m_DirectDeviceCount ? DI_NOTATTACHED : g_Mock.m_DirectStatus;
}

static ULONG STDMETHODCALLTYPE MockReleaseDriver(IDirectInput8W*)
{
    return 0;
}

static void InitMockJoystickContext()
{
    memset(&g_Mock, 0, sizeof(g_Mock));
    g_Mock.m_XInputAvailable = true;
    g_Mock.m_ExtendedAvailable = true;
    g_Mock.m_XInputVendor = 0x045e;
    g_Mock.m_XInputSubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    g_Mock.m_XInputProduct[3] = 0x028e;
    g_Mock.m_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    g_Mock.m_RawIdentityName = "Mock Xbox";

    IDirectInputDevice8WVtbl& device = g_Mock.m_DeviceVTable;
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
    for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Mock.m_DirectDevices); ++i)
    {
        g_Mock.m_DirectDevices[i].lpVtbl = &device;
        g_Mock.m_DirectDeviceTypes[i] = DIDEVTYPE_HID;
        g_Mock.m_DirectPaths[i] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#device";
    }

    IDirectInput8WVtbl& driver = g_Mock.m_DriverVTable;
    driver.CreateDevice = MockCreateDevice;
    driver.EnumDevices = MockEnumDevices;
    driver.GetDeviceStatus = MockGetDeviceStatus;
    driver.Release = MockReleaseDriver;
    g_Mock.m_DirectInput.lpVtbl = &driver;
    g_Mock.m_DirectAvailable = true;
    g_Mock.m_DirectName = L"J";
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_JOYSTICK;
    g_Mock.m_DirectButtonCount = 1;
    g_Mock.m_DirectHatCount = 1;
    g_Mock.m_DirectStates[0].lX = 32767;
    g_Mock.m_DirectStates[0].rgbButtons[0] = 0x80;
    g_Mock.m_DirectStates[0].rgdwPOV[0] = 9000;
}

#endif
