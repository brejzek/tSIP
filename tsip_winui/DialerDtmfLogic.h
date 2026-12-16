#pragma once

#include "ContactMatching.h"

#include <cstdint>
#include <string>

namespace tsip_winui_dial {

inline char MapVirtualKeyToDtmf(uint32_t vkey, bool shift_down, bool ctrl_down, bool alt_down) {
	if (ctrl_down || alt_down)
		return '\0';

	// NumPad 0-9 (VK_NUMPAD0 = 0x60 .. VK_NUMPAD9 = 0x69)
	if (vkey >= 0x60u && vkey <= 0x69u) {
		return static_cast<char>('0' + (vkey - 0x60u));
	}
	// NumPad '*' (VK_MULTIPLY = 0x6A)
	if (vkey == 0x6Au) {
		return '*';
	}

	// Top-row digits '0'-'9' (0x30 .. 0x39)
	if (vkey >= 0x30u && vkey <= 0x39u) {
		if (!shift_down) {
			return static_cast<char>('0' + (vkey - 0x30u));
		}
		if (vkey == 0x38u) // Shift+8 => '*'
			return '*';
		if (vkey == 0x33u) // Shift+3 => '#'
			return '#';
		return '\0';
	}

	return '\0';
}

inline bool ShouldCaptureKeyboardDtmf(bool has_established_call,
                                      bool is_key_repeat,
                                      bool modal_dialog_open,
                                      bool non_dial_text_control_focused) {
	return has_established_call && !is_key_repeat && !modal_dialog_open && !non_dial_text_control_focused;
}

inline bool ShouldClearDialFieldOnCallClosed(const std::string &current_dial_text,
                                             const std::string &ended_call_target,
                                             bool has_other_active_calls) {
	if (has_other_active_calls)
		return false;

	const std::string cur = tsip_winui_dir::match_detail::TrimAscii(current_dial_text);
	if (cur.empty())
		return false;

	const std::string ended = tsip_winui_dir::match_detail::TrimAscii(ended_call_target);
	if (ended.empty())
		return false;

	if (tsip_winui_dir::match_detail::ToLowerAscii(cur) ==
	    tsip_winui_dir::match_detail::ToLowerAscii(ended)) {
		return true;
	}

	const std::string curTarget = tsip_winui_dir::ExtractDialableTarget(cur);
	const std::string endedTarget = tsip_winui_dir::ExtractDialableTarget(ended);
	if (!curTarget.empty() && !endedTarget.empty() &&
	    tsip_winui_dir::match_detail::ToLowerAscii(curTarget) ==
	        tsip_winui_dir::match_detail::ToLowerAscii(endedTarget)) {
		return true;
	}

	return false;
}

} // namespace tsip_winui_dial
