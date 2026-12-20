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

#include <jc_test/jc_test.h>
#include "../platform_window_win32.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// A software D3D12 queue must get a windowed swap chain sized to the actual Win32 drawable.
TEST(Win32Desktop, DirectX12WindowSwapChain)
{
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
    {
        SKIP();
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    ComPtr<ID3D12CommandQueue> queue;
    ASSERT_TRUE(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));

    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.SampleDesc.Count = 1;

    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    ComPtr<IDXGISwapChain3> chain;
    EXPECT_EQ(E_INVALIDARG, dmPlatform::DirectX12CreateWindowSwapChain(window, factory.Get(), queue.Get(), desc, chain.GetAddressOf()));

    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_Width = 320;
    params.m_Height = 240;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ((HGLRC)0, dmPlatform::GetWindowsHGLRC(window));
    ASSERT_TRUE(SUCCEEDED(dmPlatform::DirectX12CreateWindowSwapChain(window, factory.Get(), queue.Get(), desc, chain.GetAddressOf())));

    DXGI_SWAP_CHAIN_DESC actual = {};
    ASSERT_TRUE(SUCCEEDED(chain->GetDesc(&actual)));
    EXPECT_EQ(dmPlatform::GetWindowsHWND(window), actual.OutputWindow);
    EXPECT_TRUE(actual.Windowed);
    EXPECT_EQ(dmPlatform::GetWindowWidth(window), actual.BufferDesc.Width);
    EXPECT_EQ(dmPlatform::GetWindowHeight(window), actual.BufferDesc.Height);
    EXPECT_EQ(desc.BufferCount, actual.BufferCount);
    chain.Reset();
    dmPlatform::DeleteWindow(window);
}
