#pragma once

#include "tsip_core.h"
#include "ConfigExportImport.h"
#include "ContactMatching.h"
#include "WindowsCredentialStore.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace tsip_winui_dir {

enum class CallHistoryFilter {
	All = 0,
	Missed = 1,
	Incoming = 2,
	Outgoing = 3
};

struct CallHistoryRecord {
	std::string id; // Stable ID: "<session_tag>:<call_uid>" or persisted ID
	int account_id{0};
	uint32_t call_uid{0};
	tsip_call_direction_t direction{TSIP_CALL_DIR_UNKNOWN};
	tsip_call_disposition_t disposition{TSIP_CALL_DISP_UNKNOWN};
	std::string peer_uri;
	std::string peer_display;
	int sip_code{0};
	std::string reason;
	uint64_t started_utc_ms{0};
	uint64_t connected_utc_ms{0};
	uint64_t ended_utc_ms{0};
	uint32_t duration_sec{0};
};

struct CallHistoryViewRow {
	CallHistoryRecord record;
	std::string resolved_name;
	std::string raw_number;
	std::string matched_contact_id;
	bool has_contact_match{false};
};

inline const char *DirectionToString(tsip_call_direction_t d) {
	switch (d) {
	case TSIP_CALL_DIR_INBOUND: return "inbound";
	case TSIP_CALL_DIR_OUTBOUND: return "outbound";
	default: return "unknown";
	}
}

inline tsip_call_direction_t ParseDirectionString(const std::string &s) {
	if (s == "inbound")
		return TSIP_CALL_DIR_INBOUND;
	if (s == "outbound")
		return TSIP_CALL_DIR_OUTBOUND;
	return TSIP_CALL_DIR_UNKNOWN;
}

inline const char *DispositionToString(tsip_call_disposition_t d) {
	switch (d) {
	case TSIP_CALL_DISP_ANSWERED: return "answered";
	case TSIP_CALL_DISP_MISSED: return "missed";
	case TSIP_CALL_DISP_DECLINED: return "declined";
	case TSIP_CALL_DISP_CALLER_CANCELED: return "caller_canceled";
	case TSIP_CALL_DISP_OUTBOUND_CANCELED: return "outbound_canceled";
	case TSIP_CALL_DISP_FAILED: return "failed";
	case TSIP_CALL_DISP_ANSWERED_ELSEWHERE: return "answered_elsewhere";
	default: return "unknown";
	}
}

inline tsip_call_disposition_t ParseDispositionString(const std::string &s) {
	if (s == "answered") return TSIP_CALL_DISP_ANSWERED;
	if (s == "missed") return TSIP_CALL_DISP_MISSED;
	if (s == "declined") return TSIP_CALL_DISP_DECLINED;
	if (s == "caller_canceled") return TSIP_CALL_DISP_CALLER_CANCELED;
	if (s == "outbound_canceled") return TSIP_CALL_DISP_OUTBOUND_CANCELED;
	if (s == "failed") return TSIP_CALL_DISP_FAILED;
	if (s == "answered_elsewhere") return TSIP_CALL_DISP_ANSWERED_ELSEWHERE;
	return TSIP_CALL_DISP_UNKNOWN;
}

inline std::string DispositionDisplayLabel(tsip_call_disposition_t d) {
	switch (d) {
	case TSIP_CALL_DISP_ANSWERED: return "Answered";
	case TSIP_CALL_DISP_MISSED: return "Missed";
	case TSIP_CALL_DISP_DECLINED: return "Declined";
	case TSIP_CALL_DISP_CALLER_CANCELED: return "Caller Canceled";
	case TSIP_CALL_DISP_OUTBOUND_CANCELED: return "Canceled";
	case TSIP_CALL_DISP_FAILED: return "Failed";
	case TSIP_CALL_DISP_ANSWERED_ELSEWHERE: return "Answered Elsewhere";
	default: return "Unclassified";
	}
}

class CallHistoryStore {
public:
	static constexpr int kSchemaVersion = 1;
	static constexpr size_t kDefaultMaxRecords = 1000;

	explicit CallHistoryStore(size_t max_records = kDefaultMaxRecords)
	    : m_max_records(max_records > 0 ? max_records : kDefaultMaxRecords) {}

	void SetMaxRecords(size_t max_records) {
		m_max_records = max_records > 0 ? max_records : kDefaultMaxRecords;
		EnforceRetention();
	}

