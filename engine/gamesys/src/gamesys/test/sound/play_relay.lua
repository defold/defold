local relay = {}

function relay.init(self)
    msg.post("#relay", "play_sound", { play_id = 77 })
end

local function stopped(self, message_id, message)
    assert(message_id == hash("sound_stopped") and message.play_id == self.play_id)
    assert(self.received == 1)
    tests_done = true
end

function relay.on_message(self, message_id, message)
    -- Only the explicit message should reach the relay. Forwarding it must not re-enter this handler.
    self.received = (self.received or 0) + 1
    assert(self.received == 1, "sound.play() re-entered the message handler")
    assert(message_id == hash("play_sound") and message.play_id == 77)
    sound.play(".", { delay = 60 })
    self.play_id = sound.play(".", { delay = 60 }, stopped)
    sound.stop("#sound")
end

return relay
