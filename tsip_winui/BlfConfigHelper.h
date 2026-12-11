#pragma once

#include <cctype>
#include <set>
#include <string>
#include <vector>

namespace tsip_winui_cfg {

struct BlfDraftItem {
	std::string extension;
	std::string name;
};

struct BlfValidationResult {
	bool ok{true};
	std::string error;
	std::vector<BlfDraftItem> normalized;
};

inline std::string TrimAscii(const std::string &s) {
	const size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos)
		return "";
	const size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

inline std::string ToLowerAscii(std::string s) {
	for (char &ch : s) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}
	return s;
}

inline bool IsAllowedExtensionChar(unsigned char ch) {
	return std::isalnum(ch) != 0 || ch == '+' || ch == '-' || ch == '_' || ch == '.' || ch == '*';
}

inline bool IsAllowedHostChar(unsigned char ch) {
	return std::isalnum(ch) != 0 || ch == '-' || ch == '.' || ch == '[' || ch == ']';
}

/** Validates a BLF target extension or sip:user@host[:port] URI. */
inline bool IsValidBlfExtension(const std::string &ext) {
	if (ext.empty() || ext.size() > 63)
		return false;

	for (unsigned char ch : ext) {
		if (std::iscntrl(ch) || std::isspace(ch))
			return false;
		if (ch == '<' || ch == '>' || ch == '"' || ch == ';' || ch == ',' ||
		    ch == '?' || ch == '#' || ch == '/' || ch == '\\') {
			return false;
		}
	}

	const std::string lower = ToLowerAscii(ext);
	if (lower.rfind("sip:", 0) == 0) {
		const std::string rest = ext.substr(4);
		const size_t at = rest.find('@');
		if (at == std::string::npos || at == 0 || at + 1 >= rest.size())
			return false;
		const std::string user = rest.substr(0, at);
		const std::string hostport = rest.substr(at + 1);
		if (hostport.find('@') != std::string::npos)
			return false;
		for (unsigned char ch : user) {
			if (!IsAllowedExtensionChar(ch))
				return false;
		}
		std::string host = hostport;
		const size_t rbracket = hostport.rfind(']');
		const size_t colon = hostport.rfind(':');
		if (colon != std::string::npos && (rbracket == std::string::npos || colon > rbracket)) {
			host = hostport.substr(0, colon);
			const std::string port = hostport.substr(colon + 1);
			if (host.empty() || port.empty())
				return false;
			for (unsigned char ch : port) {
				if (!std::isdigit(ch))
					return false;
			}
		}
		if (host.empty())
			return false;
		for (unsigned char ch : host) {
			if (!IsAllowedHostChar(ch))
				return false;
		}
		return true;
	}

	for (unsigned char ch : ext) {
		if (!IsAllowedExtensionChar(ch))
			return false;
	}
	return true;
}

/** Validates, deduplicates, and normalizes draft BLF rows from Settings UI. */
inline BlfValidationResult ValidateAndNormalizeBlfList(const std::vector<BlfDraftItem> &drafts) {
	BlfValidationResult res;
	std::set<std::string> seen;

	for (const auto &raw : drafts) {
		const std::string ext = TrimAscii(raw.extension);
		std::string name = TrimAscii(raw.name);

		if (ext.empty() && name.empty())
			continue;

		if (ext.empty()) {
			res.ok = false;
			res.error = "BLF entry '" + name + "' is missing an extension.";
			res.normalized.clear();
			return res;
		}

		if (!IsValidBlfExtension(ext)) {
			res.ok = false;
			res.error = "Invalid BLF extension: '" + ext + "'.";
			res.normalized.clear();
			return res;
		}

		const std::string key = ToLowerAscii(ext);
		if (!seen.insert(key).second) {
			res.ok = false;
			res.error = "Duplicate BLF extension: '" + ext + "'.";
			res.normalized.clear();
			return res;
		}

		if (name.empty()) {
			name = "Ext " + ext;
		}
		res.normalized.push_back({ext, name});
	}

	return res;
}

} // namespace tsip_winui_cfg
