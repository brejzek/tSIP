#pragma once

#include <cctype>
#include <cstring>
#include <string>

namespace tsip_winui_sec {

inline size_t find_ci(const std::string &haystack, const char *needle, size_t start) {
	const size_t nlen = std::strlen(needle);
	if (nlen == 0 || start + nlen > haystack.size())
		return std::string::npos;
	for (size_t i = start; i + nlen <= haystack.size(); ++i) {
		bool match = true;
		for (size_t j = 0; j < nlen; ++j) {
			if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
			    std::tolower(static_cast<unsigned char>(needle[j]))) {
				match = false;
				break;
			}
		}
		if (match)
			return i;
	}
	return std::string::npos;
}

inline std::string RedactSensitiveLogText(std::string s) {
	if (s.empty())
		return s;

	static const char *const headers[] = {
		"Authorization:",
		"Proxy-Authorization:"
	};
	for (const char *hdr : headers) {
		const size_t hlen = std::strlen(hdr);
		size_t pos = 0;
		while ((pos = find_ci(s, hdr, pos)) != std::string::npos) {
			size_t line_end = s.find('\n', pos);
			if (line_end == std::string::npos) {
				s.replace(pos + hlen, s.size() - (pos + hlen), " [REDACTED]");
				break;
			}
			s.replace(pos + hlen, line_end - (pos + hlen), " [REDACTED]");
			pos = line_end + 1;
		}
	}

	static const char *const kvs[] = {
		"password=",
		"secret=",
		"pass=",
		"token="
	};
	for (const char *kv : kvs) {
		const size_t kvlen = std::strlen(kv);
		size_t pos = 0;
		while ((pos = find_ci(s, kv, pos)) != std::string::npos) {
			size_t val_start = pos + kvlen;
			size_t val_end = s.find_first_of(" \t\r\n;&>\"", val_start);
			if (val_end == std::string::npos)
				val_end = s.size();
			s.replace(val_start, val_end - val_start, "[REDACTED]");
			pos = val_start + 10;
		}
	}

	// Redact SDES-SRTP inline key material in SDP a=crypto: lines.
	size_t cpos = 0;
	while ((cpos = find_ci(s, "a=crypto:", cpos)) != std::string::npos) {
		size_t line_end = s.find('\n', cpos);
		if (line_end == std::string::npos)
			line_end = s.size();
		size_t inl = find_ci(s, "inline:", cpos);
		if (inl != std::string::npos && inl < line_end) {
			size_t kstart = inl + 7;
			size_t kend = s.find_first_of(" \t\r\n;|", kstart);
			if (kend == std::string::npos || kend > line_end)
				kend = line_end;
			s.replace(kstart, kend - kstart, "[REDACTED]");
			cpos = kstart + 10;
		} else {
			cpos = line_end + 1;
		}
	}

	return s;
}

} // namespace tsip_winui_sec
