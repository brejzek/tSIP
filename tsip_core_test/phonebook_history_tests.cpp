#include "BlfSidecarModel.h"
#include "CallHistoryModel.h"
#include "ContactMatching.h"
#include "PhonebookModel.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#undef assert
#define assert(expr)                                                               \
	do {                                                                           \
		if (!(expr)) {                                                             \
			std::cerr << "FAIL: " << #expr << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
			std::exit(1);                                                          \
		}                                                                          \
	} while (0)

using namespace tsip_winui_dir;

static void test_phonebook_crud_persistence_and_corruption_recovery() {
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tsip_m4ab_pb_test";
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);
	const std::filesystem::path path = dir / "phonebook.json";

	PhonebookStore store;
	PhonebookContact c1;
	c1.display_name = "Alice Smith";
	c1.company = "Acme Corp";
	c1.department = "Support";
	c1.email = "alice@acme.com";
	c1.numbers.push_back({"Extension", "105", true});
	c1.numbers.push_back({"Mobile", "+1 (555) 234-5678", false});
	std::string id1 = store.Add(c1);
	assert(!id1.empty());
	assert(store.Contacts().size() == 1);

	assert(store.SaveAtomic(path));

	PhonebookStore reloaded;
	assert(reloaded.Load(path));
	assert(reloaded.Contacts().size() == 1);
	const auto *got = reloaded.FindById(id1);
	assert(got != nullptr);
	assert(got->display_name == "Alice Smith");
	assert(got->numbers.size() == 2);
	assert(got->numbers[0].is_internal);

	// Update
	PhonebookContact upd = *got;
	upd.department = "Engineering";
	assert(reloaded.Update(upd));
	assert(reloaded.Search("engineering").size() == 1);
	assert(reloaded.Search("5552345678").size() == 1);

	// Delete
	assert(reloaded.Delete(id1));
	assert(reloaded.Contacts().empty());

	// Corruption recovery
	{
		std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
		ofs << "{corrupt json!!!";
	}
	std::string warn;
	assert(!reloaded.Load(path, &warn));
	assert(!warn.empty());
	assert(reloaded.Contacts().empty());

	std::filesystem::remove_all(dir, ec);
	std::cout << "[PASS] Phonebook CRUD, search, atomic persistence, and corruption recovery\n";
}

static void test_csv_rfc4180_and_duplicate_policies() {
	PhonebookStore store;
	PhonebookContact c1;
	c1.display_name = "Doe, \"Jane\"";
	c1.company = "Line1\nLine2 Corp";
	c1.department = "Sales";
	c1.email = "jane@corp.local";
	c1.numbers.push_back({"Extension", "102", true});
	c1.numbers.push_back({"Work", "+44 20 7946 0958", false});
	c1.numbers.push_back({"Other", "sip:jane@pbx.local", false});
	store.Add(c1);

	std::string csv = ExportContactsCsv(store.Contacts());
	assert(csv.find("password") == std::string::npos);
	assert(csv.find("\"Doe, \"\"Jane\"\"\"") != std::string::npos);

	// Round-trip with UTF-8 BOM + duplicate Skip / Update / KeepBoth
	std::string bomCsv = std::string("\xEF\xBB\xBF") + csv;
	auto prev = PreviewContactsCsvImport(bomCsv, store.Contacts());
	assert(prev.ok);
	assert(prev.imported_count == 1);
	assert(prev.duplicate_count == 1);
	assert(prev.valid_contacts[0].display_name == "Doe, \"Jane\"");
	assert(prev.valid_contacts[0].company == "Line1\nLine2 Corp");
	assert(prev.valid_contacts[0].numbers.size() == 3);

	PhonebookStore sSkip = store;
	auto rSkip = ApplyContactsCsvImport(sSkip, prev, CsvDuplicatePolicy::Skip);
	assert(rSkip.skipped == 1 && sSkip.Contacts().size() == 1);

	PhonebookStore sKeep = store;
	auto rKeep = ApplyContactsCsvImport(sKeep, prev, CsvDuplicatePolicy::KeepBoth);
	assert(rKeep.added == 1 && sKeep.Contacts().size() == 2);

	PhonebookStore sUpd = store;
	auto rUpd = ApplyContactsCsvImport(sUpd, prev, CsvDuplicatePolicy::Update);
	assert(rUpd.updated == 1 && sUpd.Contacts().size() == 1);

	std::cout << "[PASS] RFC 4180 CSV round-trip, UTF-8 BOM, multi-number, and duplicate policies\n";
}

