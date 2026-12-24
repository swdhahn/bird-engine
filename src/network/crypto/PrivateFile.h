#ifndef BIRD_NETWORK_CRYPTO_PRIVATEFILE_H
#define BIRD_NETWORK_CRYPTO_PRIVATEFILE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace bird {

/**
 * Who may open a private file on Windows. Elsewhere, always the owner alone.
 * Administrators can take possession of any file, whatever its rules.
 */
enum class PrivateAccess { CurrentUser, OwnerAndAdministrators };

/**
 * A new file that other users cannot open, not even while it is written.
 * Every write reaches the operating system at once, so a crash of this program
 * loses nothing.
 */
class PrivateFile {
   public:
	/**
	 * Creates `path` exclusively.
	 * @return Empty when the file already exists.
	 * @throws NetCryptoError when the file cannot be created or protected; for
	 *         CurrentUser, also when the drive ignores access rules, as FAT does.
	 */
	static std::optional<PrivateFile> create(const std::string& path, PrivateAccess access);

	PrivateFile(PrivateFile&& other) noexcept;
	PrivateFile(const PrivateFile&) = delete;
	PrivateFile& operator=(const PrivateFile&) = delete;
	PrivateFile& operator=(PrivateFile&&) = delete;
	~PrivateFile();

	/** Appends. @throws NetCryptoError when not everything was written. */
	void write(const void* data, size_t size);
	/** Closes and deletes the file. */
	void discard();

   private:
	PrivateFile(std::string path, intptr_t handle);
	void close();

	std::string m_path;
	intptr_t m_handle;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_PRIVATEFILE_H
