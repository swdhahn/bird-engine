#include "Utf8.h"

#include <algorithm>

namespace bird::utf8 {

uint32_t decode(const std::string& text, size_t& index) {
	const auto byte = [&text](size_t i) {
		return static_cast<unsigned char>(text[i]);
	};
	const unsigned char lead = byte(index);
	if (lead < 0x80) {
		++index;
		return lead;
	}
	size_t length;
	uint32_t codepoint;
	uint32_t minimum;
	if ((lead & 0xE0) == 0xC0) {
		length = 2;
		codepoint = lead & 0x1F;
		minimum = 0x80;
	} else if ((lead & 0xF0) == 0xE0) {
		length = 3;
		codepoint = lead & 0x0F;
		minimum = 0x800;
	} else if ((lead & 0xF8) == 0xF0) {
		length = 4;
		codepoint = lead & 0x07;
		minimum = 0x10000;
	} else {
		++index;  // stray continuation or invalid lead byte
		return kReplacementCharacter;
	}
	if (index + length > text.size()) {
		++index;
		return kReplacementCharacter;
	}
	for (size_t i = 1; i < length; ++i) {
		const unsigned char next = byte(index + i);
		if (!isContinuation(next)) {
			++index;
			return kReplacementCharacter;
		}
		codepoint = (codepoint << 6) | (next & 0x3F);
	}
	if (codepoint < minimum || codepoint > 0x10FFFF ||
		(codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
		++index;  // overlong, out of range, or a surrogate
		return kReplacementCharacter;
	}
	index += length;
	return codepoint;
}

bool isValid(const std::string& text) {
	for (size_t index = 0; index < text.size();) {
		const size_t start = index;
		// A genuine U+FFFD spans three bytes; a malformed one advances by one.
		if (decode(text, index) == kReplacementCharacter && index == start + 1) return false;
	}
	return true;
}

void append(std::string& out, uint32_t codepoint) {
	if (codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
		codepoint = kReplacementCharacter;
	}
	if (codepoint < 0x80) {
		out.push_back(static_cast<char>(codepoint));
	} else if (codepoint < 0x800) {
		out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
		out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
	} else if (codepoint < 0x10000) {
		out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
		out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
	} else {
		out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
		out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
	}
}

std::string encode(uint32_t codepoint) {
	std::string out;
	append(out, codepoint);
	return out;
}

size_t next(const std::string& text, size_t index) {
	if (index >= text.size()) return text.size();
	decode(text, index);
	return index;
}

size_t previous(const std::string& text, size_t index) {
	index = std::min(index, text.size());
	if (index == 0) return 0;
	// Step back over at most three continuation bytes to the lead byte,
	// then confirm that decoding from it lands exactly on `index`.
	size_t start = index - 1;
	for (int i = 0; i < 3 && start > 0 &&
					isContinuation(static_cast<unsigned char>(text[start]));
		 ++i) {
		--start;
	}
	size_t probe = start;
	decode(text, probe);
	return probe == index ? start : index - 1;
}

bool isPrintable(const std::string& text, size_t maxBytes) {
	if (text.empty() || text.size() > maxBytes || !isValid(text)) return false;
	for (size_t index = 0; index < text.size();) {
		const uint32_t character = decode(text, index);
		// Terminals obey the controls above 0x7f as well.
		const bool control = character < 0x20 || (character >= 0x7f && character < 0xa0);
		const bool separator = character == 0x2028 || character == 0x2029;
		const bool reordering = (character >= 0x202a && character <= 0x202e) ||
								(character >= 0x2066 && character <= 0x2069);
		if (control || separator || reordering) return false;
	}
	return true;
}

size_t truncationPoint(const std::string& text, size_t maxBytes) {
	if (maxBytes >= text.size()) return text.size();
	size_t index = 0;
	while (index < maxBytes) {
		const size_t after = next(text, index);
		if (after > maxBytes) break;
		index = after;
	}
	return index;
}

}  // namespace bird::utf8
