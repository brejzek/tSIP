#include "AudioRecoveryHelper.h"
#include "WindowsTrayManager.h"
#include "ConfigExportImport.h"
#include "LogRedactor.h"
#include "NetworkMonitor.h"
#include "ReconnectPolicy.h"
#include "WindowsCredentialStore.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static void test_credential_store_and_clear() {
	using tsip_win32::WindowsCredentialStore;

	const std::string t1 = WindowsCredentialStore::BuildTargetName("pbx.example.com", 5061, "104", "tSIP_TEST");
	const std::string t2 = WindowsCredentialStore::BuildTargetName("pbx.example.com", 5060, "104", "tSIP_TEST");
	const std::string t3 = WindowsCredentialStore::BuildTargetName("pbx.other.com", 5061, "104", "tSIP_TEST");
	assert(t1 != t2);
	assert(t1 != t3);
	assert(t1 == "tSIP_TEST:sip:pbx.example.com:5061:104");

	// Clean any leftover test entries
	WindowsCredentialStore::DeletePassword(t1);
	WindowsCredentialStore::DeletePassword(t2);

	std::string loaded;
	bool notFound = false;
	assert(!WindowsCredentialStore::LoadPassword(t1, loaded, &notFound));
	assert(notFound);
	assert(!WindowsCredentialStore::HasPassword(t1));

	std::string err;
	assert(WindowsCredentialStore::SavePassword(t1, "S3cr3t!Pass#1", &err));
	assert(WindowsCredentialStore::HasPassword(t1));
	assert(WindowsCredentialStore::LoadPassword(t1, loaded, &notFound));
	assert(!notFound);
	assert(loaded == "S3cr3t!Pass#1");

	WindowsCredentialStore::SecureClear(loaded);
	assert(loaded.empty());

	assert(WindowsCredentialStore::DeletePassword(t1, &err));
	assert(!WindowsCredentialStore::HasPassword(t1));
	// Deleting non-existent credential succeeds idempotently
	assert(WindowsCredentialStore::DeletePassword(t1, &err));

	std::cout << "[PASS] Credential Manager save/load/delete/collision/SecureClear\n";
}

