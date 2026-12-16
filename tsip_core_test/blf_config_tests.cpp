#include "BlfConfigHelper.h"
#include "BlfSidecarModel.h"
#include "ConfigExportImport.h"

#include <cstdio>
#include <string>
#include <vector>

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
			return 1; \
		} \
	} while (0)

int main() {
	std::printf("Running BlfConfigHelper regression tests...\n");

	// 1. Valid extension formats & SIP URIs
	CHECK(tsip_winui_cfg::IsValidBlfExtension("101"));
	CHECK(tsip_winui_cfg::IsValidBlfExtension("*97"));
	CHECK(tsip_winui_cfg::IsValidBlfExtension("+16305551212"));
	CHECK(tsip_winui_cfg::IsValidBlfExtension("sales_desk-1.a"));
	CHECK(tsip_winui_cfg::IsValidBlfExtension("sip:102@192.168.16.10"));
	CHECK(tsip_winui_cfg::IsValidBlfExtension("sip:102@pbx.example.com:5060"));

	// 2. Invalid extension formats
	CHECK(!tsip_winui_cfg::IsValidBlfExtension(""));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("101 102"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("101;dlginfo=p2p"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("<sip:101@pbx>"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("101?header=bad"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("101/path"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("101\n"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("sip:"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("sip:@192.168.1.1"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension("sip:101@"));
	CHECK(!tsip_winui_cfg::IsValidBlfExtension(std::string(64, '1')));

	// 3. Skip empty rows & default display names
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> drafts = {
		    {"   ", "  "},
		    {" 101 ", ""},
		    {"102", "  Support Desk  "},
		};
		auto res = tsip_winui_cfg::ValidateAndNormalizeBlfList(drafts);
		CHECK(res.ok);
		CHECK(res.normalized.size() == 2);
		CHECK(res.normalized[0].extension == "101");
		CHECK(res.normalized[0].name == "Ext 101");
		CHECK(res.normalized[1].extension == "102");
		CHECK(res.normalized[1].name == "Support Desk");
	}

	// 4. Reject named entry with missing extension
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> drafts = {
		    {"101", "Front Desk"},
		    {"   ", "Reception"},
		};
		auto res = tsip_winui_cfg::ValidateAndNormalizeBlfList(drafts);
		CHECK(!res.ok);
		CHECK(res.error.find("missing an extension") != std::string::npos);
	}

	// 5. Reject invalid extension characters
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> drafts = {
		    {"101;bad", "Bad Row"},
		};
		auto res = tsip_winui_cfg::ValidateAndNormalizeBlfList(drafts);
		CHECK(!res.ok);
		CHECK(res.error.find("Invalid BLF extension") != std::string::npos);
	}

	// 6. Reject duplicate extensions (numeric and case-insensitive URIs)
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> dupNumeric = {
		    {"105", "Dispatch"},
		    {" 105 ", "Dispatch 2"},
		};
		auto res1 = tsip_winui_cfg::ValidateAndNormalizeBlfList(dupNumeric);
		CHECK(!res1.ok);
		CHECK(res1.error.find("Duplicate BLF extension") != std::string::npos);

		std::vector<tsip_winui_cfg::BlfDraftItem> dupUri = {
		    {"sip:102@PBX.local", "Desk A"},
		    {"SIP:102@pbx.local", "Desk B"},
		};
		auto res2 = tsip_winui_cfg::ValidateAndNormalizeBlfList(dupUri);
		CHECK(!res2.ok);
		CHECK(res2.error.find("Duplicate BLF extension") != std::string::npos);
	}

	// 7. Repeated add / rename / remove sequence
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> list;
		for (int i = 0; i < 20; ++i) {
			list.push_back({std::to_string(200 + i), "User " + std::to_string(i)});
			auto added = tsip_winui_cfg::ValidateAndNormalizeBlfList(list);
			CHECK(added.ok);
			CHECK(added.normalized.size() == list.size());

			list.back().name = "Renamed " + std::to_string(i);
			auto renamed = tsip_winui_cfg::ValidateAndNormalizeBlfList(list);
			CHECK(renamed.ok);
			CHECK(renamed.normalized.back().name == "Renamed " + std::to_string(i));
		}
		while (!list.empty()) {
			list.pop_back();
			auto removed = tsip_winui_cfg::ValidateAndNormalizeBlfList(list);
			CHECK(removed.ok);
			CHECK(removed.normalized.size() == list.size());
		}
	}

	// 8. Legacy BLF migration (preserves extensions/names, deterministic People placement, never guesses Parking)
	{
		std::vector<tsip_winui_cfg::BlfDraftItem> legacy = {
		    {"105", "Chris"},
		    {"701", "Park 1"},
		    {"102", "Kevin"},
		    {"702", "Park 2"},
		};
		auto sc = tsip_winui_cfg::MigrateLegacyBlfs(legacy);
		CHECK(sc.locked);
		CHECK(sc.row_count == 5);
		CHECK(sc.people_heading == "PEOPLE");
		CHECK(sc.parking_heading == "PARKING");
		CHECK(sc.keys.size() == 4);
		for (int r = 0; r < 4; ++r) {
			const auto *k = tsip_winui_cfg::FindKeyAt(sc, r, 0);
			CHECK(k != nullptr);
			CHECK(k->group == tsip_winui_cfg::BlfGroup::People);
			CHECK(k->col == 0);
		}
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 1, 0)->extension == "701"); // Not auto-classified as Parking!
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 0, 1) == nullptr);
	}

	// 9. Fixed positions, empty slots (no auto-packing), move, swap, People <-> Parking
	{
		auto sc = tsip_winui_cfg::CreateDefaultSidecarLayout();
		CHECK(sc.locked);
		CHECK(sc.row_count == 5);
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 0, 0)->extension == "101");
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 1, 0)->extension == "102");
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 0, 1)->extension == "701");
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 1, 1)->extension == "702");

		// Remove row 0 col 0 -> row 1 col 0 MUST stay at (1,0), NOT shift to (0,0)
		CHECK(tsip_winui_cfg::RemoveKeyAt(sc, 0, 0));
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 0, 0) == nullptr);
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 1, 0)->extension == "102");

		// Move (1,0) into empty Parking slot (3,1) -> updates group to Parking
		const std::string movedId = tsip_winui_cfg::FindKeyAt(sc, 1, 0)->id;
		CHECK(tsip_winui_cfg::MoveOrSwapKey(sc, 1, 0, 3, 1));
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 1, 0) == nullptr);
		const auto *moved = tsip_winui_cfg::FindKeyAt(sc, 3, 1);
		CHECK(moved != nullptr && moved->id == movedId);
		CHECK(moved->group == tsip_winui_cfg::BlfGroup::Parking);

		// Swap (3,1) with occupied (0,1)
		CHECK(tsip_winui_cfg::MoveOrSwapKey(sc, 3, 1, 0, 1));
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 0, 1)->extension == "102");
		CHECK(tsip_winui_cfg::FindKeyAt(sc, 3, 1)->extension == "701");
	}

	// 10. Edit Save/Cancel, SubscriptionSetChanged, and Duplicate visual keys
	{
		auto committed = tsip_winui_cfg::CreateDefaultSidecarLayout();
		auto draft = committed;
		draft.locked = false;
		CHECK(tsip_winui_cfg::MoveOrSwapKey(draft, 0, 0, 4, 1));
		tsip_winui_cfg::SetColumnHeadings(draft, "STAFF", "PARK SLOTS");
		// Pure rearrange/rename/heading change MUST NOT trigger SIP resubscription
		CHECK(!tsip_winui_cfg::SubscriptionSetChanged(committed, draft));

		// Adding a duplicate visual key of "101" also keeps the unique subscription set identical
		std::string err;
		CHECK(tsip_winui_cfg::SetKeyAt(draft, 2, 0, "101", "Desk Copy", tsip_winui_cfg::BlfClickAction::DialOnly, err));
		CHECK(!tsip_winui_cfg::SubscriptionSetChanged(committed, draft));
		auto subs = tsip_winui_cfg::BuildUniqueSubscriptions(draft);
		int count101 = 0;
		for (const auto &s : subs) {
			if (s == "101")
				++count101;
		}
		CHECK(count101 == 1);
		CHECK(tsip_winui_cfg::FindKeyIdsForExtension(draft, "101").size() == 2);

		// Adding a genuinely new extension triggers subscription update
		CHECK(tsip_winui_cfg::SetKeyAt(draft, 2, 1, "703", "Park 3", tsip_winui_cfg::BlfClickAction::Default, err));
		CHECK(tsip_winui_cfg::SubscriptionSetChanged(committed, draft));
	}

	// 11. Validation & repair of malformed, duplicate, or out-of-range positions + RemoveLastRow guard
	{
		tsip_winui_cfg::BlfSidecarLayout bad;
		bad.row_count = 3;
		bad.people_heading = "   ";
		bad.parking_heading = "";
		bad.keys.push_back({"k1", "105", "Chris", tsip_winui_cfg::BlfGroup::People, 0, 0});
		bad.keys.push_back({"k1", "106", "Pat", tsip_winui_cfg::BlfGroup::People, 0, 0}); // dup id + dup slot
		bad.keys.push_back({"", "bad;ext", "Bad", tsip_winui_cfg::BlfGroup::People, 1, 0}); // invalid ext
		bad.keys.push_back({"k4", "701", "Park 1", tsip_winui_cfg::BlfGroup::Parking, 10, 1}); // out-of-range row

		auto rep = tsip_winui_cfg::ValidateAndRepairLayout(bad);
		CHECK(rep.dropped_invalid == 1);
		CHECK(rep.relocated_conflicts == 1);
		CHECK(bad.people_heading == "PEOPLE");
		CHECK(bad.parking_heading == "PARKING");
		CHECK(bad.row_count >= 11);
		CHECK(bad.keys.size() == 3);
		CHECK(tsip_winui_cfg::FindKeyAt(bad, 0, 0)->extension == "105");
		CHECK(tsip_winui_cfg::FindKeyAt(bad, 10, 1)->extension == "701");

		// RemoveLastRow blocked while row 10 is occupied
		std::string err;
		CHECK(!tsip_winui_cfg::RemoveLastRow(bad, err));
		CHECK(tsip_winui_cfg::RemoveKeyAt(bad, 10, 1));
		CHECK(tsip_winui_cfg::RemoveLastRow(bad, err));
	}

	// 12. Repeated layout editing stress loop (50 cycles)
	{
		tsip_winui_cfg::BlfSidecarLayout sc = tsip_winui_cfg::CreateDefaultSidecarLayout();
		for (int i = 0; i < 50; ++i) {
			std::string err;
			CHECK(tsip_winui_cfg::SetKeyAt(sc, 2, 0, std::to_string(200 + i), "Temp", tsip_winui_cfg::BlfClickAction::Default, err));
			CHECK(tsip_winui_cfg::MoveOrSwapKey(sc, 2, 0, 4, 1));
			CHECK(tsip_winui_cfg::MoveOrSwapKey(sc, 4, 1, 2, 0));
			CHECK(tsip_winui_cfg::RemoveKeyAt(sc, 2, 0));
			auto rep = tsip_winui_cfg::ValidateAndRepairLayout(sc);
			CHECK(rep.dropped_invalid == 0 && rep.relocated_conflicts == 0);
		}
	}

	// 13. BLF-only export/import round-trip (fixed positions, empty slots, click_action, password/device exclusion)
	{
		tsip_winui_cfg::BlfSidecarLayout sc = tsip_winui_cfg::CreateDefaultSidecarLayout();
		std::string err;
		tsip_winui_cfg::RemoveKeyAt(sc, 0, 0);
		CHECK(tsip_winui_cfg::SetKeyAt(sc, 3, 1, "705", "Park 5", tsip_winui_cfg::BlfClickAction::BlindTransfer, err));
		sc.locked = true;

		const std::string json = tsip_winui_cfg::ExportBlfLayoutJson(sc, 1);
		CHECK(json.find("\"config_type\": \"blf_layout\"") != std::string::npos);
		CHECK(json.find("password") == std::string::npos);
		CHECK(json.find("mic_id") == std::string::npos);
		CHECK(json.find("speaker_id") == std::string::npos);
		CHECK(json.find("ringtone_device_id") == std::string::npos);

		auto parsed = tsip_winui_cfg::ParseAndValidateBlfLayoutImport(json);
		CHECK(parsed.ok);
		CHECK(parsed.schema_version == tsip_winui_cfg::kConfigSchemaVersion);
		CHECK(parsed.has_blf_click_mode && parsed.blf_click_mode == 1);
		CHECK(parsed.sidecar.row_count == sc.row_count);
		CHECK(tsip_winui_cfg::FindKeyAt(parsed.sidecar, 0, 0) == nullptr);
		const auto *p5 = tsip_winui_cfg::FindKeyAt(parsed.sidecar, 3, 1);
		CHECK(p5 != nullptr && p5->extension == "705" && p5->display_name == "Park 5");
		CHECK(p5->click_action == tsip_winui_cfg::BlfClickAction::BlindTransfer);
	}

	// 14. Full configuration export/import round-trip & exclusion of passwords/device IDs
	{
		tsip_winui_cfg::FullExportConfig cfg;
		cfg.account = {"192.168.16.10", 5060, "tcp", "proxy.local", "104", "auth104", "Bailey"};
		cfg.ui = {2, 1};
		cfg.sounds = {true, 65, false, true, true};
		cfg.sidecar = tsip_winui_cfg::CreateDefaultSidecarLayout();

		const std::string json = tsip_winui_cfg::ExportFullConfigJson(cfg);
		CHECK(json.find("\"config_type\": \"full_config\"") != std::string::npos);
		CHECK(json.find("password") == std::string::npos);
		CHECK(json.find("token") == std::string::npos);
		CHECK(json.find("mic_id") == std::string::npos);
		CHECK(json.find("speaker_id") == std::string::npos);
		CHECK(json.find("ringtone_device_id") == std::string::npos);

		auto parsed = tsip_winui_cfg::ParseAndValidateFullConfigImport(json);
		CHECK(parsed.ok);
		CHECK(parsed.account.server == "192.168.16.10");
		CHECK(parsed.account.port == 5060);
		CHECK(parsed.account.transport == "tcp");
		CHECK(parsed.account.proxy == "proxy.local");
		CHECK(parsed.account.user == "104");
		CHECK(parsed.account.auth_user == "auth104");
		CHECK(parsed.account.display_name == "Bailey");
		CHECK(parsed.ui.theme_mode == 2);
		CHECK(parsed.ui.blf_click_mode == 1);
		CHECK(parsed.sounds.ringtone_volume == 65);
		CHECK(!parsed.sounds.keypad_sounds_enabled);
		CHECK(parsed.sidecar.keys.size() == 4);
	}

	// 15. Malformed, oversized, unsupported schema, wrong type, untrusted fields, duplicate/conflict detection
	{
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport("{not valid json").ok);
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport("").ok);

		std::string huge(tsip_winui_cfg::kMaxConfigImportBytes + 64, ' ');
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport(huge).ok);

		const std::string futureVer = R"({"schema_version":99,"config_type":"blf_layout","blf_sidecar":{"row_count":5,"keys":[]}})";
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport(futureVer).ok);

		// Wrong config_type
		auto fullCfg = tsip_winui_cfg::ExportFullConfigJson(tsip_winui_cfg::FullExportConfig{});
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport(fullCfg).ok);
		auto blfCfg = tsip_winui_cfg::ExportBlfLayoutJson(tsip_winui_cfg::CreateDefaultSidecarLayout(), 0);
		CHECK(!tsip_winui_cfg::ParseAndValidateFullConfigImport(blfCfg).ok);

		// Missing required field
		const std::string missingAcct = R"({"schema_version":3,"config_type":"full_config","blf_sidecar":{"row_count":5,"keys":[]}})";
		CHECK(!tsip_winui_cfg::ParseAndValidateFullConfigImport(missingAcct).ok);

		// Duplicate key ID
		const std::string dupId = R"({"schema_version":3,"config_type":"blf_layout","blf_sidecar":{"row_count":5,"keys":[{"id":"k1","ext":"101","name":"A","row":0,"col":0},{"id":"k1","ext":"102","name":"B","row":1,"col":0}]}})";
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport(dupId).ok);

		// Conflicting slot position
		const std::string conflictSlot = R"({"schema_version":3,"config_type":"blf_layout","blf_sidecar":{"row_count":5,"keys":[{"id":"k1","ext":"101","name":"A","row":0,"col":0},{"id":"k2","ext":"102","name":"B","row":0,"col":0}]}})";
		CHECK(!tsip_winui_cfg::ParseAndValidateBlfLayoutImport(conflictSlot).ok);

		// Legacy v2 with group="parking" and no col + untrusted password/mic_id stripped with warning
		const std::string legacyWithUntrusted = R"({"schema_version":2,"config_type":"blf_layout","password":"secret","mic_id":"dev123","blf_sidecar":{"row_count":5,"keys":[{"id":"k1","ext":"701","name":"Park 1","group":"parking","row":0}]}})";
		auto legacyRes = tsip_winui_cfg::ParseAndValidateBlfLayoutImport(legacyWithUntrusted);
		CHECK(legacyRes.ok);
		CHECK(!legacyRes.warnings.empty());
		const auto *pk = tsip_winui_cfg::FindKeyAt(legacyRes.sidecar, 0, 1);
		CHECK(pk != nullptr && pk->extension == "701");

		// Subscription stability on layout-only import (reordered keys, same extensions)
		auto orig = tsip_winui_cfg::CreateDefaultSidecarLayout();
		auto reordered = orig;
		tsip_winui_cfg::MoveOrSwapKey(reordered, 0, 0, 4, 1);
		auto impReordered = tsip_winui_cfg::ParseAndValidateBlfLayoutImport(tsip_winui_cfg::ExportBlfLayoutJson(reordered, 0));
		CHECK(impReordered.ok);
		CHECK(!tsip_winui_cfg::SubscriptionSetChanged(orig, impReordered.sidecar));
	}

	// 16. Import backup helper
	{
		namespace fs = std::filesystem;
		fs::path tmpDir = fs::temp_directory_path() / "tsip_cfg_backup_test";
		std::error_code ec;
		fs::create_directories(tmpDir, ec);
		fs::path settingsFile = tmpDir / "settings.json";
		{
			std::ofstream ofs(settingsFile, std::ios::binary | std::ios::trunc);
			ofs << "{\"server\":\"10.0.0.1\"}";
		}
		fs::path bakPath;
		std::string err;
		CHECK(tsip_winui_cfg::BackupSettingsFile(settingsFile, bakPath, err));
		CHECK(!bakPath.empty() && fs::exists(bakPath, ec));
		fs::remove_all(tmpDir, ec);
	}

	// 17. Sidecar density enum, row heights, and export/import round-trip
	{
		CHECK(tsip_winui_cfg::SidecarRowHeightPx(tsip_winui_cfg::BlfDensity::Compact) == 44);
		CHECK(tsip_winui_cfg::SidecarRowHeightPx(tsip_winui_cfg::BlfDensity::Standard) == 60);
		CHECK(tsip_winui_cfg::SidecarRowHeightPx(tsip_winui_cfg::BlfDensity::Large) == 76);

		tsip_winui_cfg::BlfDensity d = tsip_winui_cfg::BlfDensity::Standard;
		CHECK(tsip_winui_cfg::ParseDensityString("compact", d) && d == tsip_winui_cfg::BlfDensity::Compact);
		CHECK(tsip_winui_cfg::ParseDensityString("LARGE", d) && d == tsip_winui_cfg::BlfDensity::Large);
		CHECK(!tsip_winui_cfg::ParseDensityString("huge", d));

		auto sc = tsip_winui_cfg::CreateDefaultSidecarLayout();
		sc.density = tsip_winui_cfg::BlfDensity::Compact;
		const std::string blfJson = tsip_winui_cfg::ExportBlfLayoutJson(sc, 0);
		CHECK(blfJson.find("\"density\": \"compact\"") != std::string::npos);
		auto parsedBlf = tsip_winui_cfg::ParseAndValidateBlfLayoutImport(blfJson);
		CHECK(parsedBlf.ok && parsedBlf.sidecar.density == tsip_winui_cfg::BlfDensity::Compact);

		tsip_winui_cfg::FullExportConfig fcfg;
		fcfg.account.server = "pbx.local";
		fcfg.account.user = "104";
		fcfg.sidecar = sc;
		fcfg.sidecar.density = tsip_winui_cfg::BlfDensity::Large;
		const std::string fullJson = tsip_winui_cfg::ExportFullConfigJson(fcfg);
		auto parsedFull = tsip_winui_cfg::ParseAndValidateFullConfigImport(fullJson);
		CHECK(parsedFull.ok && parsedFull.sidecar.density == tsip_winui_cfg::BlfDensity::Large);

		// Backward compatibility: omitted density defaults to Standard
		const std::string noDensity = R"({"schema_version":3,"config_type":"blf_layout","blf_sidecar":{"row_count":5,"keys":[]}})";
		auto parsedDefault = tsip_winui_cfg::ParseAndValidateBlfLayoutImport(noDensity);
		CHECK(parsedDefault.ok && parsedDefault.sidecar.density == tsip_winui_cfg::BlfDensity::Standard);
	}

	// 12. v0.5.0 Mixed BLF + Speed Dial keys, subscription exclusion, and full config round-trip
	{
		tsip_winui_cfg::BlfSidecarLayout mixed;
		std::string err;
		CHECK(tsip_winui_cfg::SetKeyAt(mixed, 0, 0, "105", "Chris", tsip_winui_cfg::BlfClickAction::Default, err,
		                               tsip_winui_cfg::SidecarKeyType::Blf));
		CHECK(tsip_winui_cfg::SetKeyAt(mixed, 0, 1, "*97", "Voicemail", tsip_winui_cfg::BlfClickAction::DialOnly, err,
		                               tsip_winui_cfg::SidecarKeyType::SpeedDial, "Check messages"));
		CHECK(tsip_winui_cfg::SetKeyAt(mixed, 1, 0, "+16305550199", "Main Office", tsip_winui_cfg::BlfClickAction::DialOnly, err,
		                               tsip_winui_cfg::SidecarKeyType::SpeedDial, "Reception"));

		auto subs = tsip_winui_cfg::BuildUniqueSubscriptions(mixed);
		CHECK(subs.size() == 1 && subs[0] == "105"); // Speed Dial keys must NEVER create SIP SUBSCRIBE

		tsip_winui_cfg::FullExportConfig fcfg;
		fcfg.account.server = "pbx.cws.local";
		fcfg.account.user = "104";
		fcfg.account.voicemail_dial = "*98";
		fcfg.account.mwi_enabled = true;
		fcfg.account.mwi_mailbox = "104";
		fcfg.account.mwi_notify_enabled = false;
		fcfg.sounds.call_volume = 65;
		fcfg.sidecar = mixed;
		const std::string fullJson = tsip_winui_cfg::ExportFullConfigJson(fcfg);
		CHECK(fullJson.find("password") == std::string::npos);
		CHECK(fullJson.find("mic_id") == std::string::npos);
		CHECK(fullJson.find("speaker_id") == std::string::npos);

		auto parsed = tsip_winui_cfg::ParseAndValidateFullConfigImport(fullJson);
		CHECK(parsed.ok);
		CHECK(parsed.account.voicemail_dial == "*98");
		CHECK(parsed.account.mwi_enabled == true);
		CHECK(parsed.account.mwi_mailbox == "104");
		CHECK(parsed.account.mwi_notify_enabled == false);
		CHECK(parsed.sounds.call_volume == 65);
		CHECK(parsed.unique_subscription_count == 1);
		CHECK(parsed.sidecar.keys.size() == 3);
		const auto *sdKey = tsip_winui_cfg::FindKeyAt(parsed.sidecar, 0, 1);
		CHECK(sdKey && sdKey->key_type == tsip_winui_cfg::SidecarKeyType::SpeedDial && sdKey->description == "Check messages");
	}

	std::printf("ALL BLF CONFIG & SIDECAR TESTS PASSED\n");
	return 0;
}
