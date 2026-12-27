# Native screenshots

Desktop debug engines can capture the game window or a 2D render target as a PNG file or raw RGBA8 pixels, including during a video recording. Release, headless, mobile and web engines omit the screenshot libraries by default.

In the app manifest, **Exclude Screenshots** removes this feature independently of **Exclude Record** and **Exclude Image**. When building a custom SDK, `-DDEFOLD_DISABLE_FEATURES=screenshot` omits the screenshot libraries and excludes them and their registration symbols from Extender's debug builds. In a combined SDK, each architecture keeps the setting it was built with.

## Lua

```lua
if recorder and recorder.screenshot then
    local ok, err = recorder.screenshot({
        path = sys.get_save_file("my_game", "frame.png"),
        after_frames = 0,
        resolution_multiplier = 0.5,
    }, function(self, event, result)
        if event == recorder.EVENT_SCREENSHOT_READY then
            print(result.engine_frame, result.path, result.width, result.height)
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

`render_target` accepts a handle from `render.render_target()` or `resource.get_render_target_info()`. Omit it to capture the window at its physical size, even if a different render target is bound. Screenshots read the first color attachment (`COLOR0`) of a 2D RGBA8 or BGRA8 target. Multisampled targets use the resolved color.

For both Lua and HTTP, clear or draw the pixels you need and preserve them until the end of the frame. Leave `graphics.BUFFER_TYPE_COLOR0_BIT` out of the `transient` list in `render.set_render_target()`. Depth and stencil can still be transient. Native extensions should use `ATTACHMENT_OP_STORE` for `COLOR0`. A capture can succeed even when the pixels are uninitialized or have been discarded. Their values are undefined.

Choose one timing option, or omit both to capture at the next post-render callback.

- `frame` selects an exact engine frame from 1 to 4,294,967,295. For example, call `recorder.screenshot({ frame = 100 }, callback)` from `init()` to capture frame 100 on each test run. If 40 frames have finished, frame 41 is the earliest available. A request for frame 40 or earlier returns `nil, error`.
- `after_frames` skips 0 to 600 rendered frames. The default is 0.

An exact request fails with `EVENT_ERROR` if the engine skips rendering the requested frame. It never captures a later frame. If the target is deleted while a request is waiting, the next engine update reports the failure and releases the shared screenshot slot, even if rendering is paused.

Deleting the requesting script suppresses its callback. If a buffer capture is still waiting for its frame, the next engine update cancels it and frees the slot for Lua and HTTP. File captures continue even after the script is deleted.

`resolution_multiplier` scales both dimensions of the window or render target at capture time. It accepts numbers from 0.01 to 1.0 and defaults to 1.0. For example, 0.5 turns a 1920 × 1080 frame into a 960 × 540 image. Each dimension rounds to the nearest pixel with a minimum of one. The returned `width` and `height` describe the output PNG or RGBA8 buffer.

The worker downsamples each channel independently using the Mitchell filter in `stb_image_resize.h`. Resizing requires a source width and height of at most 16,384 pixels each. Full-size captures skip the filter and this limit.

`result.engine_frame` identifies the frame at readback. If an exact request fails before readback, it reports the requested frame. If a target is deleted during a relative delay, it reports the completed frame count when the engine detects the deletion. The first rendered frame is 1. The callback can arrive several frames later.

Lua and HTTP share one screenshot slot. `recorder.screenshot()` returns `nil, error` if the slot is busy, the source is unsupported, or engine shutdown has begun. An accepted request returns `true` and invokes the callback once during engine update, provided the initiating script still exists and the engine is running. `EVENT_SCREENSHOT_READY` includes `width` and `height`, plus `path` for files or `buffer` and `type = "rgba"` for memory. The type string is available even when the `image` module is excluded. `EVENT_ERROR` includes an `error` string.

## Engine HTTP service

The registered endpoints appear in the engine's `/openapi.json`.

| Request | Result |
| --- | --- |
| `GET /screenshot/capabilities` | Reports window readback support, available `formats`, maximum delay, `min_resolution_multiplier`, `max_resolution_multiplier` and the current `instance_id`. |
| `POST /screenshot/capture` | Defaults to a full-size window PNG. Optional fields include `frame` or `after_frames`, `resolution_multiplier`, `format` (`"png"` or `"rgba8"`) and `render_target` (a loaded resource path such as `"/scene.render_targetc"`). Returns HTTP 202 with `capture_id`, `accepted_frame` and `status_url`. |
| `GET /screenshot/status/{id}` | Reports `pending`, `complete` or `failed`. Completed and failed requests include `engine_frame`. Successful receipts include the output dimensions, format, download URL, byte size and SHA-256. |
| `GET /screenshot/files/{id}` | Streams a PNG as `image/png` or top-down RGBA8 bytes as `application/octet-stream`. |
| `DELETE /screenshot/files/{id}` | Cancels a request waiting for its frame or deletes a finished capture and its data. Returns HTTP 204. |

`accepted_frame` is the completed frame count from the engine's `/state` counter when the request was accepted. For example, a request accepted at 40 that skips one frame captures frame 42 if rendering continues uninterrupted. Both `accepted_frame` and `engine_frame` wrap at 32 bits.

Send `{"frame": 100}` to capture exactly frame 100. If frame 100 has already finished, the service returns HTTP 409 with code `frame_passed`. Combining `frame` with `after_frames`, even zero, returns HTTP 400. If rendering skips an accepted frame, the receipt reports `failed` with the requested `engine_frame` and no file.

Send the `instance_id` as the `X-Screenshot-Instance` header on POST and DELETE. GET requests for a receipt or file also accept this header to detect an engine restart. A stale instance or deleted receipt returns HTTP 410. A second capture or a GET for a pending file returns HTTP 409.

To cancel a request before readback starts, send DELETE using the `capture_id` from the POST response. This immediately frees the slot for Lua or HTTP. After readback starts, DELETE returns HTTP 409 until the capture completes or fails.

If the engine throttles or the window is minimized, you can still poll for the result, download it and delete the receipt. If the requested frame was skipped or the target was deleted before readback, the next status, file or capture request marks the capture as failed and frees the slot. Lua callbacks wait for the next engine update.

Delete receipts as they are consumed. The service retains up to 128 receipts and 256 MiB of raw pixel data. Raw downloads are served from memory. The service releases retained data at shutdown. Downloads already in progress can finish after deletion.

## Implementation and tests

| Static library | Responsibility |
| --- | --- |
| `screenshot` | The `Screenshot` extension, frame scheduling, readback, pixel buffers, resizing, PNG encoder and atomic file publication. |
| `screenshot_script` | The `ScriptScreenshot` extension, which adds functions and events to the shared `recorder` Lua table. |
| `screenshot_service` | The `ScreenshotService` extension, HTTP routes, OpenAPI metadata, receipts and file ownership. |

When a request arrives, the capture extension uses `dmGraphics::GetRenderTargetTexture()` to select the window backbuffer or the target's `COLOR0` texture. It checks the format and required buffer size with `dmGraphics::GetTextureInfo()` and `dmGraphics::GetTextureReadbackSize()`. It repeats these steps in `PostRender` before presentation, so delayed captures use the current attachment and dimensions.

`dmGraphics::ReadTexture()` waits for the GPU and returns tightly packed rows from top to bottom using `READBACK_ORIGIN_TOP_LEFT`. The worker resizes the pixels when requested and swaps red and blue only for BGRA8 input.

The screenshot library compiles its own private copy of the [stb resizer](../dlib/src/stb/stb_image_resize.h), so scaling works with **Exclude Image** enabled. For PNG output, the worker allocates space for the largest possible encoded file and one filtered row. If allocation fails, the capture reports an error and leaves any existing file intact. The capture limit is 67,108,864 pixels. Shutdown cancels a pending frame and joins an active encoder before releasing capture state. See the [encoder provenance](../../external/fpng/README.md).

The `run_test_screenshot` CMake target exercises Lua and HTTP against a controlled window and a separately sized render target. It compares Lua and HTTP bytes with an independently decoded PNG and checks attachment replacement, target resizing and deletion, callback timing and ownership.
