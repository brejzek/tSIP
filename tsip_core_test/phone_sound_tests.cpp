#include "PhoneSoundLogic.h"
#include "PhoneSoundManager.h"
#include "DialerDtmfLogic.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

using namespace tsip_win32;

namespace {

int g_failures = 0;

void check(bool cond, const char *msg) {
	if (!cond) {
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

void test_incoming_call_scenarios() {
	PhoneSoundControllerLogic logic(1500);

	// 1. Incoming call answered
	logic.OnCallState(10, TSIP_CALL_INCOMING, 100);
	auto st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::Ringtone, "incoming starts ringtone");
	check(!st.is_test_ringtone, "incoming is not test ringtone");
	logic.OnCallState(10, TSIP_CALL_ESTABLISHED, 200);
	st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::None, "answer stops ringtone");

	// 2. Incoming call declined / remote cancel before answer
	logic.OnCallState(11, TSIP_CALL_INCOMING, 300);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringtone, "second incoming starts ringtone");
	logic.OnCallState(11, TSIP_CALL_CLOSED, 400);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "close stops ringtone");

	// 3. Multiple incoming calls & retransmitted INCOMING events
	logic.OnCallState(12, TSIP_CALL_INCOMING, 500);
	logic.OnCallState(12, TSIP_CALL_INCOMING, 510);
	logic.OnCallState(13, TSIP_CALL_INCOMING, 520);
	check(logic.IncomingCallCount() == 2, "two distinct incoming calls tracked");
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringtone, "multi incoming rings");
	logic.OnCallState(12, TSIP_CALL_CLOSED, 600);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringtone, "ringtone continues while second incoming remains");
	logic.OnCallState(13, TSIP_CALL_ESTABLISHED, 700);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "ringtone stops when all incoming calls resolved");

	// 4. Disabled ringtone setting
	SoundSettings s = logic.GetSettings();
	s.ringtone_enabled = false;
	logic.UpdateSettings(s);
	logic.OnCallState(14, TSIP_CALL_INCOMING, 800);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "disabled ringtone stays silent");
	logic.SetTestRingtone(true);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringtone, "test ringtone works even if incoming disabled");
	logic.SetTestRingtone(false);
	logic.ResetAllCalls();
}

void test_outgoing_ringback_and_early_media() {
	PhoneSoundControllerLogic logic(1500);

	// 1. 100 Trying -> no ringback
	logic.OnCallState(20, TSIP_CALL_OUTGOING, 1000);
	logic.OnCallState(20, TSIP_CALL_TRYING, 1010);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "100 Trying does not play ringback");

	// 2. 180 Ringing -> local ringback; repeated 180 is idempotent; stop on ESTABLISHED
	logic.OnCallState(20, TSIP_CALL_RINGING, 1050);
	logic.OnCallState(20, TSIP_CALL_RINGING, 1100);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringback, "180 Ringing plays local ringback");
	logic.OnCallState(20, TSIP_CALL_ESTABLISHED, 2000);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "ESTABLISHED stops ringback");

	// 3. Local hangup / rejection during 180 Ringing
	logic.OnCallState(21, TSIP_CALL_OUTGOING, 3000);
	logic.OnCallState(21, TSIP_CALL_RINGING, 3100);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringback, "180 plays ringback before hangup");
	logic.OnCallState(21, TSIP_CALL_CLOSED, 3200);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "CLOSED stops ringback on hangup/reject");

	// 4. 183 Session Progress with immediate RTP early media -> never plays local ringback
	logic.OnCallState(22, TSIP_CALL_OUTGOING, 4000);
	logic.OnCallState(22, TSIP_CALL_PROGRESS, 4100);
	auto st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::None, "183 waits for early media before local ringback");
	check(st.needs_fast_diag_poll, "183 requests fast RTP diagnostics polling");
	logic.OnCallDiagnostics(22, 12, true, 4300);
	logic.OnTick(6000);
	st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::None, "early media active suppresses local ringback");
	check(!st.needs_fast_diag_poll, "early media active stops fast polling");
	logic.OnCallState(22, TSIP_CALL_CLOSED, 6500);

	// 5. 183 Session Progress with absent RTP -> fallback local ringback, then delayed RTP stops it
	logic.OnCallState(23, TSIP_CALL_OUTGOING, 7000);
	logic.OnCallState(23, TSIP_CALL_PROGRESS, 7100);
	logic.OnCallState(23, TSIP_CALL_PROGRESS, 7200); // repeated 183 must not reset timer or duplicate
	logic.OnTick(8500);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "before 1500ms grace still waits");
	logic.OnTick(8600);
	st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::Ringback, "absent early RTP triggers fallback local ringback");
	check(st.needs_fast_diag_poll, "still polls for delayed RTP");
	logic.OnCallDiagnostics(23, 5, true, 9000);
	check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "delayed RTP immediately stops local ringback");
	logic.OnCallState(23, TSIP_CALL_CLOSED, 9500);
}

