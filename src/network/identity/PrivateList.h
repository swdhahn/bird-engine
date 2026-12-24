#ifndef BIRD_NETWORK_IDENTITY_PRIVATELIST_H
#define BIRD_NETWORK_IDENTITY_PRIVATELIST_H

#include <functional>
#include <string>

#include "../../serialization/Json.h"

namespace bird::privateList {

/**
 * Reads a list that only the owner of this server may alter, from a JSON file.
 * An absent file, or an empty path, holds nothing.
 * @param accept Receives every entry in order; throws std::invalid_argument for a bad one.
 * @throws NetError when an existing file cannot be read or is malformed: a
 *         server must not begin with only part of its rules.
 */
void load(const std::string& path, const std::function<void(const JsonValue&)>& accept);

/**
 * Replaces the file in one step, so that a failure keeps the old list. Does
 * nothing for an empty path.
 * @param entries A JSON array.
 * @throws NetError when the file cannot be written.
 */
void save(const std::string& path, const JsonValue& entries);

/**
 * A text of an entry; empty when absent.
 * @throws std::invalid_argument when the entry is no object or the field no text.
 */
std::string textField(const JsonValue& entry, const char* key);

}  // namespace bird::privateList

#endif	// BIRD_NETWORK_IDENTITY_PRIVATELIST_H
