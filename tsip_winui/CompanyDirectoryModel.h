#pragma once

#include "PhonebookModel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace tsip_winui_dir {

enum class ContactSource {
	Personal = 0,
	Company = 1
};

enum class ContactSourceFilter {
	All = 0,
	PersonalOnly = 1,
	CompanyOnly = 2
};

enum class CompanyDirectorySyncState {
	NotConfigured = 0,
	Current = 1,
	Stale = 2,
	Offline = 3,
	InvalidSource = 4
};

inline std::string SyncStateLabel(CompanyDirectorySyncState st) {
	switch (st) {
	case CompanyDirectorySyncState::Current: return "Current";
	case CompanyDirectorySyncState::Stale: return "Cached (Stale)";
	case CompanyDirectorySyncState::Offline: return "Offline (Using Cache)";
	case CompanyDirectorySyncState::InvalidSource: return "Invalid Source (Using Cache)";
	case CompanyDirectorySyncState::NotConfigured:
	default: return "Not Configured";
	}
}

struct CompanyDirectoryStatus {
	bool configured{false};
	bool loaded_from_live{false};
	bool loaded_from_cache{false};
	bool skipped_unchanged{false};
	CompanyDirectorySyncState sync_state{CompanyDirectorySyncState::NotConfigured};
	std::string source_path;
	std::string last_error;
	uint64_t last_updated_utc_ms{0};
	uint64_t last_synced_utc_ms{0};
	uint64_t source_mtime_utc_ms{0};
	uint64_t source_size{0};
	std::string source_sha256;
	size_t count{0};
};

namespace co_detail {

inline uint32_t RotR32(uint32_t v, unsigned n) {
	return (v >> n) | (v << (32 - n));
}

inline std::string ComputeSha256Hex(const std::string &data) {
	static constexpr uint32_t K[64] = {
	    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

	uint32_t h[8] = {
	    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
	    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

	const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8ULL;
	std::vector<uint8_t> msg(data.begin(), data.end());
	msg.push_back(0x80u);
	while ((msg.size() % 64) != 56) {
		msg.push_back(0x00u);
	}
	for (int i = 7; i >= 0; --i) {
		msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu));
	}

	for (size_t off = 0; off < msg.size(); off += 64) {
		uint32_t w[64]{};
		for (int i = 0; i < 16; ++i) {
			w[i] = (static_cast<uint32_t>(msg[off + i * 4]) << 24) |
			       (static_cast<uint32_t>(msg[off + i * 4 + 1]) << 16) |
			       (static_cast<uint32_t>(msg[off + i * 4 + 2]) << 8) |
			       static_cast<uint32_t>(msg[off + i * 4 + 3]);
		}
		for (int i = 16; i < 64; ++i) {
			uint32_t s0 = RotR32(w[i - 15], 7) ^ RotR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
			uint32_t s1 = RotR32(w[i - 2], 17) ^ RotR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
			w[i] = w[i - 16] + s0 + w[i - 7] + s1;
		}
		uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
		uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
		for (int i = 0; i < 64; ++i) {
			uint32_t S1 = RotR32(e, 6) ^ RotR32(e, 11) ^ RotR32(e, 25);
			uint32_t ch = (e & f) ^ ((~e) & g);
			uint32_t t1 = hh + S1 + ch + K[i] + w[i];
			uint32_t S0 = RotR32(a, 2) ^ RotR32(a, 13) ^ RotR32(a, 22);
			uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
			uint32_t t2 = S0 + maj;
			hh = g;
			g = f;
			f = e;
			e = d + t1;
			d = c;
			c = b;
			b = a;
			a = t1 + t2;
		}
		h[0] += a;
		h[1] += b;
		h[2] += c;
		h[3] += d;
		h[4] += e;
		h[5] += f;
		h[6] += g;
		h[7] += hh;
	}

	char hex[65]{};
	for (int i = 0; i < 8; ++i) {
		std::snprintf(hex + i * 8, 9, "%08x", h[i]);
	}
	return std::string(hex, 64);
}

inline uint64_t FileTimeToUtcMs(const std::filesystem::file_time_type &ft) {
	using namespace std::chrono;
	auto sctp = time_point_cast<milliseconds>(ft - std::filesystem::file_time_type::clock::now() + system_clock::now());
	auto ms = sctp.time_since_epoch().count();
	return (ms > 0) ? static_cast<uint64_t>(ms) : 0ULL;
}

} // namespace co_detail

