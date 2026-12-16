#pragma once

#include "BlfSidecarModel.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace tsip_winui_cfg {

static constexpr int kConfigSchemaVersion = 4;
static constexpr size_t kMaxConfigImportBytes = 512 * 1024;

struct PortableAccountConfig {
	std::string server;
	int port{5060};
	std::string transport{"udp"};
	std::string proxy;
	std::string user;
	std::string auth_user;
	std::string display_name;
	std::string media_enc{"none"};
	std::string voicemail_dial{"*97"};
	bool mwi_enabled{true};
	std::string mwi_mailbox;
	bool mwi_notify_enabled{true};
};

struct PortableSoundPrefs {
	bool ringtone_enabled{true};
	int ringtone_volume{80};
	bool keypad_sounds_enabled{true};
	bool ringback_enabled{true};
	bool desktop_notifications_enabled{true};
	int call_volume{100};
};

struct PortableUiPrefs {
	int theme_mode{0};
	int blf_click_mode{0};
};

struct FullExportConfig {
	PortableAccountConfig account;
	PortableUiPrefs ui;
	PortableSoundPrefs sounds;
	BlfSidecarLayout sidecar;
};

struct ConfigImportResult {
	bool ok{false};
	std::string error;
	std::vector<std::string> warnings;
	std::string config_type;
	int schema_version{0};
	BlfSidecarLayout sidecar;
	int blf_click_mode{0};
	bool has_blf_click_mode{false};
	PortableAccountConfig account;
	PortableUiPrefs ui;
	PortableSoundPrefs sounds;
	size_t unique_subscription_count{0};
};

namespace detail {

inline std::string JsonEscape(const std::string &s) {
	std::string out;
	out.reserve(s.size() + 8);
	out.push_back('"');
	for (unsigned char ch : s) {
		switch (ch) {
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\b': out += "\\b"; break;
		case '\f': out += "\\f"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (ch < 0x20) {
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
				out += buf;
			} else {
				out.push_back(static_cast<char>(ch));
			}
			break;
		}
	}
	out.push_back('"');
	return out;
}

inline void AppendSidecarJson(std::ostringstream &oss, const BlfSidecarLayout &sidecar, const std::string &indent) {
	const std::string ind2 = indent + "  ";
	const std::string ind3 = ind2 + "  ";
	const std::string ind4 = ind3 + "  ";

	oss << "{\n";
	oss << ind2 << "\"schema_version\": " << kConfigSchemaVersion << ",\n";
	oss << ind2 << "\"row_count\": " << sidecar.row_count << ",\n";
	oss << ind2 << "\"density\": " << JsonEscape(DensityToString(sidecar.density)) << ",\n";
	oss << ind2 << "\"locked\": " << (sidecar.locked ? "true" : "false") << ",\n";
	oss << ind2 << "\"next_id_seq\": " << sidecar.next_id_seq << ",\n";
	oss << ind2 << "\"keys\": [";
	if (!sidecar.keys.empty()) {
		oss << "\n";
		for (size_t i = 0; i < sidecar.keys.size(); ++i) {
			const auto &k = sidecar.keys[i];
			oss << ind3 << "{\n";
			oss << ind4 << "\"id\": " << JsonEscape(k.id) << ",\n";
			oss << ind4 << "\"key_type\": " << JsonEscape(SidecarKeyTypeToString(k.key_type)) << ",\n";
			oss << ind4 << "\"ext\": " << JsonEscape(k.extension) << ",\n";
			oss << ind4 << "\"name\": " << JsonEscape(k.display_name) << ",\n";
			if (!k.description.empty()) {
				oss << ind4 << "\"description\": " << JsonEscape(k.description) << ",\n";
			}
			oss << ind4 << "\"row\": " << k.row << ",\n";
			oss << ind4 << "\"col\": " << k.col << ",\n";
			oss << ind4 << "\"click_action\": " << static_cast<int>(k.click_action) << "\n";
			oss << ind3 << "}";
			if (i + 1 < sidecar.keys.size())
				oss << ",";
			oss << "\n";
		}
		oss << ind2 << "]";
	} else {
		oss << "]";
	}
	oss << "\n" << indent << "}";
}

struct JsonValue {
	enum class Type { Null, Bool, Number, String, Array, Object };
	Type type{Type::Null};
	bool bool_val{false};
	double num_val{0.0};
	std::string str_val;
	std::vector<JsonValue> arr_val;
	std::map<std::string, JsonValue> obj_val;

