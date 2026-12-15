#pragma once

#include "ConfigExportImport.h"
#include "ContactMatching.h"
#include "WindowsCredentialStore.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace tsip_winui_dir {

enum class CsvDuplicatePolicy {
	Skip = 0,
	Update = 1,
	KeepBoth = 2
};

struct CsvImportPreview {
	bool ok{false};
	std::string error;
	std::vector<PhonebookContact> valid_contacts;
	size_t imported_count{0};
	size_t skipped_count{0};
	size_t invalid_count{0};
	size_t duplicate_count{0};
	std::vector<bool> is_duplicate;
};

struct CsvImportApplyResult {
	size_t added{0};
	size_t updated{0};
	size_t skipped{0};
};

namespace pb_detail {

inline uint64_t NowUtcMs() {
	return static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::system_clock::now().time_since_epoch())
	        .count());
}

inline std::string StripUtf8Bom(std::string s) {
	if (s.size() >= 3 &&
	    static_cast<unsigned char>(s[0]) == 0xEF &&
	    static_cast<unsigned char>(s[1]) == 0xBB &&
	    static_cast<unsigned char>(s[2]) == 0xBF) {
		s.erase(0, 3);
	}
	return s;
}

inline std::string CsvEscape(const std::string &field) {
	bool need_quotes = false;
	for (char ch : field) {
		if (ch == ',' || ch == '"' || ch == '\n' || ch == '\r') {
			need_quotes = true;
			break;
		}
	}
	if (!need_quotes)
		return field;
	std::string out;
	out.reserve(field.size() + 4);
	out.push_back('"');
	for (char ch : field) {
		if (ch == '"')
			out.push_back('"');
		out.push_back(ch);
	}
	out.push_back('"');
	return out;
}

inline bool ParseRfc4180Csv(const std::string &raw_text,
                            std::vector<std::vector<std::string>> &rows,
                            std::string &err_out) {
	rows.clear();
	std::string text = StripUtf8Bom(raw_text);
	if (text.empty()) {
		err_out = "CSV file is empty.";
		return false;
	}

	std::vector<std::string> row;
	std::string field;
	bool in_quotes = false;
	bool field_started_quoted = false;
	bool at_field_start = true;

	for (size_t i = 0; i < text.size(); ++i) {
		char ch = text[i];
		if (in_quotes) {
			if (ch == '"') {
				if (i + 1 < text.size() && text[i + 1] == '"') {
					field.push_back('"');
					++i;
				} else {
					in_quotes = false;
				}
			} else {
				field.push_back(ch);
			}
		} else {
			if (at_field_start && ch == '"') {
				in_quotes = true;
				field_started_quoted = true;
				at_field_start = false;
			} else if (ch == ',') {
				row.push_back(std::move(field));
				field.clear();
				at_field_start = true;
				field_started_quoted = false;
			} else if (ch == '\r' || ch == '\n') {
				if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
					++i;
				}
				row.push_back(std::move(field));
				field.clear();
				rows.push_back(std::move(row));
				row.clear();
				at_field_start = true;
				field_started_quoted = false;
			} else {
				(void)field_started_quoted;
				field.push_back(ch);
				at_field_start = false;
			}
		}
	}

	if (in_quotes) {
		err_out = "Malformed CSV: unterminated quoted field.";
		return false;
	}
	if (!at_field_start || !row.empty()) {
		row.push_back(std::move(field));
		rows.push_back(std::move(row));
	}
	return true;
}

inline bool ContainsContactMatch(const PhonebookContact &c, const std::string &q_lower) {
	if (q_lower.empty())
		return true;
	if (match_detail::ToLowerAscii(c.display_name).find(q_lower) != std::string::npos ||
	    match_detail::ToLowerAscii(c.company).find(q_lower) != std::string::npos ||
	    match_detail::ToLowerAscii(c.department).find(q_lower) != std::string::npos ||
	    match_detail::ToLowerAscii(c.email).find(q_lower) != std::string::npos) {
		return true;
	}
	const std::string q_norm = NormalizePhoneNumber(q_lower);
	for (const auto &n : c.numbers) {
		if (match_detail::ToLowerAscii(n.number).find(q_lower) != std::string::npos)
			return true;
		if (!q_norm.empty() && NormalizePhoneNumber(n.number).find(q_norm) != std::string::npos)
			return true;
	}
	return false;
}

} // namespace pb_detail

