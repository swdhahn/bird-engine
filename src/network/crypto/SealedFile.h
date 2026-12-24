#ifndef BIRD_NETWORK_CRYPTO_SEALEDFILE_H
#define BIRD_NETWORK_CRYPTO_SEALEDFILE_H

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "NetCrypto.h"
#include "PrivateFile.h"

namespace bird {

/** Largest block of a sealed file. */
constexpr size_t kMaxSealedBlock = 1024 * 1024;

/**
 * Writes an encrypted file block by block.
 *
 * Each file has a random key of its own, kept in a second file named like the
 * first plus `.key`. Only the owner can open either. Blocks are encrypted with
 * XChaCha20-Poly1305 and numbered, which reveals any alteration, removal, or
 * exchange of blocks. Whoever holds both files can read them: delete the key
 * to make the contents unreadable for good.
 */
class SealedFileWriter {
   public:
	/**
	 * @param maxBytes Size the file never exceeds.
	 * @throws NetCryptoError when either file exists already or cannot be created.
	 */
	SealedFileWriter(const std::string& path, uint64_t maxBytes);

	/**
	 * Appends one block.
	 * @return False, without writing, when the file would exceed its limit.
	 * @throws std::invalid_argument when `size` is 0 or exceeds kMaxSealedBlock.
	 * @throws NetCryptoError when the disk refuses.
	 */
	bool write(const uint8_t* data, size_t size);

   private:
	SecretBytes<32> m_key;
	PrivateFile m_file;
	uint64_t m_remaining;
	uint64_t m_blocks = 0;
	std::vector<uint8_t> m_scratch;
};

/** Reads what SealedFileWriter wrote. */
class SealedFileReader {
   public:
	/** @throws NetCryptoError when either file is missing or malformed. */
	explicit SealedFileReader(const std::string& path);

	/**
	 * Reads the next block.
	 * @return False at the end. A last block cut short, as after a crash, also ends the file.
	 * @throws NetCryptoError when a block was altered or the key does not match.
	 */
	bool read(std::vector<uint8_t>& out);

   private:
	SecretBytes<32> m_key;
	std::ifstream m_file;
	uint64_t m_blocks = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_SEALEDFILE_H
