#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincred.h>

#include "WindowsCredentialStore.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

namespace tsip_win32 {

namespace {

std::string to_lower_ascii(std::string s) {
	for (char &ch : s) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}
	return s;
}

std::string trim_ascii(std::string s) {
	size_t b = 0;
	while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
		++b;
	size_t e = s.size();
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
		--e;
	return s.substr(b, e - b);
}

std::wstring utf8_to_wide(const std::string &s) {
	if (s.empty())
		return L"";
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return L"";
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

std::string format_win32_err(DWORD err) {
	LPWSTR buf = nullptr;
	DWORD n = FormatMessageW(
	    FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
	    nullptr,
	    err,
	    0,
	    reinterpret_cast<LPWSTR>(&buf),
	    0,
	    nullptr);
	std::string msg = "Win32 error " + std::to_string(err);
	if (n > 0 && buf) {
		int len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
		if (len > 0) {
			std::string utf8(static_cast<size_t>(len), '\0');
			WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), utf8.data(), len, nullptr, nullptr);
			msg += ": " + trim_ascii(utf8);
		}
		LocalFree(buf);
	}
	return msg;
}

bool extract_and_strip_json_string_key(std::string &json, const char *key, std::string &out_val) {
	const std::string pattern = std::string("\"") + key + "\"";
	size_t pos = json.find(pattern);
	if (pos == std::string::npos)
		return false;

	size_t colon = json.find(':', pos + pattern.size());
	if (colon == std::string::npos)
		return false;

	size_t val_start = colon + 1;
	while (val_start < json.size() && std::isspace(static_cast<unsigned char>(json[val_start])))
		++val_start;
	if (val_start >= json.size() || json[val_start] != '"')
		return false;

	std::string decoded;
	size_t i = val_start + 1;
	bool closed = false;
	while (i < json.size()) {
		char ch = json[i++];
		if (ch == '\\' && i < json.size()) {
			char esc = json[i++];
			switch (esc) {
			case '"': decoded.push_back('"'); break;
			case '\\': decoded.push_back('\\'); break;
			case '/': decoded.push_back('/'); break;
			case 'b': decoded.push_back('\b'); break;
			case 'f': decoded.push_back('\f'); break;
			case 'n': decoded.push_back('\n'); break;
			case 'r': decoded.push_back('\r'); break;
			case 't': decoded.push_back('\t'); break;
			default: decoded.push_back(esc); break;
			}
		} else if (ch == '"') {
			closed = true;
			break;
		} else {
			decoded.push_back(ch);
		}
	}
	if (!closed)
		return false;

	out_val = std::move(decoded);

	// Remove the key-value pair and trailing or leading comma cleanly.
	size_t erase_start = pos;
	size_t erase_end = i;
	while (erase_end < json.size() && std::isspace(static_cast<unsigned char>(json[erase_end])))
		++erase_end;
	if (erase_end < json.size() && json[erase_end] == ',') {
		++erase_end;
		while (erase_end < json.size() && (json[erase_end] == ' ' || json[erase_end] == '\t'))
			++erase_end;
		if (erase_end < json.size() && json[erase_end] == '\r')
			++erase_end;
		if (erase_end < json.size() && json[erase_end] == '\n')
			++erase_end;
	} else {
		while (erase_start > 0 && std::isspace(static_cast<unsigned char>(json[erase_start - 1])))
			--erase_start;
		if (erase_start > 0 && json[erase_start - 1] == ',')
			--erase_start;
	}
	json.erase(erase_start, erase_end - erase_start);
	return true;
}

bool contains_secret_key(const std::filesystem::path &p) {
	std::ifstream ifs(p, std::ios::binary);
	if (!ifs)
		return false;
	std::ostringstream oss;
	oss << ifs.rdbuf();
	std::string text = oss.str();
	return text.find("\"password\"") != std::string::npos ||
	       text.find("\"secret\"") != std::string::npos;
}

} // namespace

std::string WindowsCredentialStore::BuildTargetName(const std::string &server,
                                                    int port,
                                                    const std::string &user,
                                                    const std::string &prefix) {
	const std::string norm_server = to_lower_ascii(trim_ascii(server));
	const std::string norm_user = to_lower_ascii(trim_ascii(user));
	const int norm_port = (port > 0 && port <= 65535) ? port : 5060;
	const std::string pfx = prefix.empty() ? "tSIP" : prefix;
	return pfx + ":sip:" + norm_server + ":" + std::to_string(norm_port) + ":" + norm_user;
}

void WindowsCredentialStore::SecureClear(std::string &secret) {
	if (!secret.empty()) {
		SecureZeroMemory(&secret[0], secret.size());
		secret.clear();
	}
}

bool WindowsCredentialStore::SavePassword(const std::string &target,
                                          const std::string &password,
                                          std::string *err_out) {
	if (target.empty()) {
		if (err_out)
			*err_out = "Credential target name is empty.";
		return false;
	}
	std::wstring wtarget = utf8_to_wide(target);
	if (wtarget.empty()) {
		if (err_out)
			*err_out = "Invalid UTF-8 credential target name.";
		return false;
	}

	// Store UTF-8 bytes directly in CredentialBlob (up to CRED_MAX_CREDENTIAL_BLOB_SIZE = 512 bytes).
	if (password.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
		if (err_out)
			*err_out = "Password exceeds Windows Credential Manager blob limit.";
		return false;
	}

	CREDENTIALW cred{};
	cred.Type = CRED_TYPE_GENERIC;
	cred.TargetName = const_cast<LPWSTR>(wtarget.c_str());
	cred.CredentialBlobSize = static_cast<DWORD>(password.size());
	cred.CredentialBlob = password.empty()
	                          ? nullptr
	                          : reinterpret_cast<LPBYTE>(const_cast<char *>(password.data()));
	cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
	cred.UserName = const_cast<LPWSTR>(L"tSIP");

	if (!CredWriteW(&cred, 0)) {
		DWORD err = GetLastError();
		if (err_out)
			*err_out = format_win32_err(err);
		return false;
	}
	return true;
}

