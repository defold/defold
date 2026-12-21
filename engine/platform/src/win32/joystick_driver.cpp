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

#include "joystick_driver.h"

#include <dlib/array.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>

namespace dmPlatform
{
    Win32JoystickInterface Win32GetHidInterfaceType(const wchar_t* path)
    {
        wchar_t instance_id[MAX_DEVICE_ID_LEN + 1] = {};
        DEVPROPTYPE type;
        ULONG size = sizeof(instance_id) - sizeof(wchar_t);
        DEVINST node;
        if (CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type, (PBYTE)instance_id, &size, 0) != CR_SUCCESS ||
            type != DEVPROP_TYPE_STRING || CM_Locate_DevNodeW(&node, instance_id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        {
            return JOYSTICK_INTERFACE_UNKNOWN;
        }

        Win32JoystickInterface result = JOYSTICK_INTERFACE_DIRECTINPUT;
        const DEVPROPKEY* keys[] = { &DEVPKEY_Device_UpperFilters, &DEVPKEY_Device_LowerFilters };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(keys); ++i)
        {
            // Leave room for both terminators even if the driver list omits them.
            wchar_t buffer[512] = {};
            wchar_t* filters = buffer;
            size = sizeof(buffer) - 2 * sizeof(wchar_t);
            CONFIGRET status = CM_Get_DevNode_PropertyW(node, keys[i], &type, (PBYTE)filters, &size, 0);
            dmArray<wchar_t> long_list;
            if (status == CR_BUFFER_SMALL)
            {
                long_list.SetCapacity(size / sizeof(wchar_t) + 2);
                filters = long_list.Begin();
                memset(filters, 0, long_list.Capacity() * sizeof(wchar_t));
                status = CM_Get_DevNode_PropertyW(node, keys[i], &type, (PBYTE)filters, &size, 0);
            }

            if (status == CR_NO_SUCH_VALUE)
            {
                // Both filter lists are optional.
                continue;
            }

            if (status != CR_SUCCESS || type != DEVPROP_TYPE_STRING_LIST)
            {
                // The other list can still confirm XInput.
                result = JOYSTICK_INTERFACE_UNKNOWN;
                continue;
            }

            for (const wchar_t* name = filters; *name; name += wcslen(name) + 1)
            {
                if (_wcsicmp(name, L"xinputhid") == 0)
                {
                    return JOYSTICK_INTERFACE_XINPUT;
                }
            }
        }

        return result;
    }

    typedef BOOLEAN (WINAPI* HidDGetStringFn)(HANDLE device, PVOID buffer, ULONG buffer_length);

    static struct Win32GamepadDriverContext
    {
        HidDGetStringFn m_HidDGetManufacturerString;
        HidDGetStringFn m_HidDGetProductString;
        uint8_t         m_HidFunctionsResolved : 1;
    } g_Win32GamepadDriverContext;