class CompanyDirectoryStore {
public:
	static constexpr size_t kMaxCompanyCsvBytes = 4 * 1024 * 1024; // 4 MB safety cap

	const std::vector<PhonebookContact> &Contacts() const { return m_store.Contacts(); }
	const CompanyDirectoryStatus &Status() const { return m_status; }

	void Clear() {
		m_store.Clear();
		m_status = CompanyDirectoryStatus{};
	}

	bool LoadCache(const std::filesystem::path &cache_path, std::string &err_out) {
		std::ifstream ifs(cache_path, std::ios::binary);
		if (!ifs.is_open()) {
			err_out = "Company cache not found.";
			return false;
		}
		std::ostringstream oss;
		oss << ifs.rdbuf();
		const std::string raw = oss.str();

		std::string loadErr;
		if (!m_store.Load(cache_path, &loadErr)) {
			err_out = loadErr;
			return false;
		}

		// Parse optional v0.5.0 cache metadata from JSON envelope
		tsip_winui_cfg::detail::JsonValue root;
		std::string parseErr;
		if (tsip_winui_cfg::detail::JsonParser(raw).Parse(root, parseErr) &&
		    root.type == tsip_winui_cfg::detail::JsonValue::Type::Object) {
			root.GetString("source_path", m_status.source_path);
			root.GetString("source_sha256", m_status.source_sha256);
			int64_t mtime = 0, sz = 0, synced = 0;
			if (const auto *v = root.Get("source_mtime_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number)
				mtime = static_cast<int64_t>(v->num_val);
			if (const auto *v = root.Get("source_size"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number)
				sz = static_cast<int64_t>(v->num_val);
			if (const auto *v = root.Get("last_synced_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number)
				synced = static_cast<int64_t>(v->num_val);
			m_status.source_mtime_utc_ms = (mtime > 0) ? static_cast<uint64_t>(mtime) : 0ULL;
			m_status.source_size = (sz > 0) ? static_cast<uint64_t>(sz) : 0ULL;
			m_status.last_synced_utc_ms = (synced > 0) ? static_cast<uint64_t>(synced) : 0ULL;
			m_status.last_updated_utc_ms = m_status.last_synced_utc_ms;
		}

		m_status.count = m_store.Contacts().size();
		m_status.loaded_from_cache = !m_store.Contacts().empty();
		m_status.loaded_from_live = false;
		m_status.skipped_unchanged = false;
		m_status.sync_state = m_store.Contacts().empty()
		                          ? CompanyDirectorySyncState::NotConfigured
		                          : CompanyDirectorySyncState::Stale;
		return true;
	}

	bool SaveCache(const std::filesystem::path &cache_path, std::string &err_out) const {
		std::string inner = m_store.SerializeJson();
		// Inject metadata fields at top of JSON object
		size_t brace = inner.find('{');
		if (brace == std::string::npos) {
			return m_store.SaveAtomic(cache_path, &err_out);
		}
		std::ostringstream meta;
		meta << "{\n";
		meta << "  \"source_path\": " << tsip_winui_cfg::detail::JsonEscape(m_status.source_path) << ",\n";
		meta << "  \"source_mtime_utc_ms\": " << m_status.source_mtime_utc_ms << ",\n";
		meta << "  \"source_size\": " << m_status.source_size << ",\n";
		meta << "  \"source_sha256\": " << tsip_winui_cfg::detail::JsonEscape(m_status.source_sha256) << ",\n";
		meta << "  \"last_synced_utc_ms\": " << m_status.last_synced_utc_ms << ",";
		std::string fullJson = meta.str() + inner.substr(brace + 1);
		return tsip_win32::WindowsCredentialStore::WriteFileAtomic(cache_path, fullJson, &err_out);
	}

	static bool ParseCsvText(const std::string &raw_csv,
	                         std::vector<PhonebookContact> &out_contacts,
	                         std::string &err_out) {
		out_contacts.clear();
		if (raw_csv.size() > kMaxCompanyCsvBytes) {
			err_out = "Company CSV exceeds 4 MB limit.";
			return false;
		}

		std::vector<std::vector<std::string>> rows;
		if (!pb_detail::ParseRfc4180Csv(raw_csv, rows, err_out)) {
			return false;
		}
		if (rows.empty()) {
			err_out = "Company CSV is empty.";
			return false;
		}

		auto normHdr = [](const std::string &h) {
			std::string s = match_detail::ToLowerAscii(match_detail::TrimAscii(h));
			std::string out;
			for (char ch : s) {
				if (ch != '_' && ch != '-' && ch != ' ')
					out.push_back(ch);
			}
			return out;
		};

		const auto &hdr = rows[0];
		int idx_name = -1;
		int idx_company = -1;
		int idx_dept = -1;
		int idx_email = -1;
		int idx_numbers = -1;
		int idx_ext = -1;
		int idx_work = -1;
		int idx_mobile = -1;
		int idx_phone = -1;

		for (size_t c = 0; c < hdr.size(); ++c) {
			const std::string k = normHdr(hdr[c]);
			if (k == "displayname" || k == "name" || k == "fullname" || k == "contactname")
				idx_name = static_cast<int>(c);
			else if (k == "company" || k == "organization" || k == "org")
				idx_company = static_cast<int>(c);
			else if (k == "department" || k == "dept")
				idx_dept = static_cast<int>(c);
			else if (k == "email" || k == "emailaddress" || k == "mail")
				idx_email = static_cast<int>(c);
			else if (k == "numbers" || k == "phonenumbers")
				idx_numbers = static_cast<int>(c);
			else if (k == "extension" || k == "ext")
				idx_ext = static_cast<int>(c);
			else if (k == "work" || k == "workphone" || k == "office")
				idx_work = static_cast<int>(c);
			else if (k == "mobile" || k == "cell" || k == "mobilephone")
				idx_mobile = static_cast<int>(c);
			else if (k == "phone" || k == "phonenumber" || k == "number" || k == "telephone")
				idx_phone = static_cast<int>(c);
		}

		if (idx_name < 0) {
			err_out = "Company CSV is missing a 'Display Name' or 'Name' column.";
			return false;
		}
		if (idx_numbers < 0 && idx_ext < 0 && idx_work < 0 && idx_mobile < 0 && idx_phone < 0) {
			err_out = "Company CSV must include a 'Numbers', 'Extension', 'Work', 'Mobile', or 'Phone' column.";
			return false;
		}

		auto getCol = [](const std::vector<std::string> &r, int idx) -> std::string {
			if (idx < 0 || static_cast<size_t>(idx) >= r.size())
				return "";
			return match_detail::TrimAscii(r[static_cast<size_t>(idx)]);
		};

		auto addNum = [](std::vector<ContactPhoneNumber> &nums, const std::string &label, const std::string &raw) {
			const std::string num = match_detail::TrimAscii(raw);
			if (num.empty())
				return;
			for (const auto &existing : nums) {
				if (existing.number == num)
					return;
			}
			ContactPhoneNumber item;
			item.label = label.empty() ? "Work" : label;
			item.number = num;
			item.is_internal = (match_detail::ToLowerAscii(item.label) == "extension") ||
			                   IsInternalExtensionCandidate(num);
			nums.push_back(std::move(item));
		};

		size_t seq = 1;
		size_t non_empty_data_rows = 0;
		for (size_t r = 1; r < rows.size(); ++r) {
			const auto &row = rows[r];
			if (row.empty())
				continue;
			bool all_empty = true;
			for (const auto &cell : row) {
				if (!match_detail::TrimAscii(cell).empty()) {
					all_empty = false;
					break;
				}
			}
			if (all_empty)
				continue;
			++non_empty_data_rows;

			PhonebookContact c;
			c.id = "co-" + std::to_string(seq++);
			c.display_name = getCol(row, idx_name);
			c.company = getCol(row, idx_company);
			c.department = getCol(row, idx_dept);
			c.email = getCol(row, idx_email);

			if (idx_numbers >= 0) {
				const std::string packed = getCol(row, idx_numbers);
				std::stringstream ss(packed);
				std::string part;
				while (std::getline(ss, part, ';')) {
					part = match_detail::TrimAscii(part);
					if (part.empty())
						continue;
					size_t colon = part.find(':');
					if (colon != std::string::npos && colon > 0 && colon < 20) {
						std::string lbl = match_detail::TrimAscii(part.substr(0, colon));
						std::string val = match_detail::TrimAscii(part.substr(colon + 1));
						addNum(c.numbers, lbl, val);
					} else {
						addNum(c.numbers, "Work", part);
					}
				}
			}
			addNum(c.numbers, "Extension", getCol(row, idx_ext));
			addNum(c.numbers, "Work", getCol(row, idx_work));
			addNum(c.numbers, "Mobile", getCol(row, idx_mobile));
			addNum(c.numbers, "Work", getCol(row, idx_phone));

			if (c.display_name.empty() || c.numbers.empty())
				continue;

			out_contacts.push_back(std::move(c));
		}

		// Protect against partial/truncated CSV writes where rows exist but none validate
		if (non_empty_data_rows > 0 && out_contacts.empty()) {
			err_out = "Company CSV contained data rows but no valid contacts (possible partial write).";
			return false;
		}

		return true;
	}

	bool Refresh(const std::string &csv_path,
	             const std::filesystem::path &cache_path,
	             bool force_reparse = false) {
		const std::string trimmed = match_detail::TrimAscii(csv_path);
		const bool same_source = (m_status.source_path == trimmed);
		m_status.source_path = trimmed;
		m_status.configured = !trimmed.empty();
		m_status.skipped_unchanged = false;

		if (trimmed.empty()) {
			m_store.Clear();
			m_status.loaded_from_live = false;
			m_status.loaded_from_cache = false;
			m_status.sync_state = CompanyDirectorySyncState::NotConfigured;
			m_status.last_error.clear();
			m_status.count = 0;
			return true;
		}

		auto fallbackToCache = [&](CompanyDirectorySyncState st, const std::string &err) {
			m_status.loaded_from_live = false;
			m_status.last_error = err;
			m_status.sync_state = st;
			if (m_store.Contacts().empty() && !cache_path.empty()) {
				std::string cacheErr;
				LoadCache(cache_path, cacheErr);
				m_status.source_path = trimmed;
				m_status.configured = true;
				m_status.last_error = err;
				m_status.sync_state = st;
			}
			m_status.loaded_from_cache = !m_store.Contacts().empty();
			m_status.count = m_store.Contacts().size();
		};

		const std::filesystem::path srcPath(trimmed);
		std::error_code ec;
		if (!std::filesystem::exists(srcPath, ec) || ec) {
			fallbackToCache(CompanyDirectorySyncState::Offline,
			                "Company directory unavailable: could not reach '" + trimmed + "'.");
			return false;
		}

		const uintmax_t fsize = std::filesystem::file_size(srcPath, ec);
		if (ec) {
			fallbackToCache(CompanyDirectorySyncState::Offline,
			                "Company directory unavailable: could not stat '" + trimmed + "'.");
			return false;
		}
		if (fsize > kMaxCompanyCsvBytes) {
			fallbackToCache(CompanyDirectorySyncState::InvalidSource,
			                "Company CSV exceeds 4 MB safety limit.");
			return false;
		}

		const auto ftime = std::filesystem::last_write_time(srcPath, ec);
		const uint64_t mtime_ms = ec ? 0ULL : co_detail::FileTimeToUtcMs(ftime);

		if (!force_reparse && same_source && !m_store.Contacts().empty() &&
		    m_status.source_size == static_cast<uint64_t>(fsize) &&
		    mtime_ms != 0 && m_status.source_mtime_utc_ms == mtime_ms) {
			m_status.loaded_from_live = true;
			m_status.loaded_from_cache = false;
			m_status.skipped_unchanged = true;
			m_status.sync_state = CompanyDirectorySyncState::Current;
			m_status.last_error.clear();
			m_status.last_synced_utc_ms = pb_detail::NowUtcMs();
			m_status.last_updated_utc_ms = m_status.last_synced_utc_ms;
			return true;
		}

		std::ifstream ifs(srcPath, std::ios::binary);
		if (!ifs.is_open()) {
			fallbackToCache(CompanyDirectorySyncState::Offline,
			                "Company directory unavailable: could not open '" + trimmed + "'.");
			return false;
		}

		std::string raw(static_cast<size_t>(fsize), '\0');
		if (fsize > 0) {
			ifs.read(raw.data(), static_cast<std::streamsize>(fsize));
		}
		if (!ifs && !ifs.eof()) {
			fallbackToCache(CompanyDirectorySyncState::Offline,
			                "Error reading company CSV file.");
			return false;
		}

		const std::string sha256 = co_detail::ComputeSha256Hex(raw);
		if (!force_reparse && same_source && !m_store.Contacts().empty() &&
		    !m_status.source_sha256.empty() && m_status.source_sha256 == sha256) {
			m_status.source_mtime_utc_ms = mtime_ms;
			m_status.source_size = static_cast<uint64_t>(fsize);
			m_status.last_synced_utc_ms = pb_detail::NowUtcMs();
			m_status.last_updated_utc_ms = m_status.last_synced_utc_ms;
			m_status.loaded_from_live = true;
			m_status.loaded_from_cache = false;
			m_status.skipped_unchanged = true;
			m_status.sync_state = CompanyDirectorySyncState::Current;
			m_status.last_error.clear();
			if (!cache_path.empty()) {
				std::string saveErr;
				SaveCache(cache_path, saveErr);
			}
			return true;
		}

		std::vector<PhonebookContact> parsed;
		std::string parseErr;
		if (!ParseCsvText(raw, parsed, parseErr)) {
			fallbackToCache(CompanyDirectorySyncState::InvalidSource, parseErr);
			return false;
		}

		m_store.Clear();
		for (auto &c : parsed) {
			m_store.Add(std::move(c));
		}
		m_status.loaded_from_live = true;
		m_status.loaded_from_cache = false;
		m_status.skipped_unchanged = false;
		m_status.sync_state = CompanyDirectorySyncState::Current;
		m_status.last_error.clear();
		m_status.source_mtime_utc_ms = mtime_ms;
		m_status.source_size = static_cast<uint64_t>(fsize);
		m_status.source_sha256 = sha256;
		m_status.last_synced_utc_ms = pb_detail::NowUtcMs();
		m_status.last_updated_utc_ms = m_status.last_synced_utc_ms;
		m_status.count = m_store.Contacts().size();

		if (!cache_path.empty()) {
			std::string saveErr;
			SaveCache(cache_path, saveErr);
		}
		return true;
	}

	std::vector<const PhonebookContact *> Search(const std::string &query) const {
		return m_store.Search(query);
	}

private:
	PhonebookStore m_store;
	CompanyDirectoryStatus m_status;
};

} // namespace tsip_winui_dir