bool WindowsCredentialStore::LoadPassword(const std::string &target,
                                          std::string &password_out,
                                          bool *not_found_out) {
	SecureClear(password_out);
	if (not_found_out)
		*not_found_out = false;
	if (target.empty())
		return false;

	std::wstring wtarget = utf8_to_wide(target);
	if (wtarget.empty())
		return false;

	PCREDENTIALW pcred = nullptr;
	if (!CredReadW(wtarget.c_str(), CRED_TYPE_GENERIC, 0, &pcred)) {
		if (not_found_out && GetLastError() == ERROR_NOT_FOUND) {
			*not_found_out = true;
		}
		return false;
	}

	if (pcred && pcred->CredentialBlob && pcred->CredentialBlobSize > 0) {
		password_out.assign(reinterpret_cast<const char *>(pcred->CredentialBlob), pcred->CredentialBlobSize);
	}
	if (pcred) {
		if (pcred->CredentialBlob && pcred->CredentialBlobSize > 0) {
			SecureZeroMemory(pcred->CredentialBlob, pcred->CredentialBlobSize);
		}
		CredFree(pcred);
	}
	return true;
}

bool WindowsCredentialStore::DeletePassword(const std::string &target, std::string *err_out) {
	if (target.empty())
		return false;
	std::wstring wtarget = utf8_to_wide(target);
	if (wtarget.empty())
		return false;

	if (!CredDeleteW(wtarget.c_str(), CRED_TYPE_GENERIC, 0)) {
		DWORD err = GetLastError();
		if (err == ERROR_NOT_FOUND)
			return true;
		if (err_out)
			*err_out = format_win32_err(err);
		return false;
	}
	return true;
}

bool WindowsCredentialStore::HasPassword(const std::string &target) {
	std::string tmp;
	bool ok = LoadPassword(target, tmp, nullptr);
	SecureClear(tmp);
	return ok;
}

bool WindowsCredentialStore::WriteFileAtomic(const std::filesystem::path &path,
                                             const std::string &content,
                                             std::string *err_out) {
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);

	std::filesystem::path tmp = path;
	tmp += L".tmp";

	{
		std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
		if (!ofs) {
			if (err_out)
				*err_out = "Failed to open temp file for atomic write.";
			return false;
		}
		ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
		ofs.flush();
		if (!ofs.good()) {
			if (err_out)
				*err_out = "Failed writing temp settings file.";
			return false;
		}
	}

	if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		DWORD err = GetLastError();
		std::filesystem::remove(tmp, ec);
		if (err_out)
			*err_out = format_win32_err(err);
		return false;
	}
	return true;
}

bool WindowsCredentialStore::MigrateLegacySettingsSecret(const std::filesystem::path &settings_path,
                                                         const std::string &server,
                                                         int port,
                                                         const std::string &user,
                                                         std::string &migrated_password_out,
                                                         std::vector<std::string> &warnings_out,
                                                         const std::string &target_prefix) {
	SecureClear(migrated_password_out);
	warnings_out.clear();

	std::error_code ec;
	const std::filesystem::path dir = settings_path.parent_path();
	if (!dir.empty() && std::filesystem::exists(dir, ec)) {
		for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
			if (!entry.is_regular_file())
				continue;
			const std::string fname = entry.path().filename().string();
			if (fname.find(".bak") != std::string::npos && contains_secret_key(entry.path())) {
				warnings_out.push_back(
				    "Legacy backup file '" + fname + "' may still contain a plaintext SIP password; delete it manually after confirming login.");
			}
		}
	}

	if (!std::filesystem::exists(settings_path, ec))
		return false;

	std::ifstream ifs(settings_path, std::ios::binary);
	if (!ifs)
		return false;
	std::ostringstream oss;
	oss << ifs.rdbuf();
	ifs.close();
	std::string raw = oss.str();

	std::string legacy_secret;
	bool found = extract_and_strip_json_string_key(raw, "password", legacy_secret);
	if (!found) {
		found = extract_and_strip_json_string_key(raw, "secret", legacy_secret);
	}
	if (!found || legacy_secret.empty()) {
		SecureClear(legacy_secret);
		return false;
	}

	if (server.empty() || user.empty()) {
		warnings_out.push_back("Found legacy plaintext SIP password in settings.json, but server/user is incomplete; keeping until account is configured.");
		SecureClear(legacy_secret);
		return false;
	}

	const std::string target = BuildTargetName(server, port, user, target_prefix);
	std::string saveErr;
	if (!SavePassword(target, legacy_secret, &saveErr)) {
		warnings_out.push_back("Failed migrating plaintext SIP password to Windows Credential Manager: " + saveErr);
		SecureClear(legacy_secret);
		return false;
	}

	std::string verify;
	if (!LoadPassword(target, verify, nullptr) || verify != legacy_secret) {
		SecureClear(verify);
		SecureClear(legacy_secret);
		warnings_out.push_back("Credential Manager readback verification failed; plaintext settings.json was left untouched.");
		return false;
	}
	SecureClear(verify);

	// Do NOT create a plaintext .bak containing credentials. Rewrite atomically.
	std::string writeErr;
	if (!WriteFileAtomic(settings_path, raw, &writeErr)) {
		warnings_out.push_back("Saved password to Credential Manager, but failed atomic settings.json rewrite: " + writeErr);
		SecureClear(legacy_secret);
		return false;
	}

	migrated_password_out = std::move(legacy_secret);
	return true;
}

} // namespace tsip_win32