void test_repeated_calls_and_disconnect_cleanup() {
	PhoneSoundControllerLogic logic(1500);
	for (uint32_t i = 1; i <= 25; ++i) {
		logic.OnCallState(i, TSIP_CALL_INCOMING, i * 100);
		check(logic.Evaluate().continuous_mode == ContinuousSoundMode::Ringtone, "cycle incoming rings");
		logic.OnCallState(i, (i % 2 == 0) ? TSIP_CALL_ESTABLISHED : TSIP_CALL_CLOSED, i * 100 + 50);
		check(logic.Evaluate().continuous_mode == ContinuousSoundMode::None, "cycle end leaves no stuck audio");
	}

	logic.OnCallState(99, TSIP_CALL_INCOMING, 5000);
	logic.OnCallState(100, TSIP_CALL_RINGING, 5010);
	logic.ResetAllCalls();
	auto st = logic.Evaluate();
	check(st.continuous_mode == ContinuousSoundMode::None, "ResetAllCalls stops all sounds");
	check(logic.IncomingCallCount() == 0 && logic.OutgoingCallCount() == 0, "ResetAllCalls clears all tracked calls");
}

void test_synthesis_and_dtmf() {
	const char valid[] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '#'};
	for (char d : valid) {
		DtmfFreqPair fp{};
		check(LookupDtmfFrequencies(d, fp), "valid DTMF digit lookup");
		check(fp.low_hz > 600.0 && fp.high_hz > 1100.0, "DTMF frequencies in valid range");
	}
	DtmfFreqPair bad{};
	check(!LookupDtmfFrequencies('X', bad), "invalid DTMF digit rejected");

	PhoneSoundControllerLogic logic;
	check(logic.ShouldPlayKeypadTone('5'), "keypad enabled by default");
	SoundSettings s = logic.GetSettings();
	s.keypad_sounds_enabled = false;
	logic.UpdateSettings(s);
	check(!logic.ShouldPlayKeypadTone('5'), "keypad respects disabled setting");

	// Check DTMF envelope (starts at 0, non-zero middle, ends near 0)
	const uint32_t sr = 48000;
	const uint32_t total = (sr * 90) / 1000;
	std::vector<float> buf(total, 0.0f);
	PhoneToneSynthesizer::RenderDtmfFrames('5', sr, 0.75f, 0, total, total, buf.data());
	check(std::fabs(buf.front()) < 0.001f, "DTMF starts smoothly at zero");
	check(std::fabs(buf.back()) < 0.01f, "DTMF ends smoothly near zero");
	double energy = 0.0;
	for (float v : buf)
		energy += static_cast<double>(v) * static_cast<double>(v);
	check(energy > 1.0, "DTMF produces audible signal energy");

	// Ringtone volume=0 -> exact silence; volume=80 -> active in burst, silent in gap
	PhoneToneSynthesizer synth;
	std::vector<float> rbuf(4800, 0.0f); // 100ms at 48kHz
	synth.RenderRingtoneFrames(sr, 0, 4800, rbuf.data());
	double z_energy = 0.0;
	for (float v : rbuf)
		z_energy += std::fabs(v);
	check(z_energy == 0.0, "ringtone volume 0 produces exact silence");

	synth.Reset();
	synth.RenderRingtoneFrames(sr, 80, 4800, rbuf.data()); // 0..100ms (inside burst 1)
	double b1_energy = 0.0;
	for (float v : rbuf)
		b1_energy += static_cast<double>(v) * static_cast<double>(v);
	check(b1_energy > 1.0, "ringtone burst 1 is audible");

	// Advance to 2500ms..2600ms (inside silent interval of 5s cycle)
	std::vector<float> skip(48000 * 2 + 19200, 0.0f);
	synth.RenderRingtoneFrames(sr, 80, static_cast<uint32_t>(skip.size()), skip.data());
	synth.RenderRingtoneFrames(sr, 80, 4800, rbuf.data());
	double gap_energy = 0.0;
	for (float v : rbuf)
		gap_energy += std::fabs(v);
	check(gap_energy == 0.0, "ringtone silent interval is exact zero");

	// North American ringback (2000ms ON / 4000ms OFF)
	synth.Reset();
	std::vector<float> rb_on(4800, 0.0f);
	synth.RenderRingbackFrames(sr, 0.90f, 4800, rb_on.data());
	double rb_energy = 0.0;
	for (float v : rb_on)
		rb_energy += static_cast<double>(v) * static_cast<double>(v);
	check(rb_energy > 1.0, "ringback ON interval is audible");
}

