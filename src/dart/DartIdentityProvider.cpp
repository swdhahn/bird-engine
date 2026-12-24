#include "DartIdentityProvider.h"

#include <map>
#include <stdexcept>
#include <utility>
#include <variant>

#include "../network/NetErrors.h"
#include "DartIsolateScope.h"
#include "DartNetBridge.h"

namespace bird {
namespace {

using Proof = std::promise<std::vector<uint8_t>>;
using PlayerId = std::promise<std::string>;

/** Requests that await an answer from Dart. Main thread only. */
std::map<int32_t, std::variant<Proof, PlayerId>> open;
int32_t nextTicket = 1;

/** Passes a request to Dart, which answers at once or later. */
template <typename Promise>
auto ask(int32_t index, const IdentityRequest& request, const std::vector<uint8_t>& proof) {
	const DartNetCallbacks& dart = dartNetCallbacks();
	if (dart.identity == nullptr) throw NetError("the script has ended");
	const int32_t ticket = nextTicket++;
	auto future = std::get<Promise>(open.try_emplace(ticket, Promise()).first->second).get_future();
	const DartIsolateScope scope(dart.isolate);
	dart.identity(index, ticket, std::is_same_v<Promise, Proof>, request.challenge.data(),
			request.server.data(), proof.data(), static_cast<int32_t>(proof.size()));
	return future;
}

}  // namespace

DartIdentityProvider::DartIdentityProvider(int32_t index, std::string name)
	: m_index(index), m_name(std::move(name)) {}

std::string DartIdentityProvider::name() const {
	return m_name;
}

std::future<std::vector<uint8_t>> DartIdentityProvider::prove(const IdentityRequest& request) {
	return ask<Proof>(m_index, request, {});
}

std::future<std::string> DartIdentityProvider::verify(
		const IdentityRequest& request, std::vector<uint8_t> proof) {
	return ask<PlayerId>(m_index, request, proof);
}

void DartIdentityProvider::answer(int32_t ticket, std::vector<uint8_t> bytes) {
	const auto entry = open.find(ticket);
	if (entry == open.end()) return;
	if (auto* proof = std::get_if<Proof>(&entry->second)) {
		proof->set_value(std::move(bytes));
	} else {
		std::get<PlayerId>(entry->second).set_value(std::string(bytes.begin(), bytes.end()));
	}
	open.erase(entry);
}

void DartIdentityProvider::fail(int32_t ticket, const std::string& reason) {
	const auto entry = open.find(ticket);
	if (entry == open.end()) return;
	const auto error = std::make_exception_ptr(NetError(reason));
	std::visit([&](auto& promise) { promise.set_exception(error); }, entry->second);
	open.erase(entry);
}

void DartIdentityProvider::abandonAll() {
	open.clear();  // a promise destroyed without a value refuses the player
}

}  // namespace bird
