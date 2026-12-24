#ifndef BIRD_DART_IDENTITY_PROVIDER_H
#define BIRD_DART_IDENTITY_PROVIDER_H

#include <cstdint>
#include <string>

#include "../network/identity/IdentityProvider.h"

namespace bird {

/** An identity provider written in Dart. Refuses everybody once its isolate has ended. */
class DartIdentityProvider final : public IdentityProvider {
   public:
	/** @param index Position among the providers that Dart registered. */
	DartIdentityProvider(int32_t index, std::string name);

	std::string name() const override;
	std::future<std::vector<uint8_t>> prove(const IdentityRequest& request) override;
	std::future<std::string> verify(
			const IdentityRequest& request, std::vector<uint8_t> proof) override;

	/** Delivers what Dart answered. Later answers to the same ticket are ignored. */
	static void answer(int32_t ticket, std::vector<uint8_t> bytes);
	/** Delivers that Dart failed. */
	static void fail(int32_t ticket, const std::string& reason);
	/** Refuses every request still open, because the isolate is about to end. */
	static void abandonAll();

   private:
	int32_t m_index;
	std::string m_name;
};

}  // namespace bird

#endif	// BIRD_DART_IDENTITY_PROVIDER_H
