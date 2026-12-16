#pragma once

#include <cctype>
#include <string>
#include <vector>

namespace tsip_winui_dir {

struct ContactPhoneNumber {
	std::string label{"Work"}; // "Extension", "Work", "Mobile", "Other"
	std::string number;       // Original dialable number, extension, or SIP URI
	bool is_internal{false};
};

struct PhonebookContact {
	std::string id;
	std::string display_name;
	std::string company;
	std::string department;
	std::string email;
	std::vector<ContactPhoneNumber> numbers;
	uint64_t created_utc_ms{0};
	uint64_t updated_utc_ms{0};
};

enum class ContactMatchKind {
	None = 0,
	ExactExtension,
	UniqueNormalized,
	Ambiguous
};

struct ContactMatchResult {
	ContactMatchKind kind{ContactMatchKind::None};
	std::string contact_id;
	std::string display_name;
	std::string matched_label;
	std::string matched_number;
};

namespace match_detail {

inline std::string ToLowerAscii(std::string s) {
	for (char &ch : s) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}
	return s;
}

inline std::string TrimAscii(std::string s) {
	size_t b = 0;
	while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
		++b;
	size_t e = s.size();
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
		--e;
	return s.substr(b, e - b);
}

inline bool IsAllDigits(const std::string &s) {
	if (s.empty())
		return false;
	for (unsigned char ch : s) {
		if (!std::isdigit(ch))
			return false;
	}
	return true;
}

} // namespace match_detail

inline void ExtractSipUserAndDomain(const std::string &raw, std::string &out_user, std::string &out_domain) {
	out_user.clear();
	out_domain.clear();
	std::string s = match_detail::TrimAscii(raw);
	if (s.empty())
		return;

	const size_t lt = s.find('<');
	const size_t gt = s.find('>');
	if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
		s = s.substr(lt + 1, gt - lt - 1);
	}
	if (s.size() >= 4 && match_detail::ToLowerAscii(s.substr(0, 4)) == "sip:") {
		s = s.substr(4);
	} else if (s.size() >= 5 && match_detail::ToLowerAscii(s.substr(0, 5)) == "sips:") {
		s = s.substr(5);
	}
	const size_t semi = s.find(';');
	if (semi != std::string::npos) {
		s = s.substr(0, semi);
	}
	const size_t at = s.find('@');
	if (at != std::string::npos) {
		out_user = match_detail::TrimAscii(s.substr(0, at));
		std::string host = match_detail::TrimAscii(s.substr(at + 1));
		const size_t colon = host.rfind(':');
		if (colon != std::string::npos && host.find(']') == std::string::npos) {
			host = host.substr(0, colon);
		}
		out_domain = match_detail::ToLowerAscii(host);
	} else {
		out_user = match_detail::TrimAscii(s);
	}
}

inline std::string ExtractDialableTarget(const std::string &raw) {
	std::string user, domain;
	ExtractSipUserAndDomain(raw, user, domain);
	return user.empty() ? match_detail::TrimAscii(raw) : user;
}

// Normalizes an ordinary telephone number for matching/searching while preserving
// leading '+' and never stripping PBX prefixes or assuming NANP-only formatting.
inline std::string NormalizePhoneNumber(const std::string &raw) {
	std::string user, domain;
	ExtractSipUserAndDomain(raw, user, domain);
	const std::string &src = user.empty() ? raw : user;

	std::string out;
	out.reserve(src.size());
	for (size_t i = 0; i < src.size(); ++i) {
		const unsigned char ch = static_cast<unsigned char>(src[i]);
		if (ch == '+' && out.empty()) {
			out.push_back('+');
		} else if (std::isdigit(ch)) {
			out.push_back(static_cast<char>(ch));
		}
	}
	return out;
}

inline bool IsInternalExtensionCandidate(const std::string &raw) {
	std::string s = match_detail::TrimAscii(raw);
	if (s.empty() || s.find('@') != std::string::npos)
		return false;
	return s.size() >= 2 && s.size() <= 6 && match_detail::IsAllDigits(s);
}

