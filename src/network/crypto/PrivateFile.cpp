#include "PrivateFile.h"

#include <cstdio>
#include <utility>

#include "../NetErrors.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// After windows.h, which it requires.
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace bird {
namespace {

constexpr intptr_t kClosed = -1;

#if defined(_WIN32)
/** Text form of the account that runs this program. */
std::string currentUser() {
	HANDLE token = nullptr;
	alignas(TOKEN_USER) uint8_t buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	DWORD size = 0;
	bool known = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != 0;
	if (known) {
		known = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) != 0;
		CloseHandle(token);
	}
	LPSTR text = nullptr;
	if (!known || !ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) {
		throw NetCryptoError("PrivateFile: cannot determine the current user");
	}
	const std::string user(text);
	LocalFree(text);
	return user;
}

/**
 * Access rules in Windows' notation. They inherit nothing from the folder. OW
 * is the owner, BA the administrators, SY the system. A program run as
 * administrator creates files owned by all administrators, hence CurrentUser
 * names the account itself.
 */
std::string accessRules(PrivateAccess access) {
	if (access == PrivateAccess::OwnerAndAdministrators) {
		return "D:P(A;;FA;;;OW)(A;;FA;;;BA)(A;;FA;;;SY)";
	}
	const std::string user = currentUser();
	return "O:" + user + "D:P(A;;FA;;;" + user + ")";
}
#endif

}  // namespace

PrivateFile::PrivateFile(std::string path, intptr_t handle)
	: m_path(std::move(path)), m_handle(handle) {}

PrivateFile::PrivateFile(PrivateFile&& other) noexcept
	: m_path(std::move(other.m_path)), m_handle(std::exchange(other.m_handle, kClosed)) {}

PrivateFile::~PrivateFile() {
	close();
}

void PrivateFile::discard() {
	close();
	std::remove(m_path.c_str());
}

#if defined(_WIN32)

std::optional<PrivateFile> PrivateFile::create(const std::string& path, PrivateAccess access) {
	PSECURITY_DESCRIPTOR descriptor = nullptr;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
				accessRules(access).c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
		throw NetCryptoError("PrivateFile: cannot protect " + path);
	}
	SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
	const HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL, nullptr);
	const DWORD error = GetLastError();
	LocalFree(descriptor);
	if (file == INVALID_HANDLE_VALUE) {
		if (error == ERROR_FILE_EXISTS) return std::nullopt;
		throw NetCryptoError("PrivateFile: cannot create " + path);
	}
	PrivateFile created(path, reinterpret_cast<intptr_t>(file));
	DWORD features = 0;
	if (access == PrivateAccess::CurrentUser && (!GetVolumeInformationByHandleW(file, nullptr, 0,
														 nullptr, nullptr, &features, nullptr, 0) ||
														(features & FILE_PERSISTENT_ACLS) == 0)) {
		created.discard();
		throw NetCryptoError("PrivateFile: this drive cannot protect " + path);
	}
	return created;
}

void PrivateFile::write(const void* data, size_t size) {
	DWORD written = 0;
	if (!WriteFile(reinterpret_cast<HANDLE>(m_handle), data, static_cast<DWORD>(size), &written,
				nullptr) ||
			written != size) {
		throw NetCryptoError("PrivateFile: cannot write " + m_path);
	}
}

void PrivateFile::close() {
	if (m_handle == kClosed) return;
	CloseHandle(reinterpret_cast<HANDLE>(std::exchange(m_handle, kClosed)));
}

#else

std::optional<PrivateFile> PrivateFile::create(const std::string& path, PrivateAccess access) {
	const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (file < 0) {
		if (errno == EEXIST) return std::nullopt;
		throw NetCryptoError("PrivateFile: cannot create " + path);
	}
	PrivateFile created(path, file);
	struct stat status{};
	if (access == PrivateAccess::CurrentUser &&
			(::fstat(file, &status) != 0 || (status.st_mode & 077) != 0)) {
		created.discard();
		throw NetCryptoError("PrivateFile: this drive cannot protect " + path);
	}
	return created;
}

void PrivateFile::write(const void* data, size_t size) {
	if (::write(static_cast<int>(m_handle), data, size) != static_cast<ssize_t>(size)) {
		throw NetCryptoError("PrivateFile: cannot write " + m_path);
	}
}

void PrivateFile::close() {
	if (m_handle == kClosed) return;
	::close(static_cast<int>(std::exchange(m_handle, kClosed)));
}

#endif

}  // namespace bird