class PhonebookStore {
public:
	static constexpr int kSchemaVersion = 1;

	const std::vector<PhonebookContact> &Contacts() const { return m_contacts; }

	std::string NextId() {
		return "c-" + std::to_string(m_next_id++);
	}

	void Clear() {
		m_contacts.clear();
		m_next_id = 1;
	}

	const PhonebookContact *FindById(const std::string &id) const {
		for (const auto &c : m_contacts) {
			if (c.id == id)
				return &c;
		}
		return nullptr;
	}

	PhonebookContact *FindByIdMutable(const std::string &id) {
		for (auto &c : m_contacts) {
			if (c.id == id)
				return &c;
		}
		return nullptr;
	}

	std::string Add(PhonebookContact c) {
		if (c.id.empty())
			c.id = NextId();
		uint64_t now = pb_detail::NowUtcMs();
		if (c.created_utc_ms == 0)
			c.created_utc_ms = now;
		c.updated_utc_ms = now;
		std::string out_id = c.id;
		m_contacts.push_back(std::move(c));
		return out_id;
	}

	bool Update(const PhonebookContact &c) {
		PhonebookContact *existing = FindByIdMutable(c.id);
		if (!existing)
			return false;
		uint64_t created = existing->created_utc_ms;
		*existing = c;
		existing->created_utc_ms = created ? created : pb_detail::NowUtcMs();
		existing->updated_utc_ms = pb_detail::NowUtcMs();
		return true;
	}

	bool Delete(const std::string &id) {
		for (auto it = m_contacts.begin(); it != m_contacts.end(); ++it) {
			if (it->id == id) {
				m_contacts.erase(it);
				return true;
			}
		}
		return false;
	}

	std::vector<const PhonebookContact *> Search(const std::string &query) const {
		std::string q = match_detail::ToLowerAscii(match_detail::TrimAscii(query));
		std::vector<const PhonebookContact *> out;
		for (const auto &c : m_contacts) {
			if (pb_detail::ContainsContactMatch(c, q)) {
				out.push_back(&c);
			}
		}
		return out;
	}

	std::string SerializeJson() const {
		std::ostringstream oss;
		oss << "{\n";
		oss << "  \"schema_version\": " << kSchemaVersion << ",\n";
		oss << "  \"next_id\": " << m_next_id << ",\n";
		oss << "  \"contacts\": [\n";
		for (size_t i = 0; i < m_contacts.size(); ++i) {
			const auto &c = m_contacts[i];
			oss << "    {\n";
			oss << "      \"id\": " << tsip_winui_cfg::detail::JsonEscape(c.id) << ",\n";
			oss << "      \"display_name\": " << tsip_winui_cfg::detail::JsonEscape(c.display_name) << ",\n";
			oss << "      \"company\": " << tsip_winui_cfg::detail::JsonEscape(c.company) << ",\n";
			oss << "      \"department\": " << tsip_winui_cfg::detail::JsonEscape(c.department) << ",\n";
			oss << "      \"email\": " << tsip_winui_cfg::detail::JsonEscape(c.email) << ",\n";
			oss << "      \"created_utc_ms\": " << c.created_utc_ms << ",\n";
			oss << "      \"updated_utc_ms\": " << c.updated_utc_ms << ",\n";
			oss << "      \"numbers\": [";
			for (size_t j = 0; j < c.numbers.size(); ++j) {
				const auto &n = c.numbers[j];
				if (j > 0)
					oss << ",";
				oss << "\n        {\"label\": " << tsip_winui_cfg::detail::JsonEscape(n.label)
				    << ", \"number\": " << tsip_winui_cfg::detail::JsonEscape(n.number)
				    << ", \"is_internal\": " << (n.is_internal ? "true" : "false") << "}";
			}
			if (!c.numbers.empty())
				oss << "\n      ";
			oss << "]\n";
			oss << "    }" << (i + 1 < m_contacts.size() ? "," : "") << "\n";
		}
		oss << "  ]\n";
		oss << "}\n";
		return oss.str();
	}

