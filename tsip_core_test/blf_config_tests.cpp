#include "BlfConfigHelper.h"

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

	std::printf("ALL BLF CONFIG TESTS PASSED\n");
	return 0;
}
