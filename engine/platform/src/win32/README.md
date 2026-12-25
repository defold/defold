# Windows window backend

`OpenWindow` creates an HWND using a window class with its own device context.
During `WM_NCCREATE`, the window procedure stores the Defold window pointer in
`GWLP_USERDATA`. Later messages can then reach the callbacks and input state for
that particular window. `PollEvents` drains the calling thread's message queue,
so polling one handle also delivers messages for other windows on that thread.
[Window procedure and event loop](window_win32.cpp)

The [Win32 platform context](platform_context.h) owns the window list, display
cache, controller drivers and device listener. The first window initializes
display state. Controller discovery starts on demand. Closing and reopening
an HWND keeps the shared state alive. Deleting the last window releases it
after any active gamepad callbacks have returned.

## Closing a window

`WM_CLOSE` is a request. The player returns zero from its close callback,
finishes the frame, releases graphics resources and then closes the window.
A client that accepts the request can destroy the HWND synchronously while
Windows is still dispatching the message. Code that resumes after a callback
must check that the original HWND still belongs to the same window.

The window runs its pre-close callback once before releasing the HWND.
Graphics adapters can use this callback for work that requires a live native
window, such as waiting for the last Vulkan presentation. A veto leaves the
callback in place for the eventual close.

## Size and graphics

The backend measures the client rectangle for resize callbacks and adjusts the
outer frame when setting a client size. It handles `WM_DPICHANGED` when a window
moves between monitors and uses monitor bounds and DPI when restoring saved
placement. [Window metrics](window_win32.cpp) · [Display queries](window_display.cpp) ·
[Placement](window_placement.cpp)

| Requested API | What the window backend creates |
| --- | --- |
| Desktop OpenGL | WGL context on the window's device context. A helper window is used to load WGL extensions. An optional shared context supports worker uploads. [WGL implementation](window_opengl.cpp) |
| OpenGL ES | An EGL window surface and current ES context through ANGLE. Bundle `libEGL.dll` and its runtime dependencies. Defold also loads `libGLESv2.dll` when the display lacks `EGL_KHR_get_all_proc_addresses`. The optional shared context uses a pbuffer. [EGL implementation](../window_egl.cpp) |
| Vulkan | An HWND and, through the Vulkan variant, a `VkSurfaceKHR` for that HWND. [Vulkan surface](window_vulkan.cpp) |
| DirectX 12 | The [swap chain helper](window_directx12.cpp) binds the adapter's queue to the HWND and keeps Alt+Enter under game control. |
| WebGPU | An HWND that the graphics adapter uses to set up presentation. [Native handles](../platform_window_win32.h) |

## Input and tests

The input handler decodes scan codes, text, and mouse messages. A modal dialog can
take mouse capture before Windows delivers `WM_KILLFOCUS`. The backend defers the
button reset so the focus-loss callback can still read the buttons held when the
window lost focus. [Message handling](window_input.cpp) ·
[Focus dispatch](window_win32.cpp)

[Joystick discovery](window_joystick.cpp) checks XInput users first. It
recognizes their DirectInput interfaces by the `&IG_` hardware ID marker,
the XUSB interface class, or the `xinputhid` [filter driver](joystick_driver.cpp).
These interfaces wait for an XInput user even when its first sample is late.
DirectInput handles other devices by instance GUID, including legacy devices
without HID paths. When XInput cannot load, DirectInput handles all devices.
Two controllers can share vendor and product IDs. If a HID driver rejects
the path query, discovery checks the Raw Input interfaces for that model
after the scan. It opens a DirectInput device only when the XInput aliases
are accounted for. It never pairs individual users and devices by model,
input samples or arrival order.

Device changes trigger discovery. A three-second timer checks vacant XInput
users and retries missing identities. Failed DirectInput opens have separate
retry counts by instance GUID, so one controller cannot cancel another's
retry. An incomplete list and a full set of player slots are retried separately.
A late hardware ID updates HID diagnostics while the active mapping stays
in place. Connected devices keep their slots as other devices come and go.
The [joystick tests](../test/test_joystick_win32.cpp) simulate both drivers.

The [Win32 suite](../test/test_platform_win32.cpp) checks focus, mouse capture,
and event polling with multiple windows. It also checks [DirectX 12 with WARP](../test/test_window_directx12_win32.cpp),
[Vulkan surface creation](../test/test_window_vulkan_win32.cpp), and
[WebGPU windows](../test/test_window_webgpu_win32.cpp). The desktop suite exercises
[ANGLE rendering and shared WGL contexts](../test/test_window_opengl_win32.cpp).

[Platform module](../../README.md)