inline ContactMatchResult MatchContactNumber(const std::vector<PhonebookContact> &contacts,
                                             const std::string &raw_uri_or_number) {
	ContactMatchResult res;
	std::string q_user, q_domain;
	ExtractSipUserAndDomain(raw_uri_or_number, q_user, q_domain);
	const std::string q_norm = NormalizePhoneNumber(raw_uri_or_number);
	const std::string q_raw_lower = match_detail::ToLowerAscii(match_detail::TrimAscii(raw_uri_or_number));
	if (q_user.empty() && q_norm.empty())
		return res;

	struct Candidate {
		const PhonebookContact *contact;
		const ContactPhoneNumber *num;
		bool exact_ext;
	};
	std::vector<Candidate> matches;

	for (const auto &c : contacts) {
		for (const auto &n : c.numbers) {
			const std::string n_trim = match_detail::TrimAscii(n.number);
			if (n_trim.empty())
				continue;

			std::string n_user, n_domain;
			ExtractSipUserAndDomain(n_trim, n_user, n_domain);

			// 1. Full SIP URI with domain: preserve user@domain distinction
			if (!n_domain.empty() && !q_domain.empty()) {
				if (match_detail::ToLowerAscii(n_user) == match_detail::ToLowerAscii(q_user) &&
				    n_domain == q_domain) {
					matches.push_back({&c, &n, true});
				}
				continue;
			}
			if (!n_domain.empty() && q_domain.empty()) {
				continue;
			}

			// 2. Internal extension exact match
			if (n.is_internal || IsInternalExtensionCandidate(n_trim)) {
				if (!q_user.empty() && match_detail::ToLowerAscii(n_trim) == match_detail::ToLowerAscii(q_user)) {
					matches.push_back({&c, &n, true});
					continue;
				}
			}

			// 3. Exact raw string match
			if (match_detail::ToLowerAscii(n_trim) == q_raw_lower) {
				matches.push_back({&c, &n, false});
				continue;
			}

			// 4. Normalized phone number match (require >= 7 digits so short codes never collide)
			const std::string n_norm = NormalizePhoneNumber(n_trim);
			std::string q_digits = (!q_norm.empty() && q_norm[0] == '+') ? q_norm.substr(1) : q_norm;
			std::string n_digits = (!n_norm.empty() && n_norm[0] == '+') ? n_norm.substr(1) : n_norm;
			if (q_digits.size() >= 7 && n_digits.size() >= 7) {
				if (q_norm == n_norm) {
					matches.push_back({&c, &n, false});
				} else if ((q_norm.empty() || q_norm[0] != '+') || (n_norm.empty() || n_norm[0] != '+')) {
					// If one side lacks country code '+', allow exact 10-digit suffix match when one is 11-digit '1'+10
					if (q_digits.size() == 11 && q_digits[0] == '1' && q_digits.substr(1) == n_digits) {
						matches.push_back({&c, &n, false});
					} else if (n_digits.size() == 11 && n_digits[0] == '1' && n_digits.substr(1) == q_digits) {
						matches.push_back({&c, &n, false});
					}
				}
			}
		}
	}

	if (matches.empty())
		return res;

	// Deduplicate by contact_id (same contact having duplicate/similar formatting is NOT ambiguous)
	std::string first_id = matches[0].contact->id;
	bool multiple_contacts = false;
	for (size_t i = 1; i < matches.size(); ++i) {
		if (matches[i].contact->id != first_id) {
			multiple_contacts = true;
			break;
		}
	}
	if (multiple_contacts) {
		res.kind = ContactMatchKind::Ambiguous;
		return res;
	}

	res.kind = matches[0].exact_ext ? ContactMatchKind::ExactExtension : ContactMatchKind::UniqueNormalized;
	res.contact_id = matches[0].contact->id;
	res.display_name = matches[0].contact->display_name;
	res.matched_label = matches[0].num->label;
	res.matched_number = matches[0].num->number;
	return res;
}

inline ContactMatchResult FindBestContactMatchCombined(const std::string &peer_uri_or_number,
                                                       const std::vector<PhonebookContact> &personal,
                                                       const std::vector<PhonebookContact> &company) {
	ContactMatchResult res = MatchContactNumber(personal, peer_uri_or_number);
	if (res.kind != ContactMatchKind::None && res.kind != ContactMatchKind::Ambiguous)
		return res;
	ContactMatchResult comp = MatchContactNumber(company, peer_uri_or_number);
	if (comp.kind != ContactMatchKind::None)
		return comp;
	return res;
}

} // namespace tsip_winui_dir