	size_t MaxRecords() const { return m_max_records; }
	const std::vector<CallHistoryRecord> &Records() const { return m_records; }

	void Clear() {
		m_records.clear();
	}

	bool AddOrDeduplicate(CallHistoryRecord rec) {
		if (rec.id.empty()) {
			rec.id = "h-" + std::to_string(rec.started_utc_ms) + "-" + std::to_string(rec.call_uid);
		}
		if (rec.connected_utc_ms > 0 && rec.ended_utc_ms >= rec.connected_utc_ms && rec.duration_sec == 0) {
			rec.duration_sec = static_cast<uint32_t>((rec.ended_utc_ms - rec.connected_utc_ms) / 1000ULL);
		}
		for (const auto &existing : m_records) {
			if (existing.id == rec.id)
				return false;
		}
		m_records.insert(m_records.begin(), std::move(rec));
		EnforceRetention();
		return true;
	}

	size_t MissedCount() const {
		size_t cnt = 0;
		for (const auto &r : m_records) {
			if (r.disposition == TSIP_CALL_DISP_MISSED)
				++cnt;
		}
		return cnt;
	}

	std::vector<CallHistoryViewRow> FilterAndSearch(CallHistoryFilter filter,
	                                                const std::string &query,
	                                                const std::vector<PhonebookContact> &contacts) const {
		const std::string q = match_detail::ToLowerAscii(match_detail::TrimAscii(query));
		const std::string q_norm = NormalizePhoneNumber(q);
		std::vector<CallHistoryViewRow> out;

		for (const auto &r : m_records) {
			if (filter == CallHistoryFilter::Missed && r.disposition != TSIP_CALL_DISP_MISSED)
				continue;
			if (filter == CallHistoryFilter::Incoming && r.direction != TSIP_CALL_DIR_INBOUND)
				continue;
			if (filter == CallHistoryFilter::Outgoing && r.direction != TSIP_CALL_DIR_OUTBOUND)
				continue;

			CallHistoryViewRow row;
			row.record = r;
			row.raw_number = ExtractDialableTarget(r.peer_uri);
			if (row.raw_number.empty())
				row.raw_number = r.peer_uri;

			auto m = MatchContactNumber(contacts, r.peer_uri);
			if (m.kind == ContactMatchKind::ExactExtension || m.kind == ContactMatchKind::UniqueNormalized) {
				row.has_contact_match = true;
				row.matched_contact_id = m.contact_id;
				row.resolved_name = m.display_name;
			} else {
				row.resolved_name = !r.peer_display.empty() ? r.peer_display : row.raw_number;
			}

			if (!q.empty()) {
				bool hit = match_detail::ToLowerAscii(row.resolved_name).find(q) != std::string::npos ||
				           match_detail::ToLowerAscii(row.raw_number).find(q) != std::string::npos ||
				           match_detail::ToLowerAscii(r.peer_uri).find(q) != std::string::npos ||
				           match_detail::ToLowerAscii(r.peer_display).find(q) != std::string::npos;
				if (!hit && !q_norm.empty()) {
					hit = NormalizePhoneNumber(r.peer_uri).find(q_norm) != std::string::npos;
				}
				if (!hit)
					continue;
			}

			out.push_back(std::move(row));
		}
		return out;
	}

	std::string SerializeJson() const {
		std::ostringstream oss;
		oss << "{\n";
		oss << "  \"schema_version\": " << kSchemaVersion << ",\n";
		oss << "  \"max_records\": " << m_max_records << ",\n";
		oss << "  \"records\": [\n";
		for (size_t i = 0; i < m_records.size(); ++i) {
			const auto &r = m_records[i];
			oss << "    {\n";
			oss << "      \"id\": " << tsip_winui_cfg::detail::JsonEscape(r.id) << ",\n";
			oss << "      \"account_id\": " << r.account_id << ",\n";
			oss << "      \"call_uid\": " << r.call_uid << ",\n";
			oss << "      \"direction\": " << tsip_winui_cfg::detail::JsonEscape(DirectionToString(r.direction)) << ",\n";
			oss << "      \"disposition\": " << tsip_winui_cfg::detail::JsonEscape(DispositionToString(r.disposition)) << ",\n";
			oss << "      \"peer_uri\": " << tsip_winui_cfg::detail::JsonEscape(r.peer_uri) << ",\n";
			oss << "      \"peer_display\": " << tsip_winui_cfg::detail::JsonEscape(r.peer_display) << ",\n";
			oss << "      \"sip_code\": " << r.sip_code << ",\n";
			oss << "      \"reason\": " << tsip_winui_cfg::detail::JsonEscape(r.reason) << ",\n";
			oss << "      \"started_utc_ms\": " << r.started_utc_ms << ",\n";
			oss << "      \"connected_utc_ms\": " << r.connected_utc_ms << ",\n";
			oss << "      \"ended_utc_ms\": " << r.ended_utc_ms << ",\n";
			oss << "      \"duration_sec\": " << r.duration_sec << "\n";
			oss << "    }" << (i + 1 < m_records.size() ? "," : "") << "\n";
		}
		oss << "  ]\n";
		oss << "}\n";
		return oss.str();
	}

