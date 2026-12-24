#ifndef BIRD_NETWORK_SESSION_FILELOCK_H
#define BIRD_NETWORK_SESSION_FILELOCK_H

#include <cstdint>
#include <string>

namespace bird {

/**
 * Lets one program at a time change a file that several share.
 *
 * Holds "<path>.lock", which stays behind empty. The operating system releases
 * the lock when a program ends, even by a crash.
 */
class FileLock {
   public:
	/**
	 * Waits at most one second for its turn.
	 * @throws NetCryptoError when the lock cannot be opened or stays taken.
	 */
	explicit FileLock(const std::string& path);
	FileLock(const FileLock&) = delete;
	FileLock& operator=(const FileLock&) = delete;
	~FileLock();

   private:
	intptr_t m_handle;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_FILELOCK_H