	const JsonValue *Get(const std::string &key) const {
		if (type != Type::Object)
			return nullptr;
		auto it = obj_val.find(key);
		return (it != obj_val.end()) ? &it->second : nullptr;
	}

	bool GetInt(const std::string &key, int &out) const {
		const JsonValue *v = Get(key);
		if (!v || v->type != Type::Number)
			return false;
		double rounded = std::round(v->num_val);
		if (std::fabs(v->num_val - rounded) > 1e-6)
			return false;
		out = static_cast<int>(rounded);
		return true;
	}

	bool GetBool(const std::string &key, bool &out) const {
		const JsonValue *v = Get(key);
		if (!v || v->type != Type::Bool)
			return false;
		out = v->bool_val;
		return true;
	}

	bool GetString(const std::string &key, std::string &out) const {
		const JsonValue *v = Get(key);
		if (!v || v->type != Type::String)
			return false;
		out = v->str_val;
		return true;
	}
};

class JsonParser {
public:
	explicit JsonParser(const std::string &src) : m_src(src) {}

	bool Parse(JsonValue &out, std::string &err) {
		SkipWs();
		if (!ParseValue(out, err, 0))
			return false;
		SkipWs();
		if (m_pos != m_src.size()) {
			err = "Unexpected trailing characters in JSON.";
			return false;
		}
		return true;
	}

private:
	void SkipWs() {
		while (m_pos < m_src.size()) {
			unsigned char ch = static_cast<unsigned char>(m_src[m_pos]);
			if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
				++m_pos;
			else
				break;
		}
	}

	bool ParseValue(JsonValue &out, std::string &err, int depth) {
		if (depth > 32) {
			err = "JSON nesting depth exceeded.";
			return false;
		}
		SkipWs();
		if (m_pos >= m_src.size()) {
			err = "Unexpected end of JSON.";
			return false;
		}
		char ch = m_src[m_pos];
		if (ch == '{') return ParseObject(out, err, depth);
		if (ch == '[') return ParseArray(out, err, depth);
		if (ch == '"') {
			out = JsonValue{};
			out.type = JsonValue::Type::String;
			return ParseString(out.str_val, err);
		}
		if (ch == 't' && m_src.compare(m_pos, 4, "true") == 0) {
			m_pos += 4;
			out = JsonValue{};
			out.type = JsonValue::Type::Bool;
			out.bool_val = true;
			return true;
		}
		if (ch == 'f' && m_src.compare(m_pos, 5, "false") == 0) {
			m_pos += 5;
			out = JsonValue{};
			out.type = JsonValue::Type::Bool;
			out.bool_val = false;
			return true;
		}
		if (ch == 'n' && m_src.compare(m_pos, 4, "null") == 0) {
			m_pos += 4;
			out = JsonValue{};
			out.type = JsonValue::Type::Null;
			return true;
		}
		if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
			return ParseNumber(out, err);
		}
		err = "Unexpected token in JSON.";
		return false;
	}

	bool ParseObject(JsonValue &out, std::string &err, int depth) {
		++m_pos; // '{'
		out = JsonValue{};
		out.type = JsonValue::Type::Object;
		SkipWs();
		if (m_pos < m_src.size() && m_src[m_pos] == '}') {
			++m_pos;
			return true;
		}
		for (;;) {
			SkipWs();
			if (m_pos >= m_src.size() || m_src[m_pos] != '"') {
				err = "Expected string key in JSON object.";
				return false;
			}
			std::string key;
			if (!ParseString(key, err))
				return false;
			SkipWs();
			if (m_pos >= m_src.size() || m_src[m_pos] != ':') {
				err = "Expected ':' after JSON object key.";
				return false;
			}
			++m_pos;
			JsonValue val;
			if (!ParseValue(val, err, depth + 1))
				return false;
			out.obj_val[key] = std::move(val);
			SkipWs();
			if (m_pos >= m_src.size()) {
				err = "Unterminated JSON object.";
				return false;
			}
			if (m_src[m_pos] == '}') {
				++m_pos;
				return true;
			}
			if (m_src[m_pos] != ',') {
				err = "Expected ',' or '}' in JSON object.";
				return false;
			}
			++m_pos;
		}
	}