    static void ConvertWideStringToUTF8(const wchar_t* source, char* destination, uint32_t destination_size)
    {
        if (!WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, destination_size, 0, 0))
        {
            destination[0] = 0;
        }
    }

    static void ResolveHidFunctions()
    {
        Win32GamepadDriverContext& driver = g_Win32GamepadDriverContext;
        if (driver.m_HidFunctionsResolved)
        {
            return;
        }

        driver.m_HidFunctionsResolved = true;
        HMODULE hid_module = LoadLibraryW(L"hid.dll");
        if (!hid_module)
        {
            return;
        }

        driver.m_HidDGetManufacturerString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetManufacturerString");
        driver.m_HidDGetProductString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetProductString");
    }

    static bool GetRawInputInfo(const RAWINPUTDEVICELIST& device, RID_DEVICE_INFO& info)
    {
        info.cbSize = sizeof(info);
        UINT size = sizeof(info);
        return GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICEINFO, &info, &size) != (UINT) -1;
    }

    static bool GetRawInputPath(HANDLE device, wchar_t* path, UINT size)
    {
        return GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, path, &size) != (UINT) -1 && path[0];
    }

    static Win32JoystickInterface GetRawInputInterface(HANDLE handle)
    {
        wchar_t path[1024] = {};
        return GetRawInputPath(handle, path, DM_ARRAY_SIZE(path) - 1) ? Win32GetJoystickInterfaceType(path) : JOYSTICK_INTERFACE_UNKNOWN;
    }

    // Only needed for HID drivers that reject DIPROP_GUIDANDPATH. An incomplete list cannot
    // distinguish an XInput alias from a separate controller of the same model.
    bool Win32GetRawInputInterfaces(DWORD product, Win32RawInputInterfaces* interfaces)
    {
        dmArray<RAWINPUTDEVICELIST> devices;
        if (!Win32GetRawInputDevices(devices, GetRawInputDeviceList))
        {
            return false;
        }

        *interfaces = Win32RawInputInterfaces();
        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            if (devices[i].dwType != RIM_TYPEHID)
            {
                continue;
            }

            RID_DEVICE_INFO info = {};
            if (!GetRawInputInfo(devices[i], info))
            {
                return false;
            }

            // Ignore keyboard, mouse and vendor collections on composite controllers.
            bool controller = info.hid.usUsagePage == 1 && (info.hid.usUsage == 4 || info.hid.usUsage == 5 || info.hid.usUsage == 8);
            bool flight_stick = info.hid.usUsagePage == 2 && info.hid.usUsage == 0x20;
            if (MAKELONG(info.hid.dwVendorId, info.hid.dwProductId) != product || (!controller && !flight_stick))
            {
                continue;
            }

            Win32JoystickInterface type = GetRawInputInterface(devices[i].hDevice);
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

        return true;
    }

    bool Win32GetRawInputIdentity(uint16_t vendor, uint16_t product, Win32JoystickIdentity* identity)
    {
        ResolveHidFunctions();
        const Win32GamepadDriverContext& driver = g_Win32GamepadDriverContext;
        dmArray<RAWINPUTDEVICELIST> devices;
        if (!driver.m_HidDGetManufacturerString || !driver.m_HidDGetProductString || !Win32GetRawInputDevices(devices, GetRawInputDeviceList))
        {
            return false;
        }

        identity->m_ProductName[0] = 0;
        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            RID_DEVICE_INFO device_info = {};
            if (devices[i].dwType != RIM_TYPEHID || !GetRawInputInfo(devices[i], device_info) ||
                device_info.hid.dwVendorId != vendor || device_info.hid.dwProductId != product ||
                device_info.hid.usUsagePage != 0x01 || device_info.hid.usUsage != 0x05)
            {
                continue;
            }

            wchar_t device_path[1024] = {};
            // Only IG_ devices used Raw Input GUIDs with GLFW. Bluetooth filter detection
            // must not change the hardware GUID used by existing recordings.
            if (!GetRawInputPath(devices[i].hDevice, device_path, DM_ARRAY_SIZE(device_path) - 1) || !Win32IsXInputHardwarePath(device_path))
            {
                continue;
            }

            HANDLE device = CreateFileW(device_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        0, OPEN_EXISTING, 0, 0);
            if (device == INVALID_HANDLE_VALUE)
            {
                continue;
            }

            identity->m_Manufacturer[0] = 0;
            wchar_t wide_string[128] = {};
            if (driver.m_HidDGetManufacturerString(device, wide_string, sizeof(wide_string)))
            {
                ConvertWideStringToUTF8(wide_string, identity->m_Manufacturer, sizeof(identity->m_Manufacturer));
            }

            wide_string[0] = 0;
            if (driver.m_HidDGetProductString(device, wide_string, sizeof(wide_string)))
            {
                ConvertWideStringToUTF8(wide_string, identity->m_ProductName, sizeof(identity->m_ProductName));
            }

            CloseHandle(device);
            identity->m_Version = (uint16_t) device_info.hid.dwVersionNumber;
            if (identity->m_ProductName[0])
            {
                return true;
            }
        }

        return false;
    }

    void Win32OpenJoystickDrivers(HINSTANCE instance, Win32JoystickDrivers* drivers)
    {
        static const wchar_t* libraries[] = { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll", L"xinput1_2.dll", L"xinput1_1.dll" };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(libraries); ++i)
        {
            HMODULE dll = LoadLibraryExW(libraries[i], 0, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll)
            {
                continue;
            }

            drivers->m_State = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))::GetProcAddress(dll, "XInputGetState");
            drivers->m_Capabilities = (DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*))::GetProcAddress(dll, "XInputGetCapabilities");
            if (drivers->m_State && drivers->m_Capabilities)
            {
                // Only XInput 1.4 supplies the optional hardware identity by ordinal.
                if (i == 0)
                {
                    drivers->m_Extended = (DWORD(WINAPI*)(DWORD, DWORD, DWORD, Win32XInputCapabilities*))::GetProcAddress(dll, MAKEINTRESOURCEA(108));
                }

                drivers->m_XInput = dll;
                break;
            }

            drivers->m_State = 0;
            FreeLibrary(dll);
        }

        DirectInput8Create(instance, DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&drivers->m_Direct, 0);
    }

}
