# Windows gamepad compatibility

Use the same database, gamepads file and physical events with each build.
Keep the old Bob and engine together for the reference run. Then load its
binary on the native engine, and finally rebuild it with the new Bob. The
first comparison tests old assets and the second tests project rebuilds.
A difference in an action must be classified even if the controller connects.

| Input | Expected result |
| --- | --- |
| Name-based gamepads | Preserve legacy button and hat order, Y polarity, name matching and dead zones. |
| Compiled database from before layout tags | Honor compiled entries, modifiers and omissions. Use the original row only for missing packet information. |
| Current database | Resolve each source once. Only the last assignment to the same direction wins. Reordering independent directions, removing superseded entries or changing the diagnostic binding text must have no effect. |
| Recorded controller | Preserve source indices, signs and ranges. An unavailable sample is never a press. Save the identity of the controller that completed calibration. |
| Discovery | Preserve player slots and ordered connect and disconnect events. Retrying an incomplete list must eventually stop when the pad is gone. |

Compare named actions, including values, press and release transitions, with
the selected mapping and raw packet. A successful automatic fallback is a
failure when the explicit mapping was compatible. Apply named transforms to
a copy. The native raw packet deliberately preserves sub-dead-zone motion.

## Compare the shipped controls

Run from the root with separate Bob builds and a temporary output directory.
Use the same database with both builders so upstream data edits are excluded.

```sh
input=engine/engine/content/builtins/input
java -cp "$DEV_BOB" com.dynamo.bob.pipeline.GamepadBuilder "$input/gamecontrollerdb.txt" "$input/default.gamepads" "$OUT/dev.gamepadsc" x86_64-win32
java -cp "$BOB" com.dynamo.bob.pipeline.GamepadBuilder "$input/gamecontrollerdb.txt" "$input/default.gamepads" "$OUT/current.gamepadsc" x86_64-win32
java -cp "$BOB" engine/input/src/test/CompareGamepads.java "$OUT/dev.gamepadsc" "$OUT/current.gamepadsc"
```

The reference is the GLFW revision before the native Windows backend.
In the initial 866 rows, 14 physical profiles correct signed trigger halves
to start at zero and the two Stratus Duo XInput profiles correct axis order
and omit the unavailable Guide button. The comparison checks the original
source row and every compiled control, allowing those transformations only.
It does not compare the new layout metadata or simulate a driver.

## Exercise both drivers

Run GamepadBuilderTest and GamepadConverterTest, then use CMake targets
`run_test_joystick_win32`, `run_test_hid_win32_gamepad`,
`run_test_input_win32_gamepad` and `run_test_gdc` on Windows. The native
tests use synthetic input. Verify the descriptor on real hardware before
attributing a simulated layout to a retail device.

Use neutral, light, half, full and released samples. Swap sources, omit
controls, invert axes and reorder independent directions. Confirm that
other controls, raw samples and player slots stay stable. Check reconnect,
temporary loss, same-model aliases and both hardware and Raw Input GUIDs.
A new recording format or an intentional correction to an old ambiguous
row needs an explicit expected trace. Preserve established behavior for
other inputs. Keep uncovered device variants separate from regressions.

## Rebuild the comparison fixtures

The reference build used engine and Bob sources from `dev` at
`37a214c2ec`. The engine sources at merge base `875587f10c` are identical.
Build each revision with its own generated input schema. Use the same
source file below with each Bob. The fixture labels identify separate
projects, including projects with conflicting overrides for the same GUID.

```sh
tests=engine/input/src/test
java -cp "$DEV_BOB" "$tests/CompareGamepads.java" --fixtures "$tests/win32_compatibility.tsv" "$OUT/old"
java -cp "$BOB" "$tests/CompareGamepads.java" --fixtures "$tests/win32_compatibility.tsv" "$OUT/new"
```

Replay the 26 inputs on the matching identity. Repeat `hat` on both
drivers. Also try `generic` on the hardware GUID and `hardware` on the
generic GUID. Only the two cross-identity cases should select automatic
input. For each of the 29 connections verify that the release and
disconnect arrive before a replacement can report input.

| Fixture family | Expected behavior on the native engine |
| --- | --- |
| `guide`, `guide_marked`, `guide_hid`, `guide_swap`, `prev_guide`, `hat` | Preserve A or Y as Guide. A missing Guide source stays unavailable. POV Up remains a raw bit and a hat. It never presses Guide. |
| `marked`, `marked_ver`, `marked_hid`, `marked_hid_ver` | Rebuilding applies the declared convention to the 12-button device. Button 10 on 0289 or 5 on 0287 drives Y. Buttons 6 and 7 drive Back and Start respectively. Firmware does not change the result. |
| `signed_ver`, `sparse` | Keep Y unbound, including when the old source row named b10 and b11 but Bob already compiled the triggers as axes. |
| `shadow`, `clean`, `b_shadow`, `b_clean` | Superseded sources have no effect. Preserve the compiled button in old assets. After rebuilding, B drives A in all four cases. |
| `compact`, `reordered`, `longhand` | Rebuilding makes all spellings agree. RT at 128 drives Up and RT at 128/255. |
| `speed`, `speed_unmarked`, `single`, `single_marked` | A 0.2 radial dead zone suppresses stick drift. Ry at 4096 gives about 0.125 on the rebuilt split trigger. Ry at −4096 gives about 0.4375 on the full trigger. Moving a stick leaves both results unchanged. |
| `yswap`, `generic`, `hardware` | Rebuilding preserves the swap. RT at 128 drives Y at 128/255. Y drives RT at 1. Both return to zero. |

**Legacy limitations.** Old assets keep their compiled addresses and
modifiers. A missing direction or an action overwritten by the old
compiler cannot be recovered reliably. The GLFW reference also scaled
some centered axes to 0.5 at rest and clamped some endpoint triggers to
almost zero at half travel. Rebuild to use the declared source ranges.
For the old `hat` input on five-axis DirectInput, splitting Z intentionally
corrects a false half press. Named motion at either 16-bit midpoint is
neutral. Raw values keep the platform's normalization and stick drift.

**Selection check.** `Win32BuiltinGamepads.CompiledPacketSelection`
exercises exact and fallback eligibility on the whole database without
supplying binding text to the compiled path. The earlier physical reader
is the reference for unconverted controls. The test does not imply that
a retail controller exposes every simulated interface. A physical row
that requires extra buttons stays in device order on DirectInput. A
five-axis mask alone cannot authorize an XInput trigger conversion.