	bool ParseArray(JsonValue &out, std::string &err, int depth) {
		++m_pos; // '['
		out = JsonValue{};
		out.type = JsonValue::Type::Array;
		SkipWs();
		if (m_pos < m_src.size() && m_src[m_pos] == ']') {
			++m_pos;
			return true;
		}
		for (;;) {
			JsonValue elem;
			if (!ParseValue(elem, err, depth + 1))
				return false;
			out.arr_val.push_back(std::move(elem));
			SkipWs();
			if (m_pos >= m_src.size()) {
				err = "Unterminated JSON array.";
				return false;
			}
			if (m_src[m_pos] == ']') {
				++m_pos;
				return true;
			}
			if (m_src[m_pos] != ',') {
				err = "Expected ',' or ']' in JSON array.";
				return false;
			}
			++m_pos;
		}
	}

	bool ParseString(std::string &out, std::string &err) {
		++m_pos; // '"'
		out.clear();
		while (m_pos < m_src.size()) {
			unsigned char ch = static_cast<unsigned char>(m_src[m_pos++]);
			if (ch == '"')
				return true;
			if (ch < 0x20) {
				err = "Unescaped control character in JSON string.";
				return false;
			}
			if (ch == '\\') {
				if (m_pos >= m_src.size()) {
					err = "Unterminated escape in JSON string.";
					return false;
				}
				char esc = m_src[m_pos++];
				switch (esc) {
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u': {
					if (m_pos + 4 > m_src.size()) {
						err = "Invalid \\u escape in JSON string.";
						return false;
					}
					unsigned int cp = 0;
					for (int i = 0; i < 4; ++i) {
						char h = m_src[m_pos++];
						cp <<= 4;
						if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
						else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
						else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
						else {
							err = "Invalid hex digit in \\u escape.";
							return false;
						}
					}
					if (cp < 0x80) {
						out.push_back(static_cast<char>(cp));
					} else if (cp < 0x800) {
						out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
						out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
					} else {
						out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
						out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
						out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
					}
					break;
				}
				default:
					err = "Invalid escape sequence in JSON string.";
					return false;
				}
			} else {
				out.push_back(static_cast<char>(ch));
			}
		}
		err = "Unterminated JSON string.";
		return false;
	}

	bool ParseNumber(JsonValue &out, std::string &err) {
		size_t start = m_pos;
		if (m_src[m_pos] == '-')
			++m_pos;
		if (m_pos >= m_src.size() || !std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
			err = "Invalid JSON number.";
			return false;
		}
		while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos])))
			++m_pos;
		if (m_pos < m_src.size() && m_src[m_pos] == '.') {
			++m_pos;
			if (m_pos >= m_src.size() || !std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
				err = "Invalid fractional JSON number.";
				return false;
			}
			while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos])))
				++m_pos;
		}
		if (m_pos < m_src.size() && (m_src[m_pos] == 'e' || m_src[m_pos] == 'E')) {
			++m_pos;
			if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-'))
				++m_pos;
			if (m_pos >= m_src.size() || !std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
				err = "Invalid exponent in JSON number.";
				return false;
			}
			while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos])))
				++m_pos;
		}
		std::string numStr = m_src.substr(start, m_pos - start);
		char *endPtr = nullptr;
		double val = std::strtod(numStr.c_str(), &endPtr);
		if (!endPtr || *endPtr != '\0' || !std::isfinite(val)) {
			err = "Invalid numeric value in JSON.";
			return false;
		}
		out = JsonValue{};
		out.type = JsonValue::Type::Number;
		out.num_val = val;
		return true;
	}

	const std::string &m_src;
	size_t m_pos{0};
};

