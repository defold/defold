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

#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>

namespace dmPlatform
{
    bool Win32HasXInputHidFilter(const wchar_t* path)
    {
        wchar_t instance_id[MAX_DEVICE_ID_LEN + 1] = {};
        DEVPROPTYPE type;
        ULONG size = sizeof(instance_id) - sizeof(wchar_t);
        DEVINST node;
        if (CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type, (PBYTE)instance_id, &size, 0) != CR_SUCCESS ||
            type != DEVPROP_TYPE_STRING || CM_Locate_DevNodeW(&node, instance_id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        {
            return false;
        }

        const DEVPROPKEY* keys[] = { &DEVPKEY_Device_UpperFilters, &DEVPKEY_Device_LowerFilters };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(keys); ++i)
        {
            // Leave room for both terminators even if the driver list omits them.
            wchar_t filters[512] = {};
            size = sizeof(filters) - 2 * sizeof(wchar_t);
            if (CM_Get_DevNode_PropertyW(node, keys[i], &type, (PBYTE)filters, &size, 0) != CR_SUCCESS || type != DEVPROP_TYPE_STRING_LIST)
            {
                continue;
            }

            for (const wchar_t* name = filters; *name; name += wcslen(name) + 1)
            {
                if (_wcsicmp(name, L"xinputhid") == 0)
                {
                    return true;
                }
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