static void test_contact_matching_and_ambiguity() {
	std::vector<PhonebookContact> contacts;
	{
		PhonebookContact c;
		c.id = "c-1";
		c.display_name = "Chris";
		c.numbers.push_back({"Extension", "105", true});
		c.numbers.push_back({"Work", "+1 (555) 111-2222", false});
		c.numbers.push_back({"Other", "sip:chris@alpha.example", false});
		contacts.push_back(c);
	}
	{
		PhonebookContact c;
		c.id = "c-2";
		c.display_name = "Alex";
		c.numbers.push_back({"Work", "555-999-0000", false});
		contacts.push_back(c);
	}
	{
		PhonebookContact c;
		c.id = "c-3";
		c.display_name = "Bob";
		c.numbers.push_back({"Mobile", "(555) 999-0000", false});
		contacts.push_back(c);
	}

	auto mExt = MatchContactNumber(contacts, "sip:105@192.168.16.10:5060");
	assert(mExt.kind == ContactMatchKind::ExactExtension);
	assert(mExt.contact_id == "c-1");

	auto mNorm = MatchContactNumber(contacts, "5551112222");
	assert(mNorm.kind == ContactMatchKind::UniqueNormalized);
	assert(mNorm.contact_id == "c-1");

	// SIP domain distinction
	auto mSipOk = MatchContactNumber(contacts, "sip:chris@alpha.example");
	assert(mSipOk.kind == ContactMatchKind::ExactExtension);
	auto mSipWrongDom = MatchContactNumber(contacts, "sip:chris@beta.example");
	assert(mSipWrongDom.kind == ContactMatchKind::None);

	// Ambiguous match across c-2 and c-3
	auto mAmb = MatchContactNumber(contacts, "5559990000");
	assert(mAmb.kind == ContactMatchKind::Ambiguous);

	std::cout << "[PASS] Contact matching (exact ext, normalized, SIP domain, ambiguity)\n";
}

static void test_call_history_persistence_dedup_retention_and_live_lookup() {
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tsip_m4ab_hist_test";
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);
	const std::filesystem::path path = dir / "call_history.json";

	CallHistoryStore hist(3); // small cap for retention test
	CallHistoryRecord r1;
	r1.id = "h-1-1";
	r1.call_uid = 1;
	r1.direction = TSIP_CALL_DIR_INBOUND;
	r1.disposition = TSIP_CALL_DISP_MISSED;
	r1.peer_uri = "sip:105@192.168.16.10";
	r1.peer_display = "Old Caller ID";
	r1.started_utc_ms = 1700000000000ULL;
	assert(hist.AddOrDeduplicate(r1));
	// Duplicate ID/UID must be rejected
	assert(!hist.AddOrDeduplicate(r1));

	// Declined / Canceled / Answered Elsewhere must NOT count as Missed
	for (auto disp : {TSIP_CALL_DISP_DECLINED, TSIP_CALL_DISP_CALLER_CANCELED, TSIP_CALL_DISP_ANSWERED_ELSEWHERE}) {
		CallHistoryRecord rx;
		rx.id = "h-1-" + std::to_string(static_cast<int>(disp));
		rx.direction = TSIP_CALL_DIR_INBOUND;
		rx.disposition = disp;
		rx.peer_uri = "sip:102@192.168.16.10";
		hist.AddOrDeduplicate(rx);
	}
	assert(hist.Records().size() == 3); // bounded by max_records=3
	assert(hist.MissedCount() == 0);    // r1 was evicted by 3 newer records

	// Add missed again and persist
	r1.id = "h-1-missed";
	hist.AddOrDeduplicate(r1);
	assert(hist.MissedCount() == 1);
	assert(hist.SaveAtomic(path));

	CallHistoryStore reloaded(1000);
	assert(reloaded.Load(path));
	assert(reloaded.MissedCount() == 1);

	// Live contact lookup updates displayed name without mutating raw peer_display
	std::vector<PhonebookContact> contacts;
	PhonebookContact c;
	c.id = "c-105";
	c.display_name = "Chris Updated";
	c.numbers.push_back({"Extension", "105", true});
	contacts.push_back(c);

	auto rows = reloaded.FilterAndSearch(CallHistoryFilter::Missed, "chris", contacts);
	assert(rows.size() == 1);
	assert(rows[0].resolved_name == "Chris Updated");
	assert(rows[0].record.peer_display == "Old Caller ID");

	std::filesystem::remove_all(dir, ec);
	std::cout << "[PASS] CallHistory persistence, UID deduplication, retention, missed count, live lookup\n";
}

static void test_phonebook_to_blf_slot_rules() {
	auto layout = tsip_winui_cfg::CreateDefaultSidecarLayout();
	auto prev = layout;
	// Adding to empty slot r1,c0 preserves existing keys and only changes subscription set when new ext added
	assert(tsip_winui_cfg::FindKeyAt(layout, 2, 0) == nullptr);
	std::string err;
	assert(tsip_winui_cfg::SetKeyAt(layout, 2, 0, "108", "Support Desk", tsip_winui_cfg::BlfClickAction::Default, err));
	assert(tsip_winui_cfg::FindKeyAt(layout, 2, 0) != nullptr);
	assert(tsip_winui_cfg::SubscriptionSetChanged(prev, layout));

	std::cout << "[PASS] Phonebook-to-BLF slot placement and subscription delta detection\n";
}

int main() {
	test_phonebook_crud_persistence_and_corruption_recovery();
	test_csv_rfc4180_and_duplicate_policies();
	test_contact_matching_and_ambiguity();
	test_call_history_persistence_dedup_retention_and_live_lookup();
	test_phonebook_to_blf_slot_rules();
	std::cout << "ALL MILESTONE 4A+4B PHONEBOOK & HISTORY TESTS PASSED\n";
	return 0;
}