inline void ScanForbiddenKeys(const JsonValue &v, std::set<std::string> &found) {
	if (v.type == JsonValue::Type::Object) {
		for (const auto &kv : v.obj_val) {
			const std::string kl = ToLowerAscii(kv.first);
			if (kl == "password" || kl == "sip_password" || kl == "secret" ||
			    kl == "token" || kl == "auth_token" || kl == "private_key" ||
			    kl == "mic_id" || kl == "speaker_id" || kl == "ringtone_device_id") {
				found.insert(kv.first);
			}
			ScanForbiddenKeys(kv.second, found);
		}
	} else if (v.type == JsonValue::Type::Array) {
		for (const auto &el : v.arr_val) {
			ScanForbiddenKeys(el, found);
		}
	}
}

inline bool ParseStrictSidecarObject(const JsonValue &scVal,
                                     BlfSidecarLayout &out,
                                     std::string &err) {
	if (scVal.type != JsonValue::Type::Object) {
		err = "'blf_sidecar' must be a JSON object.";
		return false;
	}
	int rowCount = BlfSidecarLayout::kDefaultRows;
	if (scVal.Get("row_count")) {
		if (!scVal.GetInt("row_count", rowCount) ||
		    rowCount < BlfSidecarLayout::kMinRows || rowCount > BlfSidecarLayout::kMaxRows) {
			err = "'row_count' must be between 1 and 50.";
			return false;
		}
	}
	bool locked = true;
	if (scVal.Get("locked") && !scVal.GetBool("locked", locked)) {
		err = "'locked' must be a boolean.";
		return false;
	}
	int nextSeq = 1;
	if (scVal.Get("next_id_seq")) {
		if (!scVal.GetInt("next_id_seq", nextSeq) || nextSeq < 1) {
			err = "'next_id_seq' must be >= 1.";
			return false;
		}
	}

	const JsonValue *keysArr = scVal.Get("keys");
	if (!keysArr || keysArr->type != JsonValue::Type::Array) {
		err = "'blf_sidecar.keys' must be a JSON array.";
		return false;
	}

	out = BlfSidecarLayout{};
	out.schema_version = kConfigSchemaVersion;
	out.row_count = rowCount;
	out.locked = locked;
	out.next_id_seq = static_cast<uint64_t>(nextSeq);

	if (const JsonValue *densVal = scVal.Get("density")) {
		if (densVal->type == JsonValue::Type::String) {
			BlfDensity d = BlfDensity::Standard;
			if (!ParseDensityString(densVal->str_val, d)) {
				err = "'blf_sidecar.density' must be 'compact', 'standard', or 'large'.";
				return false;
			}
			out.density = d;
		} else if (densVal->type == JsonValue::Type::Number) {
			int di = 1;
			if (!scVal.GetInt("density", di) || di < 0 || di > 2) {
				err = "'blf_sidecar.density' must be 0..2.";
				return false;
			}
			out.density = static_cast<BlfDensity>(di);
		} else {
			err = "'blf_sidecar.density' must be a string or integer.";
			return false;
		}
	}

	std::set<std::string> seenIds;
	std::set<std::pair<int, int>> occupiedSlots;

	for (size_t i = 0; i < keysArr->arr_val.size(); ++i) {
		const JsonValue &kv = keysArr->arr_val[i];
		if (kv.type != JsonValue::Type::Object) {
			err = "Each BLF key entry must be a JSON object.";
			return false;
		}

		std::string id;
		if (kv.Get("id") && !kv.GetString("id", id)) {
			err = "BLF key 'id' must be a string.";
			return false;
		}
		id = TrimAscii(id);
		if (id.empty()) {
			id = "key_" + std::to_string(out.next_id_seq++);
		}
		if (!seenIds.insert(id).second) {
			err = "Duplicate BLF key ID: '" + id + "'.";
			return false;
		}

		SidecarKeyType keyType = SidecarKeyType::Blf;
		if (kv.Get("key_type")) {
			std::string ktStr;
			if (!kv.GetString("key_type", ktStr) || !ParseSidecarKeyType(ktStr, keyType)) {
				err = "Sidecar key '" + id + "' has invalid 'key_type'.";
				return false;
			}
		}

		std::string ext;
		if (!kv.GetString("ext", ext)) {
			err = "Sidecar key '" + id + "' is missing string 'ext'.";
			return false;
		}
		ext = TrimAscii(ext);
		if (keyType == SidecarKeyType::SpeedDial) {
			if (!IsValidSpeedDialTarget(ext)) {
				err = "Invalid Speed Dial target '" + ext + "' in key '" + id + "'.";
				return false;
			}
		} else if (!IsValidBlfExtension(ext)) {
			err = "Invalid BLF extension '" + ext + "' in key '" + id + "'.";
			return false;
		}

		std::string name;
		if (kv.Get("name") && !kv.GetString("name", name)) {
			err = "Sidecar key '" + id + "' has non-string 'name'.";
			return false;
		}
		name = TrimAscii(name);
		if (name.empty()) {
			name = (keyType == SidecarKeyType::SpeedDial) ? ext : ("Ext " + ext);
		}

		std::string desc;
		if (kv.Get("description") && !kv.GetString("description", desc)) {
			err = "Sidecar key '" + id + "' has non-string 'description'.";
			return false;
		}
		desc = TrimAscii(desc);

		int row = -1;
		if (!kv.GetInt("row", row) || row < 0 || row >= rowCount) {
			err = "BLF key '" + id + "' has out-of-range 'row' (" + std::to_string(row) + ").";
			return false;
		}

		int col = -1;
		if (kv.Get("col")) {
			if (!kv.GetInt("col", col) || (col != 0 && col != 1)) {
				err = "BLF key '" + id + "' has invalid 'col' (must be 0 or 1).";
				return false;
			}
		} else {
			std::string grp;
			if (kv.GetString("group", grp)) {
				col = (ToLowerAscii(TrimAscii(grp)) == "parking") ? 1 : 0;
			} else {
				err = "BLF key '" + id + "' is missing 'col'.";
				return false;
			}
		}

		if (!occupiedSlots.insert({row, col}).second) {
			err = "Conflicting BLF key position at row " + std::to_string(row) + ", col " + std::to_string(col) + ".";
			return false;
		}

		int actionInt = 0;
		if (kv.Get("click_action")) {
			if (!kv.GetInt("click_action", actionInt) || actionInt < 0 || actionInt > 3) {
				err = "BLF key '" + id + "' has invalid 'click_action'.";
				return false;
			}
		}

		BlfSidecarKey k;
		k.id = std::move(id);
		k.key_type = keyType;
		k.extension = std::move(ext);
		k.display_name = std::move(name);
		k.description = std::move(desc);
		k.row = row;
		k.col = col;
		k.group = ColToGroup(col);
		k.click_action = (keyType == SidecarKeyType::SpeedDial)
		                     ? BlfClickAction::DialOnly
		                     : static_cast<BlfClickAction>(actionInt);
		out.keys.push_back(std::move(k));
	}

	return true;
}

