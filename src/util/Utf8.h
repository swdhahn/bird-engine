#ifndef BIRD_UTF8_H
#define BIRD_UTF8_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace bird::utf8 {

/** Substituted for every malformed sequence. */
constexpr uint32_t kReplacementCharacter = 0xFFFD;

/**
 * Decodes the codepoint starting at byte `index` and advances `index`
 * past it. Malformed, truncated, overlong and surrogate sequences decode
 * as U+FFFD and advance by one byte, so decoding always makes progress.
 * @pre index < text.size()
 */
uint32_t decode(const std::string& text, size_t& index);

/** True when `text` holds no malformed sequence. O(n). */
bool isValid(const std::string& text);

/**
 * True for well-formed text of 1 to `maxBytes` bytes without control characters,
 * line separators, or marks that reorder text, which is therefore safe to print.
 */
bool isPrintable(const std::string& text, size_t maxBytes);

/** Appends the UTF-8 encoding of a codepoint (invalid ones as U+FFFD). */
void append(std::string& out, uint32_t codepoint);

/** The UTF-8 encoding of one codepoint. */
std::string encode(uint32_t codepoint);

/** True for a continuation byte (10xxxxxx). */
inline bool isContinuation(unsigned char byte) {
	return (byte & 0xC0) == 0x80;
}

/** Byte index of the next codepoint boundary after `index` (clamped). */
size_t next(const std::string& text, size_t index);

/** Byte index of the codepoint boundary before `index` (clamped at 0). */
size_t previous(const std::string& text, size_t index);

/**
 * Largest boundary <= maxBytes: truncating there never splits a
 * multi-byte sequence.
 */
size_t truncationPoint(const std::string& text, size_t maxBytes);

}  // namespace bird::utf8

#endif	// BIRD_UTF8_H
