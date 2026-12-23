-- Exercise capture and scaling without the optional image Lua module.
assert(image == nil)
assert(recorder.marker and recorder.screenshot and recorder.start == nil)
assert(recorder.EVENT_ERROR and recorder.EVENT_SCREENSHOT_READY)
assert(recorder.EVENT_SCREENSHOT_READY ~= recorder.EVENT_ERROR)
for _, options in ipairs({{render_target = "scene"}, {render_target = -1}, {render_target = 1.5}, {path = ""}, {path = "nul\0x"}, {path = "x", bad = 1},
        {path = "x", after_frames = -1}, {path = "x", after_frames = 0.5}, {path = "x", after_frames = 601},
        {frame = 0}, {frame = -1}, {frame = 42.5}, {frame = 4294967296}, {frame = 0 / 0},
        {frame = "43"}, {frame = true}, {frame = 43, after_frames = 0}, {frame = 43, after_frames = 2},
        {resolution_multiplier = 0}, {resolution_multiplier = 0.009}, {resolution_multiplier = 1.01},
        {resolution_multiplier = "0.5"}, {resolution_multiplier = true}, {resolution_multiplier = 0 / 0}}) do
    assert(not pcall(recorder.screenshot, options, function() end))
end

local state = "idle"
local frame

function capture_state()
    return state
end

function capture_frame()
    return tostring(frame)
end

local function capture(path)
    local ok, err = recorder.screenshot({path = path, after_frames = 1}, function(self, event, result)
        assert(self == expected_self)
        assert(state == "pending" and result.path == path)
        frame = result.engine_frame
        if event == recorder.EVENT_SCREENSHOT_READY then
            assert(result.buffer == nil)
            assert(result.width == 5 and result.height == 3 and not result.error)
            local file = assert(io.open(path, "rb"))
            assert(file:read(8) == "\137PNG\r\n\26\n")
            file:close()
            state = "complete"
        else
            assert(event == recorder.EVENT_ERROR and result.error)
            state = "failed"
        end
    end)
    if ok then
        state = "pending"
        return "accepted"
    end
    return assert(err)
end

function start_capture()
    return capture("lua.png")
end

function start_bad_path()
    return capture("missing/child.png")
end

local retained
local function capture_raw(source, multiplier, target_frame)
    local options = {render_target = source, resolution_multiplier = multiplier, frame = target_frame}
    local ok, err = recorder.screenshot(options, function(self, event, result)
        assert(self == expected_self and not result.path)
        frame = result.engine_frame
        assert(not target_frame or frame == target_frame)
        if event == recorder.EVENT_ERROR then
            assert(result.error and result.buffer == nil)
            state = "failed"
            return
        end
        assert(event == recorder.EVENT_SCREENSHOT_READY and result.type == "rgba")
        assert(#result.buffer == result.width * result.height)
        local stream = buffer.get_stream(result.buffer, "data")
        if multiplier then
            assert(result.width == 1 and result.height == 1)
            assert(stream[1] == 12 and stream[2] == 21 and stream[3] == 44 and stream[4] == 183)
        else
            assert(stream[1] == 10 and stream[2] == 20 and stream[3] == (source and 91 or 44) and stream[4] == 183)
        end
        retained = result.buffer
        state = "complete"
    end)
    if ok then
        state = "pending"
        return "accepted"
    end
    return assert(err)
end

function start_raw()
    return capture_raw(nil)
end

function start_scaled()
    return capture_raw(nil, 0.01)
end

function start_exact()
    return capture_raw(target, nil, 43)
end

function start_target()
    return capture_raw(target)
end

function capture_bytes()
    collectgarbage()
    return buffer.get_bytes(retained, hash("data"))
end