inline bool ParseRootEnvelope(const std::string &json_text,
                              const std::string &expected_type,
                              JsonValue &root,
                              ConfigImportResult &res) {
	if (json_text.empty()) {
		res.error = "Configuration file is empty.";
		return false;
	}
	if (json_text.size() > kMaxConfigImportBytes) {
		res.error = "Configuration file exceeds maximum allowed size (512 KB).";
		return false;
	}
	std::string parseErr;
	JsonParser parser(json_text);
	if (!parser.Parse(root, parseErr)) {
		res.error = "Malformed JSON: " + parseErr;
		return false;
	}
	if (root.type != JsonValue::Type::Object) {
		res.error = "Configuration root must be a JSON object.";
		return false;
	}

	int ver = 0;
	if (!root.GetInt("schema_version", ver) || ver < 1) {
		res.error = "Missing or invalid 'schema_version'.";
		return false;
	}
	if (ver > kConfigSchemaVersion) {
		res.error = "Unsupported future schema_version " + std::to_string(ver) +
		            " (max supported: " + std::to_string(kConfigSchemaVersion) + ").";
		return false;
	}
	res.schema_version = ver;

	std::string ctype;
	if (!root.GetString("config_type", ctype) || ctype.empty()) {
		res.error = "Missing 'config_type' field.";
		return false;
	}
	if (ctype != expected_type) {
		res.error = "Wrong configuration type '" + ctype + "' (expected '" + expected_type + "').";
		return false;
	}
	res.config_type = ctype;

	std::set<std::string> forbidden;
	ScanForbiddenKeys(root, forbidden);
	if (!forbidden.empty()) {
		std::string list;
		for (const auto &fk : forbidden) {
			if (!list.empty())
				list += ", ";
			list += fk;
		}
		res.warnings.push_back("Ignored untrusted credential/device field(s): " + list);
	}
	return true;
}

} // namespace detail

