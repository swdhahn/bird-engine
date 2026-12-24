#ifndef BIRD_PASSWORDINPUT_H
#define BIRD_PASSWORDINPUT_H

#include <string>

#include "network/crypto/SecretString.h"

namespace bird {

/** Longest password the readers below accept, in bytes. */
constexpr size_t kMaxPasswordBytes = 1024;

/**
 * Reads a password from the first line of a file.
 * @throws std::runtime_error when the file cannot be read, holds no password,
 *         holds one that is too long, or, on POSIX systems, when other users
 *         may access it.
 */
SecretString readPasswordFile(const std::string& path);

/**
 * Asks for a password on the terminal without displaying what is typed.
 * @param prompt Text shown before the input.
 * @throws std::runtime_error without a terminal, or when the user cancels.
 */
SecretString promptPassword(const std::string& prompt);

}  // namespace bird

#endif	// BIRD_PASSWORDINPUT_H
