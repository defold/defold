# SDL Game Controller Database

`gamecontrollerdb.txt` provides Defold's built-in controller mappings from the [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) project.

## Origin

- **Source**: https://github.com/mdqinc/SDL_GameControllerDB
- **Format**: SDL 2.0.16 gamecontrollerdb.txt format

## License

Copyright (C) 1997-2013 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied warranty.
In no event will the authors be held liable for any damages arising from the
use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would
   be appreciated but is not required.

2. Altered source versions must be plainly marked as such, and must not
   be misrepresented as being the original software.

3. This notice may not be removed or altered from any source distribution.

## Usage

Defold compiles the mappings for the target platform into the game's
`.gamepadsc` resource at build time.

The file format is:
```
GUID,Name,mappings,platform:PlatformName,
```

Where:
- `GUID` is the 32-character SDL controller GUID
- `Name` is the controller name
- `mappings` are SDL-style button/axis/hat mappings
- `platform` filters mappings for specific platforms

### Windows controller layouts

Bob uses the built-in Windows profile for the controller GUID to interpret
edited SDL rows. The compiled mapping stores the packet layout so that
swapping or skipping controls preserves the other bindings.

For profiles that define shared Z, `+a2` and `-a2` always mean LT and RT
in unmarked rows. Other SDL XInput profiles, including the generic
`xinput` GUID, accept both recording formats. A whole `a2` or any `a5`
binding selects independent triggers. Otherwise the signed halves of
`a2` select LT and RT. Use `defold:xinput,` to select independent axes
explicitly, including for a single signed half of LT.

Older Windows `gdc` recordings and SDL Raw Input exports can use the same
USB controller GUID ending in `7200`. Both put the sticks on `a0` through
`a3` and triggers on `a4` and `a5`. Their button numbers differ.

| Source | Back / Start | Stick clicks | Shoulders |
| --- | --- | --- | --- |
| Older `gdc` (unmarked) or `defold:xinput-hid,` | `b4` / `b5` | `b6` / `b7` | `b8` / `b9` |
| SDL Raw Input (`defold:rawinput,`) | `b6` / `b7` | `b8` / `b9` | `b4` / `b5` |

Keep existing `gdc` recordings unchanged. When copying an SDL Raw Input
export into a project, add `defold:rawinput,` to the row. The GUID and
`crc` identify the device and cannot establish the button order.

```text
0300938d5e040000ea02000000007200,Xbox One S Controller,back:b6,leftshoulder:b4,lefttrigger:a4,defold:rawinput,platform:Windows,
```

Windows recordings from `gdc` identify their source before `platform:Windows,`.
Keep this field when editing a recording.

- `defold:xinput-hid,` uses Defold's XInput packet. The sticks use axes
  `a0` through `a3` and the triggers use `a4` and `a5`.
- `defold:directinput,` uses the physical DirectInput indices. A sign on
  an axis selects one half of its range.
- `defold:hid,` is the older recording format shared by both drivers.

When Windows cannot supply hardware IDs, the XInput GUID contains a
device subtype. The generic gamepad (`01`) keeps its SDL profile. Older
`gdc` recordings for other subtypes, including wheels (`02`), use HID
button order even when they omit one or both triggers.

Older recordings and custom SDL rows can use the same GUID and indices
with different meanings. To specify SDL XInput order explicitly, add
`defold:xinput,`. The sticks use `a0`, `a1`, `a3` and `a4`. Independent
triggers use `a2` and `a5`.

Older Xbox profiles can describe triggers and shoulders using button
numbers. Bob reads those numbers from the original profile even when the
project omits both triggers or both shoulders. Use `defold:xinput,` for
a custom row that uses standard SDL button numbers with the same GUID.

For example, this row assigns the physical right trigger to Y and the
physical Y button to the right trigger. The trigger keeps its analog range.

```text
030000005e040000fd02000000000000,Custom Xbox,y:a5,righttrigger:b3,defold:xinput,platform:Windows,
```

These fields affect named controls only. `GAMEPAD_RAW` still exposes the
original device packet.

### Compatibility with older Windows recordings

Bob matches the full GUID first, then tries omitting the CRC, the USB
version and finally both. Driver-specific identities stay separate.
A direction can be assigned more than once. Its last binding wins.
For example, `lefty:-a2,lefty:+a1` and `-lefty:-a2,+lefty:+a1` bind
the same two directions. Reordering those assignments is safe.

The compiled packet determines which sources are available. XInput
can deliver A to the Guide action with `guide:b0`, even though the
Guide button itself is unavailable. A POV direction appended after
ten DirectInput buttons remains a hat on a mapped XInput packet.

For an unmarked row Bob uses the original device profile when available.
An unknown physical mapping that requires dedicated trigger axes or
extra buttons keeps DirectInput order. Use the driver-specific markers
above for custom XInput mappings or when an older `defold:hid` recording
could describe either packet. Rebuild the project to update the ranges
and button order stored by earlier versions of Bob.