inline std::string ExportBlfLayoutJson(const BlfSidecarLayout &sidecar, int blf_click_mode) {
	std::ostringstream oss;
	oss << "{\n";
	oss << "  \"schema_version\": " << kConfigSchemaVersion << ",\n";
	oss << "  \"config_type\": \"blf_layout\",\n";
	oss << "  \"blf_click_mode\": " << (blf_click_mode == 1 ? 1 : 0) << ",\n";
	oss << "  \"blf_sidecar\": ";
	detail::AppendSidecarJson(oss, sidecar, "  ");
	oss << "\n}\n";
	return oss.str();
}

inline std::string ExportFullConfigJson(const FullExportConfig &cfg) {
	std::ostringstream oss;
	oss << "{\n";
	oss << "  \"schema_version\": " << kConfigSchemaVersion << ",\n";
	oss << "  \"config_type\": \"full_config\",\n";
	oss << "  \"account\": {\n";
	oss << "    \"server\": " << detail::JsonEscape(cfg.account.server) << ",\n";
	oss << "    \"port\": " << cfg.account.port << ",\n";
	const std::string trNorm = (cfg.account.transport == "tls")
	                               ? "tls"
	                               : ((cfg.account.transport == "tcp") ? "tcp" : "udp");
	const std::string meNorm = (cfg.account.media_enc == "srtp-mand")
	                               ? "srtp-mand"
	                               : ((cfg.account.media_enc == "srtp") ? "srtp" : "none");
	oss << "    \"transport\": " << detail::JsonEscape(trNorm) << ",\n";
	oss << "    \"media_enc\": " << detail::JsonEscape(meNorm) << ",\n";
	oss << "    \"proxy\": " << detail::JsonEscape(cfg.account.proxy) << ",\n";
	oss << "    \"user\": " << detail::JsonEscape(cfg.account.user) << ",\n";
	oss << "    \"auth_user\": " << detail::JsonEscape(cfg.account.auth_user) << ",\n";
	oss << "    \"display_name\": " << detail::JsonEscape(cfg.account.display_name) << ",\n";
	oss << "    \"voicemail_dial\": " << detail::JsonEscape(cfg.account.voicemail_dial.empty() ? "*97" : cfg.account.voicemail_dial) << ",\n";
	oss << "    \"mwi_enabled\": " << (cfg.account.mwi_enabled ? "true" : "false") << ",\n";
	oss << "    \"mwi_mailbox\": " << detail::JsonEscape(cfg.account.mwi_mailbox) << ",\n";
	oss << "    \"mwi_notify_enabled\": " << (cfg.account.mwi_notify_enabled ? "true" : "false") << "\n";
	oss << "  },\n";
	oss << "  \"ui\": {\n";
	oss << "    \"theme_mode\": " << cfg.ui.theme_mode << ",\n";
	oss << "    \"blf_click_mode\": " << (cfg.ui.blf_click_mode == 1 ? 1 : 0) << "\n";
	oss << "  },\n";
	oss << "  \"sounds\": {\n";
	oss << "    \"ringtone_enabled\": " << (cfg.sounds.ringtone_enabled ? "true" : "false") << ",\n";
	oss << "    \"ringtone_volume\": " << cfg.sounds.ringtone_volume << ",\n";
	oss << "    \"call_volume\": " << cfg.sounds.call_volume << ",\n";
	oss << "    \"keypad_sounds_enabled\": " << (cfg.sounds.keypad_sounds_enabled ? "true" : "false") << ",\n";
	oss << "    \"ringback_enabled\": " << (cfg.sounds.ringback_enabled ? "true" : "false") << ",\n";
	oss << "    \"desktop_notifications_enabled\": " << (cfg.sounds.desktop_notifications_enabled ? "true" : "false") << "\n";
	oss << "  },\n";
	oss << "  \"blf_sidecar\": ";
	detail::AppendSidecarJson(oss, cfg.sidecar, "  ");
	oss << "\n}\n";
	return oss.str();
}

