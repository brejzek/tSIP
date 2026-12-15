#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tsip_win32 {

class WindowsCredentialStore {
public:
	static std::string BuildTargetName(const std::string &server,
	                                   int port,
	                                   const std::string &user,
	                                   const std::string &prefix = "tSIP");

	static void SecureClear(std::string &secret);

	static bool SavePassword(const std::string &target, const std::string &password, std::string *err_out = nullptr);
	static bool LoadPassword(const std::string &target, std::string &password_out, bool *not_found_out = nullptr);
	static bool DeletePassword(const std::string &target, std::string *err_out = nullptr);
	static bool HasPassword(const std::string &target);

	// Atomic file write via temp file + MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH).
	static bool WriteFileAtomic(const std::filesystem::path &path, const std::string &content, std::string *err_out = nullptr);

	// Migrates plaintext "password"/"secret" from settings.json into Windows Credential Manager,
	// verifies round-trip readback before removing plaintext, atomically rewrites settings.json,
	// and reports any legacy *.bak files that still contain plaintext secrets.
	static bool MigrateLegacySettingsSecret(const std::filesystem::path &settings_path,
	                                        const std::string &server,
	                                        int port,
	                                        const std::string &user,
	                                        std::string &migrated_password_out,
	                                        std::vector<std::string> &warnings_out,
	                                        const std::string &target_prefix = "tSIP");
};

} // namespace tsip_win32
