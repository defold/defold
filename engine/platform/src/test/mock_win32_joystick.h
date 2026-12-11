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
static IDirectInput8W* g_DirectInput;
static IDirectInputDevice8W g_DirectDevice;
static HRESULT g_DirectStatus, g_DirectRead;
static uint32_t g_DirectReads;

static DWORD WINAPI State(DWORD user, XINPUT_STATE* state)
{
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
    if (user != 3)
    {
        return ERROR_NOT_SUPPORTED;
    }

    caps->m_Vendor = 0x045e;
    caps->m_Product = 0x028e;
    return ERROR_SUCCESS;
}

// Replace the OS drivers at link time. Window notifications, slot allocation and polling are real.
namespace dmPlatform
{
    void Win32OpenJoystickDrivers(HINSTANCE, Win32JoystickDrivers* drivers)
    {
        if (g_DirectInput)
        {
            drivers->m_Direct = g_DirectInput;
            return;
        }

        drivers->m_State = State;
        drivers->m_Capabilities = Capabilities;
        drivers->m_Extended = Extended;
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
    control.guidType = GUID_XAxis;
    callback(&control, data);
    control.dwType = DIDFT_BUTTON;
    callback(&control, data);
    control.dwType = DIDFT_POV;
    callback(&control, data);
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

static HRESULT STDMETHODCALLTYPE MockGetDeviceState(IDirectInputDevice8W*, DWORD size, void* data)
{
    ++g_DirectReads;
    memset(data, 0, size);
    DIJOYSTATE2* state = (DIJOYSTATE2*)data;
    state->lX = 32767;
    state->rgbButtons[0] = 0x80;
    state->rgdwPOV[0] = 9000;
    return g_DirectRead;
}

static HRESULT STDMETHODCALLTYPE MockCreateDevice(IDirectInput8W*, REFGUID, IDirectInputDevice8W** result, IUnknown*)
{
    *result = &g_DirectDevice;
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockEnumDevices(IDirectInput8W*, DWORD, LPDIENUMDEVICESCALLBACKW callback, void* data, DWORD)
{
    if (g_DirectStatus == DI_OK)
    {
        DIDEVICEINSTANCEW instance = {};
        instance.dwSize = sizeof(instance);
        instance.tszInstanceName[0] = L'J';
        callback(&instance, data);
    }

    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MockGetDeviceStatus(IDirectInput8W*, REFGUID)
{
    return g_DirectStatus;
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
    g_DirectDevice.lpVtbl = &device;
    static IDirectInput8WVtbl driver = {};
    driver.CreateDevice = MockCreateDevice;
    driver.EnumDevices = MockEnumDevices;
    driver.GetDeviceStatus = MockGetDeviceStatus;
    driver.Release = MockReleaseDriver;
    static IDirectInput8W direct = { &driver };
    g_DirectInput = &direct;
    g_DirectRead = g_DirectStatus = DI_OK;
    g_DirectReads = 0;
}

#endif