	bool Load(const std::filesystem::path &path, std::string *warn_out = nullptr) {
		m_records.clear();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return true;

		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) {
			if (warn_out)
				*warn_out = "Unable to open call_history.json.";
			return false;
		}
		std::ostringstream oss;
		oss << ifs.rdbuf();
		ifs.close();
		std::string text = oss.str();
		if (text.size() >= 3 &&
		    static_cast<unsigned char>(text[0]) == 0xEF &&
		    static_cast<unsigned char>(text[1]) == 0xBB &&
		    static_cast<unsigned char>(text[2]) == 0xBF) {
			text.erase(0, 3);
		}

		tsip_winui_cfg::detail::JsonValue root;
		std::string err;
		tsip_winui_cfg::detail::JsonParser parser(text);
		if (!parser.Parse(root, err) || root.type != tsip_winui_cfg::detail::JsonValue::Type::Object) {
			std::filesystem::path corrupt = path;
			corrupt += L".corrupt." + std::to_wstring(m_records.size());
			std::filesystem::rename(path, corrupt, ec);
			if (warn_out)
				*warn_out = "Corrupt call_history.json quarantined; recovered with empty history.";
			return false;
		}

		int max_r = 0;
		if (root.GetInt("max_records", max_r) && max_r > 0) {
			m_max_records = static_cast<size_t>(max_r);
		}

		const auto *arr = root.Get("records");
		if (arr && arr->type == tsip_winui_cfg::detail::JsonValue::Type::Array) {
			for (const auto &item : arr->arr_val) {
				if (item.type != tsip_winui_cfg::detail::JsonValue::Type::Object)
					continue;
				CallHistoryRecord r;
				item.GetString("id", r.id);
				item.GetInt("account_id", r.account_id);
				int uid = 0;
				if (item.GetInt("call_uid", uid) && uid >= 0)
					r.call_uid = static_cast<uint32_t>(uid);
				std::string dirStr, dispStr;
				if (item.GetString("direction", dirStr))
					r.direction = ParseDirectionString(dirStr);
				if (item.GetString("disposition", dispStr))
					r.disposition = ParseDispositionString(dispStr);
				item.GetString("peer_uri", r.peer_uri);
				item.GetString("peer_display", r.peer_display);
				item.GetInt("sip_code", r.sip_code);
				item.GetString("reason", r.reason);
				if (const auto *v = item.Get("started_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number && v->num_val > 0)
					r.started_utc_ms = static_cast<uint64_t>(v->num_val);
				if (const auto *v = item.Get("connected_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number && v->num_val > 0)
					r.connected_utc_ms = static_cast<uint64_t>(v->num_val);
				if (const auto *v = item.Get("ended_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number && v->num_val > 0)
					r.ended_utc_ms = static_cast<uint64_t>(v->num_val);
				int dur = 0;
				if (item.GetInt("duration_sec", dur) && dur >= 0)
					r.duration_sec = static_cast<uint32_t>(dur);
				if (!r.id.empty() || !r.peer_uri.empty()) {
					m_records.push_back(std::move(r));
				}
			}
		}
		EnforceRetention();
		return true;
	}

	bool SaveAtomic(const std::filesystem::path &path, std::string *err_out = nullptr) const {
		return tsip_win32::WindowsCredentialStore::WriteFileAtomic(path, SerializeJson(), err_out);
	}

private:
	void EnforceRetention() {
		if (m_records.size() > m_max_records) {
			m_records.resize(m_max_records);
		}
	}

	std::vector<CallHistoryRecord> m_records;
	size_t m_max_records{kDefaultMaxRecords};
};

} // namespace tsip_winui_dir
