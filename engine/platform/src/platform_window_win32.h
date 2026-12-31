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

#ifndef DM_PLATFORM_WINDOW_WIN32_H
#define DM_PLATFORM_WINDOW_WIN32_H

#include <Windows.h>

#include "window.hpp"

struct IUnknown;
struct IDXGIFactory;
struct IDXGISwapChain3;
struct DXGI_SWAP_CHAIN_DESC;

namespace dmPlatform
{
    struct Win32JoystickPacket
    {
        const char* m_Name;
        const char* m_Guid;
        // May arrive after the initial mapping GUID has been selected.
        uint32_t    m_XInputHardwareId;
        float       m_Axes[8];
        uint8_t     m_Hats[4];
        uint8_t     m_Buttons[128 + 4 * 4];
        uint8_t     m_AxisCount;
        uint8_t     m_HatCount;
        uint8_t     m_ButtonCount;
        uint8_t     m_PhysicalButtonCount; // Enumerated DirectInput buttons, excluding POV directions
        uint8_t     m_AxisMask;            // Enumerated DirectInput axis usages, in packet order
        uint8_t     m_IsXInput : 1;
        uint8_t     m_InputLost : 1;
    };

    struct Win32JoystickIdentity
    {
        char     m_Manufacturer[128];
        char     m_ProductName[128];
        uint16_t m_Version;
    };

    bool Win32GetRawInputIdentity(uint16_t vendor, uint16_t product, Win32JoystickIdentity* identity);

    // Borrow the last sample until the next poll or joystick query, without reading the driver again.
    const Win32JoystickPacket* GetWin32JoystickPacket(uint32_t index);

    // The adapter selects the buffers and owns the returned swap chain.
    HRESULT DirectX12CreateWindowSwapChain(HWindow window, IDXGIFactory* factory, IUnknown* queue,
                                           const DXGI_SWAP_CHAIN_DESC& params, IDXGISwapChain3** swap_chain);

    HWND  GetWindowsHWND(HWindow window);
    HGLRC GetWindowsHGLRC(HWindow window);
}

#endif // DM_PLATFORM_WINDOW_WIN32_H