inline ConfigImportResult ParseAndValidateBlfLayoutImport(const std::string &json_text) {
	ConfigImportResult res;
	detail::JsonValue root;
	if (!detail::ParseRootEnvelope(json_text, "blf_layout", root, res))
		return res;

	const detail::JsonValue *scVal = root.Get("blf_sidecar");
	if (!scVal) {
		res.error = "Missing 'blf_sidecar' section.";
		return res;
	}
	std::string scErr;
	if (!detail::ParseStrictSidecarObject(*scVal, res.sidecar, scErr)) {
		res.error = scErr;
		return res;
	}

	if (root.Get("blf_click_mode")) {
		int cm = 0;
		if (!root.GetInt("blf_click_mode", cm) || (cm != 0 && cm != 1)) {
			res.error = "'blf_click_mode' must be 0 or 1.";
			return res;
		}
		res.blf_click_mode = cm;
		res.has_blf_click_mode = true;
	}

	res.unique_subscription_count = BuildUniqueSubscriptions(res.sidecar).size();
	res.ok = true;
	return res;
}

inline ConfigImportResult ParseAndValidateFullConfigImport(const std::string &json_text) {
	ConfigImportResult res;
	detail::JsonValue root;
	if (!detail::ParseRootEnvelope(json_text, "full_config", root, res))
		return res;

	const detail::JsonValue *acctVal = root.Get("account");
	if (!acctVal || acctVal->type != detail::JsonValue::Type::Object) {
		res.error = "Missing or invalid 'account' section.";
		return res;
	}
	acctVal->GetString("server", res.account.server);
	res.account.server = TrimAscii(res.account.server);
	if (acctVal->Get("port")) {
		int p = 5060;
		if (!acctVal->GetInt("port", p) || p < 1 || p > 65535) {
			res.error = "Invalid 'account.port' (must be 1..65535).";
			return res;
		}
		res.account.port = p;
	}
	if (acctVal->Get("transport")) {
		std::string tr;
		if (!acctVal->GetString("transport", tr)) {
			res.error = "'account.transport' must be a string.";
			return res;
		}
		tr = ToLowerAscii(TrimAscii(tr));
		if (tr != "udp" && tr != "tcp" && tr != "tls") {
			res.error = "Unsupported 'account.transport' '" + tr + "' (expected 'udp', 'tcp', or 'tls').";
			return res;
		}
		res.account.transport = tr;
	}
	if (acctVal->Get("media_enc")) {
		std::string me;
		if (!acctVal->GetString("media_enc", me)) {
			res.error = "'account.media_enc' must be a string.";
			return res;
		}
		me = ToLowerAscii(TrimAscii(me));
		if (me != "none" && me != "srtp" && me != "srtp-mand") {
			res.error = "Unsupported 'account.media_enc' '" + me + "' (expected 'none', 'srtp', or 'srtp-mand').";
			return res;
		}
		res.account.media_enc = me;
	}
	if (acctVal->Get("password") || acctVal->Get("secret")) {
		res.warnings.push_back("Ignored credential field present in imported configuration; saved credentials are never imported.");
	}
	acctVal->GetString("proxy", res.account.proxy);
	res.account.proxy = TrimAscii(res.account.proxy);
	acctVal->GetString("user", res.account.user);
	res.account.user = TrimAscii(res.account.user);
	acctVal->GetString("auth_user", res.account.auth_user);
	res.account.auth_user = TrimAscii(res.account.auth_user);
	acctVal->GetString("display_name", res.account.display_name);
	res.account.display_name = TrimAscii(res.account.display_name);
	if (acctVal->Get("voicemail_dial") && acctVal->GetString("voicemail_dial", res.account.voicemail_dial)) {
		res.account.voicemail_dial = TrimAscii(res.account.voicemail_dial);
	}
	if (res.account.voicemail_dial.empty()) {
		res.account.voicemail_dial = "*97";
	}
	if (acctVal->Get("mwi_enabled") && !acctVal->GetBool("mwi_enabled", res.account.mwi_enabled)) {
		res.error = "'account.mwi_enabled' must be a boolean.";
		return res;
	}
	if (acctVal->Get("mwi_mailbox") && acctVal->GetString("mwi_mailbox", res.account.mwi_mailbox)) {
		res.account.mwi_mailbox = TrimAscii(res.account.mwi_mailbox);
	}
	if (acctVal->Get("mwi_notify_enabled") && !acctVal->GetBool("mwi_notify_enabled", res.account.mwi_notify_enabled)) {
		res.error = "'account.mwi_notify_enabled' must be a boolean.";
		return res;
	}

	if (const detail::JsonValue *uiVal = root.Get("ui")) {
		if (uiVal->type != detail::JsonValue::Type::Object) {
			res.error = "'ui' must be an object.";
			return res;
		}
		if (uiVal->Get("theme_mode")) {
			int tm = 0;
			if (!uiVal->GetInt("theme_mode", tm) || tm < 0 || tm > 2) {
				res.error = "'ui.theme_mode' must be 0, 1, or 2.";
				return res;
			}
			res.ui.theme_mode = tm;
		}
		if (uiVal->Get("blf_click_mode")) {
			int cm = 0;
			if (!uiVal->GetInt("blf_click_mode", cm) || (cm != 0 && cm != 1)) {
				res.error = "'ui.blf_click_mode' must be 0 or 1.";
				return res;
			}
			res.ui.blf_click_mode = cm;
			res.blf_click_mode = cm;
			res.has_blf_click_mode = true;
		}
	}

	if (const detail::JsonValue *sndVal = root.Get("sounds")) {
		if (sndVal->type != detail::JsonValue::Type::Object) {
			res.error = "'sounds' must be an object.";
			return res;
		}
		if (sndVal->Get("ringtone_enabled") && !sndVal->GetBool("ringtone_enabled", res.sounds.ringtone_enabled)) {
			res.error = "'sounds.ringtone_enabled' must be a boolean.";
			return res;
		}
		if (sndVal->Get("ringtone_volume")) {
			int vol = 80;
			if (!sndVal->GetInt("ringtone_volume", vol) || vol < 0 || vol > 100) {
				res.error = "'sounds.ringtone_volume' must be 0..100.";
				return res;
			}
			res.sounds.ringtone_volume = vol;
		}
		if (sndVal->Get("call_volume")) {
			int vol = 100;
			if (!sndVal->GetInt("call_volume", vol) || vol < 0 || vol > 100) {
				res.error = "'sounds.call_volume' must be 0..100.";
				return res;
			}
			res.sounds.call_volume = vol;
		}
		if (sndVal->Get("keypad_sounds_enabled") && !sndVal->GetBool("keypad_sounds_enabled", res.sounds.keypad_sounds_enabled)) {
			res.error = "'sounds.keypad_sounds_enabled' must be a boolean.";
			return res;
		}
		if (sndVal->Get("ringback_enabled") && !sndVal->GetBool("ringback_enabled", res.sounds.ringback_enabled)) {
			res.error = "'sounds.ringback_enabled' must be a boolean.";
			return res;
		}
		if (sndVal->Get("desktop_notifications_enabled") && !sndVal->GetBool("desktop_notifications_enabled", res.sounds.desktop_notifications_enabled)) {
			res.error = "'sounds.desktop_notifications_enabled' must be a boolean.";
			return res;
		}
	}

	const detail::JsonValue *scVal = root.Get("blf_sidecar");
	if (!scVal) {
		res.error = "Missing 'blf_sidecar' section.";
		return res;
	}
	std::string scErr;
	if (!detail::ParseStrictSidecarObject(*scVal, res.sidecar, scErr)) {
		res.error = scErr;
		return res;
	}

	res.unique_subscription_count = BuildUniqueSubscriptions(res.sidecar).size();
	res.ok = true;
	return res;
}

inline bool BackupSettingsFile(const std::filesystem::path &settings_path,
                               std::filesystem::path &out_backup_path,
                               std::string &out_error) {
	std::error_code ec;
	if (!std::filesystem::exists(settings_path, ec)) {
		out_backup_path.clear();
		return true;
	}
	out_backup_path = settings_path;
	out_backup_path += ".pre_import.bak";
	std::filesystem::copy_file(settings_path, out_backup_path, std::filesystem::copy_options::overwrite_existing, ec);
	if (ec) {
		out_error = "Failed to back up existing settings: " + ec.message();
		return false;
	}
	return true;
}

} // namespace tsip_winui_cfg