void test_notification_tracker() {
	IncomingNotificationTracker tracker;
	std::string tag;
	check(tracker.ShouldPost(101, tag), "first incoming posts notification");
	check(tag == "call_101", "tag matches call_101");
	check(!tracker.ShouldPost(101, tag), "retransmitted incoming deduplicated");
	check(tracker.ActiveCount() == 1, "active count is 1");

	std::string dtag;
	check(tracker.ShouldDismiss(101, dtag) && dtag == "call_101", "dismisses active notification");
	check(!tracker.ShouldDismiss(101, dtag), "double dismiss is no-op");

	check(tracker.ShouldPost(102, tag), "call 102 posts");
	check(tracker.ShouldPost(103, tag), "call 103 posts");
	auto all = tracker.DismissAll();
	check(all.size() == 2 && tracker.ActiveCount() == 0, "DismissAll clears remaining notifications");

	tracker.SetEnabled(false);
	check(!tracker.ShouldPost(104, tag), "disabled tracker does not post");
}

void test_wasapi_sound_manager_lifecycle() {
	PhoneSoundManager mgr;
	std::vector<std::string> logs;
	mgr.Start([&logs](const std::string &m) { logs.push_back(m); });
	check(mgr.IsRunning(), "PhoneSoundManager started");
	mgr.SetDevices("", "");
	mgr.SetContinuousState(ContinuousSoundMode::Ringtone, 50, true);
	std::this_thread::sleep_for(std::chrono::milliseconds(60));
	mgr.NotifyAudioDeviceChanged();
	std::this_thread::sleep_for(std::chrono::milliseconds(40));
	mgr.SetContinuousState(ContinuousSoundMode::None, 50, false);
	mgr.PlayKeypadTone('5');
	std::this_thread::sleep_for(std::chrono::milliseconds(120));
	mgr.Shutdown();
	check(!mgr.IsRunning(), "PhoneSoundManager shut down cleanly");
}

