#include "FileLock.h"

#include <chrono>
#include <thread>

#include "../NetErrors.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace bird {
namespace {

constexpr int kAttempts = 200;
constexpr std::chrono::milliseconds kPause(5);

}  // namespace

#if defined(_WIN32)

FileLock::FileLock(const std::string& path) {
	const std::string lock = path + ".lock";
	for (int attempt = 0; attempt < kAttempts; attempt++) {
		// Sharing nothing makes every other attempt to open the file fail.
		const HANDLE file = CreateFileA(lock.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
				FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file != INVALID_HANDLE_VALUE) {
			m_handle = reinterpret_cast<intptr_t>(file);
			return;
		}
		if (GetLastError() != ERROR_SHARING_VIOLATION) {
			throw NetCryptoError("FileLock: cannot open " + lock);
		}
		std::this_thread::sleep_for(kPause);
	}
	throw NetCryptoError("FileLock: another program keeps " + lock);
}

FileLock::~FileLock() {
	CloseHandle(reinterpret_cast<HANDLE>(m_handle));
}

#else

FileLock::FileLock(const std::string& path) {
	const std::string lock = path + ".lock";
	const int file = ::open(lock.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (file < 0) throw NetCryptoError("FileLock: cannot open " + lock);
	for (int attempt = 0; attempt < kAttempts; attempt++) {
		if (::flock(file, LOCK_EX | LOCK_NB) == 0) {
			m_handle = file;
			return;
		}
		if (errno != EWOULDBLOCK && errno != EINTR) break;
		std::this_thread::sleep_for(kPause);
	}
	::close(file);
	throw NetCryptoError("FileLock: cannot obtain " + lock);
}

FileLock::~FileLock() {
	::close(static_cast<int>(m_handle));
}

#endif

}  // namespace bird
