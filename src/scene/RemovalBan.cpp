#include "RemovalBan.h"

#include <stdexcept>

namespace bird {
namespace {

int bans = 0;

}  // namespace

RemovalBan::RemovalBan() {
	bans++;
}

RemovalBan::~RemovalBan() {
	bans--;
}

void RemovalBan::check() {
	if (bans == 0) return;
	throw std::logic_error(
			"simulate() may not remove objects or components while isReplaying is true");
}

}  // namespace bird