	bool Load(const std::filesystem::path &path, std::string *warn_out = nullptr) {
		Clear();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return true;

		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) {
			if (warn_out)
				*warn_out = "Unable to open phonebook.json.";
			return false;
		}
		std::ostringstream oss;
		oss << ifs.rdbuf();
		ifs.close();
		std::string text = pb_detail::StripUtf8Bom(oss.str());

		tsip_winui_cfg::detail::JsonValue root;
		std::string err;
		tsip_winui_cfg::detail::JsonParser parser(text);
		if (!parser.Parse(root, err) || root.type != tsip_winui_cfg::detail::JsonValue::Type::Object) {
			std::filesystem::path corrupt = path;
			corrupt += L".corrupt." + std::to_wstring(pb_detail::NowUtcMs());
			std::filesystem::rename(path, corrupt, ec);
			if (warn_out)
				*warn_out = "Corrupt phonebook.json quarantined; recovered with empty directory.";
			return false;
		}

		int next_seq = 1;
		if (root.GetInt("next_id", next_seq) && next_seq > 1) {
			m_next_id = static_cast<uint64_t>(next_seq);
		}

		const auto *arr = root.Get("contacts");
		if (arr && arr->type == tsip_winui_cfg::detail::JsonValue::Type::Array) {
			for (const auto &item : arr->arr_val) {
				if (item.type != tsip_winui_cfg::detail::JsonValue::Type::Object)
					continue;
				PhonebookContact c;
				item.GetString("id", c.id);
				item.GetString("display_name", c.display_name);
				item.GetString("company", c.company);
				item.GetString("department", c.department);
				item.GetString("email", c.email);
				if (const auto *v = item.Get("created_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number && v->num_val > 0)
					c.created_utc_ms = static_cast<uint64_t>(v->num_val);
				if (const auto *v = item.Get("updated_utc_ms"); v && v->type == tsip_winui_cfg::detail::JsonValue::Type::Number && v->num_val > 0)
					c.updated_utc_ms = static_cast<uint64_t>(v->num_val);

				const auto *nums = item.Get("numbers");
				if (nums && nums->type == tsip_winui_cfg::detail::JsonValue::Type::Array) {
					for (const auto &nv : nums->arr_val) {
						if (nv.type != tsip_winui_cfg::detail::JsonValue::Type::Object)
							continue;
						ContactPhoneNumber n;
						nv.GetString("label", n.label);
						nv.GetString("number", n.number);
						nv.GetBool("is_internal", n.is_internal);
						n.number = match_detail::TrimAscii(n.number);
						if (!n.number.empty()) {
							if (n.label.empty())
								n.label = "Work";
							c.numbers.push_back(std::move(n));
						}
					}
				}
				if (c.id.empty())
					c.id = NextId();
				if (!c.display_name.empty() || !c.numbers.empty()) {
					m_contacts.push_back(std::move(c));
				}
			}
		}
		return true;
	}

	bool SaveAtomic(const std::filesystem::path &path, std::string *err_out = nullptr) const {
		return tsip_win32::WindowsCredentialStore::WriteFileAtomic(path, SerializeJson(), err_out);
	}

private:
	std::vector<PhonebookContact> m_contacts;
	uint64_t m_next_id{1};
};

// Round-trippable RFC 4180 CSV export (UTF-8, never includes credentials)
inline std::string ExportContactsCsv(const std::vector<PhonebookContact> &contacts) {
	std::ostringstream oss;
	oss << "Display Name,Company,Department,Email,Extension,Work,Mobile,Other,Additional Numbers\r\n";
	for (const auto &c : contacts) {
		std::string ext, work, mobile, other, extra;
		for (const auto &n : c.numbers) {
			const std::string lbl = match_detail::ToLowerAscii(match_detail::TrimAscii(n.label));
			if ((lbl == "extension" || lbl == "ext" || n.is_internal) && ext.empty()) {
				ext = n.number;
			} else if (lbl == "work" && work.empty()) {
				work = n.number;
			} else if (lbl == "mobile" && mobile.empty()) {
				mobile = n.number;
			} else if (lbl == "other" && other.empty()) {
				other = n.number;
			} else {
				if (!extra.empty())
					extra += "; ";
				extra += (n.label.empty() ? "Other" : n.label) + ":" + n.number;
			}
		}
		oss << pb_detail::CsvEscape(c.display_name) << ","
		    << pb_detail::CsvEscape(c.company) << ","
		    << pb_detail::CsvEscape(c.department) << ","
		    << pb_detail::CsvEscape(c.email) << ","
		    << pb_detail::CsvEscape(ext) << ","
		    << pb_detail::CsvEscape(work) << ","
		    << pb_detail::CsvEscape(mobile) << ","
		    << pb_detail::CsvEscape(other) << ","
		    << pb_detail::CsvEscape(extra) << "\r\n";
	}
	return oss.str();
}

inline CsvImportPreview PreviewContactsCsvImport(const std::string &csv_text,
                                                 const std::vector<PhonebookContact> &existing_contacts) {
	CsvImportPreview preview;
	std::vector<std::vector<std::string>> rows;
	if (!pb_detail::ParseRfc4180Csv(csv_text, rows, preview.error))
		return preview;
	if (rows.size() < 2) {
		preview.error = "CSV must include a header row and at least one contact row.";
		return preview;
	}

	int col_name = -1, col_company = -1, col_dept = -1, col_email = -1;
	int col_ext = -1, col_work = -1, col_mobile = -1, col_other = -1, col_extra = -1, col_phone = -1;

	const auto &hdr = rows[0];
	for (size_t i = 0; i < hdr.size(); ++i) {
		const std::string h = match_detail::ToLowerAscii(match_detail::TrimAscii(hdr[i]));
		if (h == "display name" || h == "name" || h == "full name")
			col_name = static_cast<int>(i);
		else if (h == "company" || h == "organization")
			col_company = static_cast<int>(i);
		else if (h == "department" || h == "dept")
			col_dept = static_cast<int>(i);
		else if (h == "email" || h == "e-mail")
			col_email = static_cast<int>(i);
		else if (h == "extension" || h == "ext")
			col_ext = static_cast<int>(i);
		else if (h == "work" || h == "work phone" || h == "office")
			col_work = static_cast<int>(i);
		else if (h == "mobile" || h == "cell" || h == "mobile phone")
			col_mobile = static_cast<int>(i);
		else if (h == "other" || h == "other phone")
			col_other = static_cast<int>(i);
		else if (h == "additional numbers")
			col_extra = static_cast<int>(i);
		else if (h == "phone" || h == "telephone" || h == "tel" || h == "number")
			col_phone = static_cast<int>(i);
	}

	if (col_name < 0 && col_ext < 0 && col_work < 0 && col_mobile < 0 && col_other < 0 && col_phone < 0) {
		preview.error = "CSV header does not contain recognizable contact columns (e.g. Display Name, Work, Mobile, Extension).";
		return preview;
	}

	auto getCol = [](const std::vector<std::string> &r, int idx) -> std::string {
		if (idx < 0 || static_cast<size_t>(idx) >= r.size())
			return "";
		return match_detail::TrimAscii(r[static_cast<size_t>(idx)]);
	};

	for (size_t r = 1; r < rows.size(); ++r) {
		const auto &row = rows[r];
		bool all_empty = true;
		for (const auto &cell : row) {
			if (!match_detail::TrimAscii(cell).empty()) {
				all_empty = false;
				break;
			}
		}
		if (all_empty) {
			++preview.skipped_count;
			continue;
		}

		PhonebookContact c;
		c.display_name = getCol(row, col_name);
		c.company = getCol(row, col_company);
		c.department = getCol(row, col_dept);
		c.email = getCol(row, col_email);

		auto addNum = [&c](const std::string &lbl, const std::string &val, bool internal) {
			std::string v = match_detail::TrimAscii(val);
			if (!v.empty()) {
				c.numbers.push_back({lbl, v, internal});
			}
		};
		addNum("Extension", getCol(row, col_ext), true);
		addNum("Work", getCol(row, col_work), false);
		addNum("Mobile", getCol(row, col_mobile), false);
		addNum("Other", getCol(row, col_other), false);
		if (col_phone >= 0) {
			std::string p = getCol(row, col_phone);
			addNum(IsInternalExtensionCandidate(p) ? "Extension" : "Work", p, IsInternalExtensionCandidate(p));
		}

		std::string extra = getCol(row, col_extra);
		if (!extra.empty()) {
			std::istringstream ess(extra);
			std::string token;
			while (std::getline(ess, token, ';')) {
				token = match_detail::TrimAscii(token);
				if (token.empty())
					continue;
				size_t colon = token.find(':');
				if (colon != std::string::npos) {
					std::string lbl = match_detail::TrimAscii(token.substr(0, colon));
					std::string num = match_detail::TrimAscii(token.substr(colon + 1));
					bool is_int = (match_detail::ToLowerAscii(lbl) == "extension" || IsInternalExtensionCandidate(num));
					addNum(lbl.empty() ? "Other" : lbl, num, is_int);
				} else {
					addNum("Other", token, IsInternalExtensionCandidate(token));
				}
			}
		}

		if (c.display_name.empty() && c.numbers.empty()) {
			++preview.invalid_count;
			continue;
		}
		if (c.display_name.empty() && !c.numbers.empty()) {
			c.display_name = c.numbers[0].number;
		}

		bool is_dup = false;
		const std::string name_l = match_detail::ToLowerAscii(c.display_name);
		for (const auto &ex : existing_contacts) {
			if (!name_l.empty() && match_detail::ToLowerAscii(ex.display_name) == name_l) {
				is_dup = true;
				break;
			}
		}
		if (!is_dup) {
			for (const auto &n : c.numbers) {
				auto m = MatchContactNumber(existing_contacts, n.number);
				if (m.kind == ContactMatchKind::ExactExtension || m.kind == ContactMatchKind::UniqueNormalized) {
					is_dup = true;
					break;
				}
			}
		}
		if (is_dup)
			++preview.duplicate_count;
		preview.is_duplicate.push_back(is_dup);
		preview.valid_contacts.push_back(std::move(c));
	}

	preview.imported_count = preview.valid_contacts.size();
	preview.ok = true;
	return preview;
}

inline CsvImportApplyResult ApplyContactsCsvImport(PhonebookStore &store,
                                                   const CsvImportPreview &preview,
                                                   CsvDuplicatePolicy policy) {
	CsvImportApplyResult res;
	if (!preview.ok)
		return res;

	for (size_t i = 0; i < preview.valid_contacts.size(); ++i) {
		const auto &c = preview.valid_contacts[i];
		const bool is_dup = (i < preview.is_duplicate.size()) ? preview.is_duplicate[i] : false;
		if (!is_dup || policy == CsvDuplicatePolicy::KeepBoth) {
			store.Add(c);
			++res.added;
			continue;
		}
		if (policy == CsvDuplicatePolicy::Skip) {
			++res.skipped;
			continue;
		}
		// Update existing matching contact
		std::string target_id;
		const std::string name_l = match_detail::ToLowerAscii(c.display_name);
		for (const auto &ex : store.Contacts()) {
			if (match_detail::ToLowerAscii(ex.display_name) == name_l) {
				target_id = ex.id;
				break;
			}
		}
		if (target_id.empty()) {
			for (const auto &n : c.numbers) {
				auto m = MatchContactNumber(store.Contacts(), n.number);
				if (!m.contact_id.empty()) {
					target_id = m.contact_id;
					break;
				}
			}
		}
		if (!target_id.empty()) {
			PhonebookContact updated = c;
			updated.id = target_id;
			store.Update(updated);
			++res.updated;
		} else {
			store.Add(c);
			++res.added;
		}
	}
	return res;
}

} // namespace tsip_winui_dir
