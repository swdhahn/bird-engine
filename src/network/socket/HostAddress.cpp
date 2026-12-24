#include "HostAddress.h"

#include <charconv>
#include <stdexcept>

namespace bird {
namespace {

uint16_t parsePort(const std::string& text) {
	unsigned value = 0;
	const char* end = text.data() + text.size();
	const auto [stopped, error] = std::from_chars(text.data(), end, value);
	if (error != std::errc() || stopped != end || value == 0 || value > 65535) {
		throw std::invalid_argument("invalid port '" + text + "'");
	}
	return static_cast<uint16_t>(value);
}

}  // namespace

HostAddress HostAddress::parse(const std::string& text, uint16_t defaultPort) {
	const std::invalid_argument invalid("invalid address '" + text + "'");
	HostAddress address{"", defaultPort};
	std::string rest;
	if (!text.empty() && text.front() == '[') {
		const size_t close = text.find(']');
		if (close == std::string::npos) throw invalid;
		address.host = text.substr(1, close - 1);
		rest = text.substr(close + 1);
		if (!rest.empty() && rest.front() != ':') throw invalid;
	} else {
		const size_t colon = text.find(':');
		const bool hasPort = colon != std::string::npos && colon == text.rfind(':');
		address.host = hasPort ? text.substr(0, colon) : text;
		if (hasPort) rest = text.substr(colon);
	}
	if (address.host.empty()) throw invalid;
	if (!rest.empty()) address.port = parsePort(rest.substr(1));
	return address;
}

}  // namespace bird
