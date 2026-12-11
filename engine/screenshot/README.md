# Native screenshots

Desktop debug engines can capture the game window or a 2D render target as a PNG file or raw RGBA8 pixels, including during a video recording. In the app manifest, **Exclude Screenshots** removes this feature independently of **Exclude Record**. The CMake equivalent is `-DDEFOLD_DISABLE_FEATURES=screenshot`. Release, headless, mobile and web engines omit the screenshot libraries by default.

## Lua

```lua
if recorder and recorder.screenshot then
    local ok, err = recorder.screenshot({
        path = sys.get_save_file("my_game", "frame.png"),
        after_frames = 0,
    }, function(self, event, result)
        if event == recorder.EVENT_SCREENSHOT_READY then
            print(result.path, result.width, result.height)
        else
            print(result.error)
        end
    end)
    if not ok then print(err) end
end
```

Set `path` to save a PNG. The parent directory must exist. The capture replaces an existing file only after the worker finishes writing the PNG.

Omit `path` to receive a Lua-owned buffer with the same layout as `image.load_buffer()`. Each pixel is one element of the `data` stream with four `buffer.VALUE_TYPE_UINT8` components in RGBA order. Rows are tightly packed, top row first. The callback can keep the buffer for later use, read it with `buffer.get_stream()`, or pass it directly to `resource.set_texture()`.

```lua
local target = resource.get_render_target_info("/scene.render_targetc").handle
recorder.screenshot({ render_target = target }, function(self, event, result)
    if event == recorder.EVENT_ERROR then
        print(result.error)
        return
    end
    resource.set_texture(self.preview_texture, {
        width = result.width, height = result.height,
        type = graphics.TEXTURE_TYPE_2D, format = graphics.TEXTURE_FORMAT_RGBA,
    }, result.buffer)
end)
```

`render_target` accepts a handle from `render.render_target()` or `resource.get_render_target_info()`. Omitting it captures the window at its physical size. A render-target capture reads the final stored first color attachment (`COLOR0`) from a 2D RGBA8 or BGRA8 target. Multisampled targets use the resolved color. A transient or discarded attachment cannot supply a screenshot.

`after_frames` skips 0 to 600 rendered frames. The default of 0 captures the next post-render callback. Capture uses the target's dimensions at that frame. Deleting the target while waiting delivers `EVENT_ERROR`.

Lua and HTTP share one screenshot slot. `recorder.screenshot()` returns `nil, error` if the slot is busy, the source is unsupported, or engine shutdown has begun. An accepted request returns `true` and invokes the callback once during engine update, provided the initiating script still exists and the engine is running. `EVENT_SCREENSHOT_READY` includes `width` and `height`, plus `path` for files or `buffer` and `type = image.TYPE_RGBA` for memory. `EVENT_SCREENSHOT_SAVED` is an alias for the same success event. `EVENT_ERROR` includes an `error` string.

## Engine HTTP service

The registered endpoints appear in the engine's `/openapi.json`.

| Request | Result |
| --- | --- |
| `GET /screenshot/capabilities` | Reports window readback support, available `formats`, maximum delay and the current `instance_id`. |
| `POST /screenshot/capture` | Defaults to a window PNG. Optional fields include `after_frames`, `format` (`"png"` or `"rgba8"`) and `render_target` (a loaded resource path such as `"/scene.render_targetc"`). Returns HTTP 202 with a `capture_id` and `status_url`. |
| `GET /screenshot/status/{id}` | Reports `pending`, `complete` or `failed`. Successful receipts include the captured dimensions, format, download URL, byte size and SHA-256. |
| `GET /screenshot/files/{id}` | Streams a PNG as `image/png` or top-down RGBA8 bytes as `application/octet-stream`. |
| `DELETE /screenshot/files/{id}` | Releases a terminal receipt and its captured data, returning HTTP 204. |

Send the `instance_id` as the `X-Screenshot-Instance` header on POST and DELETE. GET requests for a receipt or file also accept this header to detect an engine restart. A stale instance or deleted receipt returns HTTP 410. A second capture or a request for a pending file returns HTTP 409. Delete receipts as they are consumed. The service retains up to 128 receipts and 256 MiB of raw pixel data. Raw downloads are served from memory. The service releases retained data at shutdown. Downloads already in progress can finish after deletion.

## Implementation and tests

| Static library | Responsibility |
| --- | --- |
| `screenshot` | The `ScreenshotCapture` extension, frame scheduling, readback, pixel buffers, PNG encoder and atomic file publication. |
| `screenshot_script` | The `ScriptScreenshot` extension, which adds functions and events to the shared `recorder` Lua table. |
| `screenshot_service` | The `EngineScreenshot` extension, HTTP routes, OpenAPI metadata, receipts and file ownership. |

The capture extension runs after post-render drawing and before presentation. The worker swaps red and blue using the graphics readback helper. For file output it encodes top-down RGBA using the Automation Bridge's in-memory fpng writer. The capture limit is 67,108,864 pixels. Shutdown cancels a pending frame and joins an active encoder before releasing capture state. See the [encoder provenance](../../external/fpng/README.md).

The `run_test_screenshot` CMake target exercises Lua and HTTP against a controlled window and a separately sized render target. It compares Lua and HTTP bytes with an independently decoded PNG and checks target resizing, deletion, callback timing and ownership.
