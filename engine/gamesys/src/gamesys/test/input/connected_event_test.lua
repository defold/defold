gamepad_input_counts = {}

return function(self, action_id, action)
	assert(action.source == hash("gamepad"))
	assert(action.touch == nil)

	local unmapped = action_id == hash("gamepad_connected_unknown")
	if action_id == hash("gamepad_connected") or unmapped then
		assert(action.gamepad_unknown == unmapped)
		assert(action.gamepad_name == "null_device")
		assert(action.text == action.gamepad_name)
		assert(action.gamepad_guid == (unmapped and "0300cdab341200007956000002010000" or "0300cdab341200007856000002010000"))
		assert(action.gamepad_guid_info.bus == 3)
		assert(action.gamepad_guid_info.crc == 0xabcd)
		assert(action.gamepad_guid_info.vendor == 0x1234)
		assert(action.gamepad_guid_info.product == (unmapped and 0x5679 or 0x5678))
		assert(action.gamepad_guid_info.version == 0x0102)
	elseif action_id == hash("gamepad_connected_0") then
		assert(action.gamepad_unknown == false)
		assert(action.gamepad_name == "")
		assert(action.text == nil)
		assert(action.gamepad_guid == "00000000000000000000000000000000")
		assert(action.gamepad_guid_info.bus == 0)
		assert(action.gamepad_guid_info.crc == 0)
		assert(action.gamepad_guid_info.vendor == 0)
		assert(action.gamepad_guid_info.product == 0)
		assert(action.gamepad_guid_info.version == 0)
	elseif action_id == hash("gamepad_raw") then
		assert(action.gamepad_unknown)
		assert(action.gamepad_name == nil)
		assert(action.text == nil)
		assert(action.gamepad_guid == nil)
		assert(action.gamepad_guid_info == nil)
		assert(action.gamepad_axis[1] == 0.5)
		assert(action.gamepad_buttons[#action.gamepad_buttons] == 1)
		assert(action.gamepad_hats[1] == 2)
	elseif action_id == hash("gamepad_combined") then
		if not self.saw_combined_connection then
			assert(action.gamepad_name == "null_device")
			assert(action.text == action.gamepad_name)
			assert(action.gamepad_guid == "00000000000000000000000000000000")
			assert(action.gamepad_guid_info.vendor == 0)
			assert(action.gamepad_axis[1] == 0.75)
			assert(action.gamepad_buttons[#action.gamepad_buttons] == 1)
			self.saw_combined_connection = true
		else
			assert(action.gamepad_name == nil)
			assert(action.text == nil)
			assert(action.gamepad_guid == nil)
			assert(action.gamepad_guid_info == nil)
			assert(action.gamepad_axis[1] == -0.5)
			assert(action.gamepad_buttons[#action.gamepad_buttons] == 0)
		end
	else
		error("Unexpected input action")
	end

	local component = msg.url().fragment
	gamepad_input_counts[component] = (gamepad_input_counts[component] or 0) + 1
end
