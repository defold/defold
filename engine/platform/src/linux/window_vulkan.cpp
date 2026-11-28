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

#include "window_wayland.h"
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>
#include <X11/Xlib-xcb.h>
#include <dlib/array.h>
#include <dlfcn.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "../platform_window_vulkan.h"

namespace dmPlatform
{
    static PFN_vkGetInstanceProcAddr g_ExplicitLoader;
    static bool g_HasExplicitLoader;

    static xcb_connection_t* GetXcbConnection(Display* display)
    {
        typedef __typeof__(& XGetXCBConnection) GetConnectionFn;
        // Only the XCB surface path needs the Xlib bridge. Keep it loaded while its function is in use.
        static void* library = dlopen("libX11-xcb.so.1", RTLD_LAZY | RTLD_LOCAL);
        static GetConnectionFn get_connection = library ? (GetConnectionFn)dlsym(library, "XGetXCBConnection") : 0;
        return get_connection ? get_connection(display) : 0;
    }

    void VulkanSetLoader(PFN_vkGetInstanceProcAddr get_instance_proc_addr)
    {
        g_ExplicitLoader = get_instance_proc_addr;
        g_HasExplicitLoader = true;
    }

    static PFN_vkGetInstanceProcAddr GetVulkanLoader()
    {
        // A caller can explicitly supply a null loader when its Vulkan runtime is unavailable.
        if (g_HasExplicitLoader)
        {
            return g_ExplicitLoader;
        }

        // Standalone platform clients use the system loader. Keep it loaded while its entry points are in use.
        static void* library = dlopen("libvulkan.so.1", RTLD_LAZY | RTLD_LOCAL);
        static PFN_vkGetInstanceProcAddr loader = library ? (PFN_vkGetInstanceProcAddr)dlsym(library, "vkGetInstanceProcAddr") : 0;
        return loader;
    }

    bool VulkanIsSurfaceUnmapped(HWindow w)
    {
        return w && w->m_Wayland && w->m_Wayland->m_Unmapped;
    }

    static bool HasExtension(const dmArray<VkExtensionProperties>& props, const char* name)
    {
        for (uint32_t i = 0; i < props.Size(); ++i)
        {
            if (!strcmp(props[i].extensionName, name))
            {
                return true;
            }
        }

        return false;
    }

    static const char* SurfaceExtension(Display* x11_display, PFN_vkGetInstanceProcAddr loader)
    {
        PFN_vkEnumerateInstanceExtensionProperties enumerate = (PFN_vkEnumerateInstanceExtensionProperties)loader(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
        if (!enumerate)
        {
            return 0;
        }

        dmArray<VkExtensionProperties> props;
        uint32_t count = 0;
        VkResult result;
        do
        {
            if (enumerate(0, &count, 0) != VK_SUCCESS || !count)
            {
                return 0;
            }

            props.EnsureSize(count);
            result = enumerate(0, &count, props.Begin());
        } while (result == VK_INCOMPLETE);

        if (result != VK_SUCCESS)
        {
            return 0;
        }

        props.SetSize(count);
        if (!HasExtension(props, VK_KHR_SURFACE_EXTENSION_NAME))
        {
            return 0;
        }

        if (!x11_display)
        {
            return HasExtension(props, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME) ? VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME : 0;
        }

        if (HasExtension(props, VK_KHR_XCB_SURFACE_EXTENSION_NAME) && GetXcbConnection(x11_display))
        {
            return VK_KHR_XCB_SURFACE_EXTENSION_NAME;
        }

        return HasExtension(props, VK_KHR_XLIB_SURFACE_EXTENSION_NAME) ? VK_KHR_XLIB_SURFACE_EXTENSION_NAME : 0;
    }

    static const char* ProbeSurfaceExtension(PFN_vkGetInstanceProcAddr loader)
    {
        dmWindow probe = {};
        if (!LinuxConnectX11(&probe))
        {
            // wl_display_connect consumes WAYLAND_SOCKET. Leave that connection for the first game window.
            const char* inherited = getenv("WAYLAND_SOCKET");
            if (inherited)
            {
                char* end;
                long fd = strtol(inherited, &end, 10);
                sockaddr_storage peer;
                socklen_t size = sizeof(peer);
                if (end == inherited || *end || fd < 0 || fd > INT_MAX ||
                    getpeername((int)fd, (sockaddr*)&peer, &size) != 0 || peer.ss_family != AF_UNIX || !LoadWaylandClient())
                {
                    return 0;
                }

                return SurfaceExtension(0, loader);
            }

            if (!LinuxConnectWayland(&probe))
            {
                return 0;
            }
        }

        const char* extension = SurfaceExtension(probe.m_Display, loader);
        probe.m_Ops->m_Disconnect(&probe);
        return extension;
    }

    const char** VulkanGetRequiredInstanceExtensions(uint32_t* count)
    {
        static const char* xcb[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME };
        static const char* xlib[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME };
        static const char* wayland[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME };
        PFN_vkGetInstanceProcAddr loader = GetVulkanLoader();
        if (!loader)
        {
            *count = 0;
            return 0;
        }

        HWindow w = LinuxActiveWindow();
        const char* extension = w ? SurfaceExtension(w->m_Display, loader) : ProbeSurfaceExtension(loader);
        *count = extension ? 2 : 0;
        if (!extension)
        {
            return 0;
        }

        if (!strcmp(extension, wayland[1]))
        {
            return wayland;
        }

        return !strcmp(extension, xcb[1]) ? xcb : xlib;
    }

    VkResult VulkanCreateWindowSurface(VkInstance instance, HWindow w, VkSurfaceKHR* surface)
    {
        if (!surface)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        *surface = VK_NULL_HANDLE;
        if (!instance || !w || !w->m_Open)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PFN_vkGetInstanceProcAddr loader = GetVulkanLoader();
        if (!loader)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        if (w->m_WlDisplay)
        {
            PFN_vkCreateWaylandSurfaceKHR create = (PFN_vkCreateWaylandSurfaceKHR)loader(instance, "vkCreateWaylandSurfaceKHR");
            if (!create)
            {
                return VK_ERROR_EXTENSION_NOT_PRESENT;
            }

            VkWaylandSurfaceCreateInfoKHR info = {};
            info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
            info.display = w->m_WlDisplay;
            info.surface = w->m_Surface;
            return create(instance, &info, 0, surface);
        }

        PFN_vkCreateXcbSurfaceKHR xcb = (PFN_vkCreateXcbSurfaceKHR)loader(instance, "vkCreateXcbSurfaceKHR");
        if (xcb)
        {
            VkXcbSurfaceCreateInfoKHR info = {};
            info.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
            info.connection = GetXcbConnection(w->m_Display);
            info.window = w->m_Xid;
            if (info.connection)
            {
                return xcb(instance, &info, 0, surface);
            }
        }

        PFN_vkCreateXlibSurfaceKHR xlib = (PFN_vkCreateXlibSurfaceKHR)loader(instance, "vkCreateXlibSurfaceKHR");
        if (!xlib)
        {
            return VK_ERROR_EXTENSION_NOT_PRESENT;
        }

        VkXlibSurfaceCreateInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        info.dpy = w->m_Display;
        info.window = w->m_Xid;
        return xlib(instance, &info, 0, surface);
    }

}
