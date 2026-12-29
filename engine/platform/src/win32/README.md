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
DirectInput handles other devices by instance GUID, including legacy devices
without HID paths. When XInput cannot load, DirectInput handles all devices.
If a HID driver rejects the path query, discovery checks the Raw Input
interfaces for that model after the scan.

A user and a filter that appear together can belong to different pads.
Discovery checks both newly opened and existing handles before saving a
pairing. Neither a shared vendor and product ID nor XInput user order
identifies an individual DirectInput instance.

Keep working DirectInput handles while ownership is ambiguous. DirectInput
can report both triggers on one axis. A connected handle can also lose
input while XInput keeps delivering samples. A unique replacement inherits
the original slot. When several confirmed aliases cannot be distinguished,
switch them together only when readable users cover the group. Leave
unrelated controllers in their slots. Each discovery pass plans releases,
deferred users and interface reservations together before applying them.
An anonymous user remains provisional while another live handle could own it.
When a filter appears on a timer tick, discovery counts previously filtered
interfaces before displacing a provisional player. A failed enumeration
leaves working slots in place until the retry. Raw Input can confirm an
alias without identifying which XInput user owns it. A newly resolved
device path can narrow the remaining users to one after earlier pairings.
A change in Raw Input counts alone cannot distinguish identical players.

When a complete scan accounts for every XInput interface, an identified
user counts even before it receives a slot. This lets discovery retire a
duplicate of an established player in the same scan. If Raw Input shows
a mixture of ordinary and XInput interfaces for one model and hardware
IDs cover all its XInput interfaces, that group can keep its handles
while a different model recovers a lost input sample.

Discovery checks that a proposed DirectInput fallback can open before
assigning slots. At startup a failed fallback leaves the working XInput
user eligible on the first frame. When all four XInput users have hardware
IDs for other models, a Bluetooth filter alone cannot claim a fifth pad.
It stays on DirectInput until a matching user becomes available. If a
timer discovers the fourth user, discovery rechecks previously filtered
Bluetooth devices once. Hardware ID markers and XUSB classes still take
precedence.

Windows can reuse a user index between polls. A change from one known
hardware ID to another starts a new assignment with the sample already
read for that frame. A confirmed handoff keeps the DirectInput player's
slot. Otherwise the replacement keeps the previous user's slot. Discovery
assigns slots and retires all replaced identities before notifying callbacks.
A callback can queue a fresh scan for other arrivals. All confirmed driver
changes and replacements still publish the sample from this poll.

A one-to-one handoff changes drivers without reconnecting the player.
HID selects the new layout before decoding the first XInput sample.
The game keeps the previous action values and repeat timers. A control
missing from the new mapping returns to zero once. GDC keeps its selected
packet layout and restarts calibration on a driver change so it never
compares the new trigger rest values with the old baseline.

A slot alone does not establish continuity. When another unmarked HID
device or an unresolved path for another model could own an anonymous
user, the match remains provisional.
A provisional match, a group transfer without individual assignments,
or a different controller reusing a slot still uses connection events.

### Controller limitations

A single new XInput user can arrive one timer tick before its Bluetooth
filter. If it matches one readable, unmarked player, discovery waits for
one more check before connecting a second player. Already paired devices
of the same model do not participate in this decision. A filter at that
check lets the user inherit the original slot. Otherwise a separate pad
of the same model waits at most one discovery interval (three seconds).
A later filter can still leave a temporary duplicate. Several simultaneous
arrivals do not establish which player to hold back.

During hotplug, a new XInput user without a hardware ID can also belong
to a live unmarked pad. If opening a second DirectInput device fails,
discovery can wait one interval before exposing the new user. The live
pad keeps its slot and input during that interval.

At startup, Windows can report one XInput user without a hardware ID,
one visible XInput filter and two unmarked HID controllers. Even with
readable paths, the user could belong to a controller whose filter has
yet to appear.
Discovery keeps the DirectInput handles so each pad controls one player.
On an Xbox 360 controller this may leave both triggers on the same axis.
Either trigger works alone, but equal pressure on both cancels out.
The `AnonymousUserBesideTwoHidDevices` test checks ownership with and
without a visible filter on the user's controller.

Two identical controllers can both reject the DirectInput path query. If
Raw Input then reports one XInput interface and one ordinary interface,
Windows cannot tell us which handle belongs to the anonymous XInput user.
This affects four timings. The user can be present at startup or arrive
later, and the filter can appear on a timer tick or a device notification.

If one handle loses input, its player can go silent even while XInput
still returns samples. Assigning that user to the silent slot could make
the working controller drive both players. Keep the user deferred and
retry the paths and Raw Input counts without enumerating the same devices
every tick. Input resumes when DirectInput recovers or the available
paths identify a replacement. The `PathlessPairWithLostInput` test covers
both possible owners in all four timings.

### Recording compatibility

Bob honors driver tags first. For older rows it checks the original device
profile and the surviving physical sources before inferring button order.
A complete capture with centered axes 0 through 3 and triggers on 4 and 5
keeps its stick assignments even when the sticks trade places. On an
unlisted device this requires an exact hardware match.

A whole trigger on axis 5 and axes 0 and 1 are common to both layouts.
If only these axes remain, a skipped right stick gives no reason to reorder
the buttons. An untagged recording then keeps its original button indices
on the exact device. An SDL remap with the same ambiguous sources needs
an explicit driver tag to request SDL button order. The generic XInput
mapping retains the conversion used by the original compiler.

Bob writes the selected layout to the asset. For pre-marker recordings
the HID driver recovers it from the stored row. Both readers use
the same evidence for a split stick. At least one direction must use the
recorded axis. A skipped direction, a button or a hat leaves that evidence
intact. Resolve all four stick axes into their logical directions before
inferring the layout. In a known Xbox recording, both directions of a
centered Z axis can move to either stick. On a shared-trigger SDL profile,
right X on axis 3 and either direction of right Y on axis 4 identify the
right stick even when both triggers move to another stick. Negative travel
on axis 4 also identifies a centered axis after reassignment. Without
enough evidence to distinguish an old recording from an SDL remap, Bob
can restrict a mapping to the recorded device. A different driver may
then use its default mapping.

A button or hat assigned to a trigger conveys no analog range. Source
sign and inversion determine whether an action is active at rest.
Independent fields can change order without changing the
actions, while a later assignment to the same direction overrides the earlier
one. Pre-marker compact bindings retain the destination chosen by the
original Bob compiler after inversion.

### Discovery retries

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
