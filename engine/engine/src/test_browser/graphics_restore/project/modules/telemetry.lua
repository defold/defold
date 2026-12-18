-- Event, state and command channel between the scripts and the test page, through window.testbed.
--
-- Events are appended to window.testbed.events, states are stored in window.testbed.states.
-- The page queues commands per owner script in window.testbed.queues; each owner pulls its own
-- queue from its update with M.poll_commands(owner), so a command runs in the script context
-- that owns the state it touches. Results go to window.testbed.results[id].
--
-- Requires [script] shared_state = 1 so that every script context sees one module instance.

local M = {}

M.PREFIX = "testbed."
M.frame = 0

local handlers = {}
local ready = false
local seq = 0

local function js_init()
    if not ready then
        html5.run("window.testbed = window.testbed || {events: [], states: {}, queues: {}, owners: {}, results: {}, seq: 0};"
            .. "window.testbed.send = function(name, data) { var t = window.testbed; var id = ++t.seq;"
            .. " var o = t.owners[name] || 'controller'; (t.queues[o] = t.queues[o] || []).push({id: id, name: name, data: data || {}}); return id; }")
        ready = true
    end
end

function M.emit(name, data)
    js_init()
    seq = seq + 1
    html5.run("window.testbed.events.push(" .. json.encode({ name = M.PREFIX .. name, seq = seq, frame = M.frame, data = data or {} }) .. ")")
end

function M.publish(name, data)
    js_init()
    html5.run("window.testbed.states[" .. string.format("%q", M.PREFIX .. name) .. "] = " .. json.encode(data))
end

function M.command(name, fn, owner)
    js_init()
    handlers[M.PREFIX .. name] = fn
    html5.run("window.testbed.owners[" .. string.format("%q", M.PREFIX .. name) .. "] = " .. string.format("%q", owner or "controller"))
end

function M.poll_commands(owner)
    js_init()
    local queue = string.format("%q", owner or "controller")
    for _ = 1, 8 do
        local raw = html5.run("(function(){var q = window.testbed.queues[" .. queue .. "]; var c = q && q.shift(); return c ? JSON.stringify(c) : ''})()")
        if raw == nil or raw == "" then
            return
        end
        local cmd = json.decode(raw)
        local fn = handlers[cmd.name]
        local result
        if not fn then
            result = { ok = false, error = "unknown command " .. tostring(cmd.name) }
        else
            local ok, value = pcall(fn, cmd.data or {})
            result = ok and { ok = true, value = value } or { ok = false, error = tostring(value) }
        end
        html5.run("window.testbed.results[" .. string.format("%q", tostring(cmd.id)) .. "] = " .. json.encode(result))
    end
end

return M