static void test_plaintext_migration_and_bak_warning() {
	using tsip_win32::WindowsCredentialStore;

	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tsip_m3b_mig_test";
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);

	const std::filesystem::path settings = dir / "settings.json";
	const std::filesystem::path bak = dir / "settings.json.pre_sidecar.bak";

	{
		std::ofstream ofs(settings, std::ios::binary);
		ofs << "{\n"
		       "  \"server\": \"192.168.16.10\",\n"
		       "  \"port\": 5061,\n"
		       "  \"user\": \"104\",\n"
		       "  \"password\": \"LegacyPlaintext99!\"\n"
		       "}\n";
	}
	{
		std::ofstream ofs(bak, std::ios::binary);
		ofs << "{\"password\":\"OldBakSecret\"}\n";
	}

	const std::string target = WindowsCredentialStore::BuildTargetName("192.168.16.10", 5061, "104", "tSIP_TEST_MIG");
	WindowsCredentialStore::DeletePassword(target);

	std::string migrated;
	std::vector<std::string> warnings;
	bool ok = WindowsCredentialStore::MigrateLegacySettingsSecret(
	    settings, "192.168.16.10", 5061, "104", migrated, warnings, "tSIP_TEST_MIG");
	assert(ok);
	assert(migrated == "LegacyPlaintext99!");
	assert(!warnings.empty());
	assert(warnings[0].find("OldBakSecret") == std::string::npos);

	std::string stored;
	assert(WindowsCredentialStore::LoadPassword(target, stored, nullptr));
	assert(stored == "LegacyPlaintext99!");
	WindowsCredentialStore::SecureClear(stored);
	WindowsCredentialStore::SecureClear(migrated);
	WindowsCredentialStore::DeletePassword(target);

	// Verify plaintext password was removed from settings.json
	std::ifstream ifs(settings, std::ios::binary);
	std::string rewritten((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
	ifs.close();
	assert(rewritten.find("LegacyPlaintext99!") == std::string::npos);
	assert(rewritten.find("\"password\"") == std::string::npos);
	assert(rewritten.find("192.168.16.10") != std::string::npos);

	std::filesystem::remove_all(dir, ec);
	std::cout << "[PASS] Plaintext settings.json migration + atomic rewrite + .bak warning\n";
}

static void test_config_export_import_tls_srtp_and_secret_exclusion() {
	tsip_winui_cfg::FullExportConfig cfg;
	cfg.account.server = "pbx.corp.local";
	cfg.account.port = 5061;
	cfg.account.transport = "tls";
	cfg.account.media_enc = "srtp-mand";
	cfg.account.user = "104";
	cfg.account.display_name = "Alice";
	cfg.sidecar = tsip_winui_cfg::CreateDefaultSidecarLayout();

	std::string json = tsip_winui_cfg::ExportFullConfigJson(cfg);
	assert(json.find("\"transport\": \"tls\"") != std::string::npos);
	assert(json.find("\"media_enc\": \"srtp-mand\"") != std::string::npos);
	assert(json.find("password") == std::string::npos);
	assert(json.find("secret") == std::string::npos);

	auto parsed = tsip_winui_cfg::ParseAndValidateFullConfigImport(json);
	assert(parsed.ok);
	assert(parsed.account.transport == "tls");
	assert(parsed.account.media_enc == "srtp-mand");

	// Untrusted import containing a password field must warn & never import credential
	std::string injected = json;
	size_t pos = injected.find("\"user\":");
	assert(pos != std::string::npos);
	injected.insert(pos, "\"password\": \"EvilInjectedSecret\", ");
	auto parsed2 = tsip_winui_cfg::ParseAndValidateFullConfigImport(injected);
	assert(parsed2.ok);
	assert(!parsed2.warnings.empty());

	std::cout << "[PASS] Config export/import TLS + SRTP round-trip & credential exclusion\n";
}

static void test_log_redactor() {
	std::string raw =
	    "REGISTER sip:pbx.local SIP/2.0\r\n"
	    "authorization: Digest username=\"104\", response=\"deadbeef1234\"\r\n"
	    "Proxy-Authorization: Digest response=\"cafe9999\"\r\n"
	    "a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj|2^20\r\n"
	    "url=sip:104@pbx?password=MySecret123&token=Tok987\r\n";

	std::string out = tsip_winui_sec::RedactSensitiveLogText(raw);
	assert(out.find("deadbeef1234") == std::string::npos);
	assert(out.find("cafe9999") == std::string::npos);
	assert(out.find("d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj") == std::string::npos);
	assert(out.find("MySecret123") == std::string::npos);
	assert(out.find("Tok987") == std::string::npos);
	assert(out.find("[REDACTED]") != std::string::npos);
	assert(out.find("REGISTER sip:pbx.local SIP/2.0") != std::string::npos);

	std::cout << "[PASS] LogRedactor (Auth, Proxy-Auth, password/token, SDP a=crypto inline key)\n";
}

static void test_reconnect_policy() {
	tsip_winui_net::ReconnectPolicy policy;

	auto d1 = policy.OnRegistrationFailed(503, 20); // 0% jitter -> 2000ms
	assert(d1.should_schedule);
	assert(d1.delay_ms == 2000);
	assert(d1.attempt == 1);

	// Duplicate failure while pending must NOT storm
	auto dup = policy.OnRegistrationFailed(503, 20);
	assert(!dup.should_schedule);

	policy.OnReconnectDispatched();
	auto d2 = policy.OnRegistrationFailed(503, 20); // 4000ms
	assert(d2.should_schedule);
	assert(d2.delay_ms == 4000);

	// Transient 401/407 Digest challenge must NOT halt immediately
	policy.OnReconnectDispatched();
	auto c401_1 = policy.OnRegistrationFailed(401, 20);
	assert(c401_1.should_schedule);
	assert(!c401_1.auth_halted);
	policy.OnReconnectDispatched();
	auto c407_2 = policy.OnRegistrationFailed(407, 20);
	assert(c407_2.should_schedule);
	assert(!c407_2.auth_halted);
	// 3rd consecutive auth challenge rejection halts automatic retries (prevents reg storm)
	policy.OnReconnectDispatched();
	auto c401_3 = policy.OnRegistrationFailed(401, 20);
	assert(!c401_3.should_schedule);
	assert(c401_3.auth_halted);
	assert(policy.IsAuthHalted());

	policy.OnManualReconnect();
	assert(!policy.IsAuthHalted());
	assert(policy.ConsecutiveAuthFailures() == 0);

	// Permanent 403/404 halts immediately
	auto authFail = policy.OnRegistrationFailed(403, 20);
	assert(!authFail.should_schedule);
	assert(authFail.auth_halted);
	assert(policy.IsAuthHalted());

	// Even transient 503 stays halted until credentials/config or manual reconnect
	auto stillHalted = policy.OnRegistrationFailed(503, 20);
	assert(!stillHalted.should_schedule);
	assert(stillHalted.auth_halted);

	policy.OnCredentialsOrConfigChanged();
	assert(!policy.IsAuthHalted());
	auto afterFix = policy.OnRegistrationFailed(0, 20);
	assert(afterFix.should_schedule);
	assert(afterFix.delay_ms == 2000);

	policy.OnRegistrationSucceeded();
	assert(policy.AttemptCount() == 0);
	assert(!policy.IsPending());

	std::cout << "[PASS] ReconnectPolicy exponential backoff, jitter, storm guard, and auth halt\n";
}

static void test_audio_recovery_helper() {
	using namespace tsip_win32;

	AudioInventory inv;
	inv.com_available = true;
	inv.capture_active.push_back({"mic-1", "id:mic-1", "USB Headset Mic", true, true});
	inv.render_active.push_back({"spk-1", "id:spk-1", "USB Headset Speaker", true, true});
	inv.render_active.push_back({"spk-2", "id:spk-2", "Realtek Speakers", false, false});

	// 1. Healthy preferred device
	auto p1 = AudioRecoveryHelper::Evaluate(inv, "mic-1", "USB Headset Mic", "spk-1", "USB Headset Speaker", false, true);
	assert(p1.status == AudioHealthStatus::Ok);
	assert(p1.src_mod == "wasapi");
	assert(p1.src_dev == "id:mic-1");
	assert(p1.alert_message.empty());

	// 2. USB headset unplugged with no other mic -> MicUnavailableUnexpected (never silent nullaudio!)
	AudioInventory unpluggedInv;
	unpluggedInv.com_available = true;
	unpluggedInv.capture_unplugged = 1;
	unpluggedInv.render_active.push_back({"spk-2", "id:spk-2", "Realtek Speakers", true, true});
	auto p2 = AudioRecoveryHelper::Evaluate(unpluggedInv, "mic-1", "USB Headset Mic", "spk-1", "USB Headset Speaker", false, true);
	assert(p2.status == AudioHealthStatus::MicUnavailableUnexpected);
	assert(!p2.mic_available);
	assert(p2.src_mod == "wasapi");
	assert(p2.using_speaker_fallback);
	assert(p2.play_dev == "default");
	assert(!p2.alert_key.empty());

	// 3. Intentional receive-only mode
	auto p3 = AudioRecoveryHelper::Evaluate(unpluggedInv, "", "", "spk-2", "Realtek Speakers", true, true);
	assert(p3.status == AudioHealthStatus::ReceiveOnlyIntentional);
	assert(p3.src_mod == "nullaudio");
	assert(p3.alert_message.empty());

	// 4. USB headset re-plugged -> automatic recovery back to preferred endpoint!
	auto p4 = AudioRecoveryHelper::Evaluate(inv, "mic-1", "USB Headset Mic", "spk-1", "USB Headset Speaker", false, true);
	assert(p4.status == AudioHealthStatus::Ok);
	assert(p4.src_dev == "id:mic-1");
	assert(p4.play_dev == "id:spk-1");
	assert(p4.alert_message.empty());

	std::cout << "[PASS] AudioRecoveryHelper (missing mic, speaker fallback, receive-only, hot-plug recovery)\n";
}

static void test_network_monitor_lifecycle() {
	tsip_win32::NetworkMonitor mon;
	bool started = mon.Start([]() {});
	assert(started);
	mon.Stop();
	mon.Stop();
	std::cout << "[PASS] NetworkMonitor start/stop lifecycle\n";
}

static void test_diagnostics_bundle_redaction() {
	const std::string raw =
	    "Authorization: Digest username=\"104\", response=\"deadbeef1234\"\n"
	    "a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:SecretKeyMaterialBase64\n"
	    "password=MySuperSecret123\n";
	const std::string red = tsip_winui_sec::RedactSensitiveLogText(raw);
	assert(red.find("deadbeef1234") == std::string::npos);
	assert(red.find("SecretKeyMaterialBase64") == std::string::npos);
	assert(red.find("MySuperSecret123") == std::string::npos);
	std::cout << "[PASS] Diagnostics bundle redaction\n";
}

static void test_tray_close_decision_and_shutdown() {
	using tsip_win32::DecideWindowCloseAction;
	using tsip_win32::TrayCloseDecision;
	// Default: close_to_tray=true -> HideToTray
	assert(DecideWindowCloseAction(true, false, false) == TrayCloseDecision::HideToTray);
	// User selected Exit on close -> ExitApp
	assert(DecideWindowCloseAction(false, false, false) == TrayCloseDecision::ExitApp);
	// Tray menu Exit (force_exit=true) -> ExitApp even when close_to_tray=true
	assert(DecideWindowCloseAction(true, true, false) == TrayCloseDecision::ExitApp);
	// Windows sign-out / shutdown -> ExitApp even when close_to_tray=true
	assert(DecideWindowCloseAction(true, false, true) == TrayCloseDecision::ExitApp);
	std::cout << "[PASS] System tray close/exit/sign-out decision logic\n";
}

int main() {
	test_credential_store_and_clear();
	test_plaintext_migration_and_bak_warning();
	test_config_export_import_tls_srtp_and_secret_exclusion();
	test_log_redactor();
	test_reconnect_policy();
	test_audio_recovery_helper();
	test_network_monitor_lifecycle();
	test_diagnostics_bundle_redaction();
	test_tray_close_decision_and_shutdown();
	std::cout << "ALL MILESTONE 3B SECURITY & RESILIENCE TESTS PASSED\n";
	return 0;
}