void test_mwi_notification_tracker_dedup() {
	using tsip_win32::MwiNotificationTracker;
	MwiNotificationTracker tr;
	// Unsupported/unknown MWI must never notify and badge must be 0
	check(!tr.ShouldNotify(true, false, 2), "Unsupported MWI suppressed");
	check(MwiNotificationTracker::BadgeCount(false, 2) == 0, "Unknown MWI badge is 0");
	// Voice-Message: 2/7 -> badge displays 2
	check(MwiNotificationTracker::BadgeCount(true, 2) == 2, "Badge displays 2 unread");
	check(MwiNotificationTracker::BadgeCount(true, 0) == 0, "Zero new messages hides badge");
	// Initial MWI snapshot at startup updates baseline without firing toast
	check(!tr.ShouldNotify(true, true, 2), "Initial MWI snapshot does not notify");
	// Unchanged count must not re-notify
	check(!tr.ShouldNotify(true, true, 2), "Unchanged MWI count does not re-notify");
	// Decrease from 2 to 1 does not notify
	check(!tr.ShouldNotify(true, true, 1), "Decreased MWI count does not notify");
	// Increase from 1 to 3 notifies
	check(tr.ShouldNotify(true, true, 3), "Increased MWI count notifies");
	// Drop to 0 does not notify, then rising to 1 notifies again
	check(!tr.ShouldNotify(true, true, 0), "Zero MWI count does not notify");
	check(tr.ShouldNotify(true, true, 1), "New MWI after zero notifies");
	// Disabled setting suppresses notification
	check(!tr.ShouldNotify(false, true, 5), "Disabled MWI notify setting suppresses");
}

void test_keyboard_dtmf_and_dial_field_lifecycle() {
	using namespace tsip_winui_dial;
	// Top-row digits, Shift+8 '*', Shift+3 '#'
	check(MapVirtualKeyToDtmf('0', false, false, false) == '0', "Top-row 0");
	check(MapVirtualKeyToDtmf('9', false, false, false) == '9', "Top-row 9");
	check(MapVirtualKeyToDtmf('8', true, false, false) == '*', "Shift+8 -> *");
	check(MapVirtualKeyToDtmf('3', true, false, false) == '#', "Shift+3 -> #");
	// NumPad 0-9 and NumPad '*'
	check(MapVirtualKeyToDtmf(0x60, false, false, false) == '0', "NumPad 0");
	check(MapVirtualKeyToDtmf(0x65, false, false, false) == '5', "NumPad 5");
	check(MapVirtualKeyToDtmf(0x6A, false, false, false) == '*', "NumPad *");
	// Ctrl/Alt modifiers ignored
	check(MapVirtualKeyToDtmf('5', false, true, false) == '\0', "Ctrl+5 ignored");
	check(MapVirtualKeyToDtmf('5', false, false, true) == '\0', "Alt+5 ignored");

	// Capture gating: established call only, no repeat, no modal, no non-dial text box
	check(ShouldCaptureKeyboardDtmf(true, false, false, false), "Capture during established call");
	check(!ShouldCaptureKeyboardDtmf(false, false, false, false), "Do not capture when idle/ringing");
	check(!ShouldCaptureKeyboardDtmf(true, true, false, false), "Ignore key repeat");
	check(!ShouldCaptureKeyboardDtmf(true, false, true, false), "Ignore when modal dialog open");
	check(!ShouldCaptureKeyboardDtmf(true, false, false, true), "Ignore when editing Contacts/Search");

	// Dial field cleanup on call closed
	check(ShouldClearDialFieldOnCallClosed("*97", "*97", false), "Clears voicemail *97 after call ends");
	check(ShouldClearDialFieldOnCallClosed("105", "sip:105@192.168.16.10", false), "Clears matching extension");
	check(!ShouldClearDialFieldOnCallClosed("102", "*97", false), "Preserves separately entered new-call text");
	check(!ShouldClearDialFieldOnCallClosed("*97", "*97", true), "Does not clear while another call is active");
}

} // namespace

int main() {
	test_incoming_call_scenarios();
	test_outgoing_ringback_and_early_media();
	test_repeated_calls_and_disconnect_cleanup();
	test_synthesis_and_dtmf();
	test_notification_tracker();
	test_wasapi_sound_manager_lifecycle();
	test_mwi_notification_tracker_dedup();
	test_keyboard_dtmf_and_dial_field_lifecycle();

	if (g_failures == 0) {
		std::printf("ALL PHONE SOUND TESTS PASSED\n");
		return 0;
	}
	std::fprintf(stderr, "PHONE SOUND TESTS FAILED: %d failure(s)\n", g_failures);
	return 1;
}
