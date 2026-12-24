#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/network/NetErrors.h"
#include "../src/network/crypto/Handshake.h"
#include "../src/network/crypto/NetCrypto.h"
#include "../src/network/crypto/ReplayWindow.h"
#include "../src/network/socket/NetSocket.h"

using namespace bird;

namespace {

using Bytes = std::vector<uint8_t>;

SessionKeys mirrored(const SessionKeys& keys) {
	SessionKeys other;
	other.send = keys.receive;
	other.receive = keys.send;
	return other;
}

SessionKeys randomKeys() {
	SessionKeys keys;
	randomBytes(keys.send.data(), 32);
	randomBytes(keys.receive.data(), 32);
	return keys;
}

Bytes sealText(SecureChannel& channel, const std::string& text) {
	Bytes packet(text.size() + SecureChannel::kOverhead);
	uint64_t counter = 0;
	packet.resize(channel.seal(reinterpret_cast<const uint8_t*>(text.data()), text.size(),
			packet.data(), packet.size(), counter));
	return packet;
}

std::optional<std::string> openText(SecureChannel& channel, const Bytes& packet) {
	uint8_t plain[kNetMaxDatagram];
	size_t size = 0;
	uint64_t counter = 0;
	if (!channel.open(packet.data(), packet.size(), plain, sizeof(plain), size, counter)) {
		return std::nullopt;
	}
	return std::string(reinterpret_cast<const char*>(plain), size);
}

/** One client and one server exchanging handshake datagrams through a filter. */
struct Exchange {
	/** Returns false to drop the datagram; may modify the bytes. */
	using Filter = std::function<bool(bool toServer, Bytes& bytes)>;

	explicit Exchange(std::optional<ServerPublicKey> expected = std::nullopt)
		: identity(ServerIdentity::generate()),
		  server(identity),
		  client(0.0, 5.0, expected),
		  address(NetEndpoint::parse("10.0.0.1", 5000)) {}

	void step(double now) {
		std::vector<Bytes> toServer;
		std::vector<Bytes> toClient;
		client.update(now, [&](const uint8_t* data, size_t size) {
			EXPECT_LE(size, kNetMaxDatagram);
			toServer.emplace_back(data, data + size);
		});
		for (Bytes& bytes : toServer) {
			if (filter && !filter(true, bytes)) continue;
			bytesToServer += bytes.size();
			auto keys = server.handle(address, bytes.data(), bytes.size(), now,
					[&](const uint8_t* data, size_t size) {
						EXPECT_LE(size, kNetMaxDatagram);
						bytesToClient += size;
						toClient.emplace_back(data, data + size);
					});
			if (keys) {
				serverKeys = keys;
				established++;
			}
		}
		for (Bytes& bytes : toClient) {
			if (filter && !filter(false, bytes)) continue;
			client.handle(bytes.data(), bytes.size(), now);
		}
	}

	void run() {
		for (double now = 0.0; now < 5.5; now += 0.05) {
			step(now);
			if (client.state() == ClientHandshake::State::Established ||
					client.state() == ClientHandshake::State::Failed) {
				return;
			}
		}
	}

	ServerIdentity identity;
	ServerHandshake server;
	ClientHandshake client;
	NetEndpoint address;
	Filter filter;
	std::optional<SessionKeys> serverKeys;
	int established = 0;
	size_t bytesToServer = 0;
	size_t bytesToClient = 0;
};

void expectWorkingSession(Exchange& exchange) {
	ASSERT_EQ(exchange.client.state(), ClientHandshake::State::Established);
	ASSERT_TRUE(exchange.serverKeys.has_value());
	SecureChannel client(exchange.client.keys());
	SecureChannel server(*exchange.serverKeys);
	EXPECT_EQ(openText(server, sealText(client, "hello")), "hello");
	EXPECT_EQ(openText(client, sealText(server, "welcome")), "welcome");
}

TEST(NetReplayWindow, RejectsRepeatsAndStaleCounters) {
	ReplayWindow window;
	EXPECT_FALSE(window.accepts(0));
	for (uint64_t counter : {1ull, 3ull, 2ull, 700ull}) {
		ASSERT_TRUE(window.accepts(counter));
		window.commit(counter);
		EXPECT_FALSE(window.accepts(counter));
	}
	EXPECT_TRUE(window.accepts(4));
	window.commit(1027);
	EXPECT_FALSE(window.accepts(3));  // exactly one window behind
	EXPECT_TRUE(window.accepts(4));
	window.commit(1u << 20);
	EXPECT_FALSE(window.accepts(1027));
	EXPECT_TRUE(window.accepts((1u << 20) - 1023));
}

TEST(NetReplayWindow, MatchesReferenceModel) {
	std::mt19937 random(3);
	ReplayWindow window;
	std::vector<uint64_t> seen;
	uint64_t head = 1;
	for (int i = 0; i < 20000; i++) {
		head += random() % 3;
		const uint64_t back = random() % 1500;
		const uint64_t counter = head > back ? head - back : 1;
		const uint64_t highest = window.highest();
		const bool stale = highest >= counter && highest - counter >= ReplayWindow::kSize;
		const size_t from = seen.size() > 6000 ? seen.size() - 6000 : 0;
		const bool repeat = std::find(seen.begin() + static_cast<std::ptrdiff_t>(from), seen.end(),
									counter) != seen.end();
		ASSERT_EQ(window.accepts(counter), !stale && !repeat) << counter << " at " << highest;
		if (window.accepts(counter)) {
			window.commit(counter);
			seen.push_back(counter);
		}
	}
}

TEST(NetReplayWindow, ExpandsAcrossSixteenBitWrap) {
	ReplayWindow window;
	EXPECT_EQ(window.expand(1), 1u);
	EXPECT_EQ(window.expand(0xffff), 0u);
	window.commit(65534);
	EXPECT_EQ(window.expand(65535), 65535u);
	EXPECT_EQ(window.expand(0), 65536u);
	EXPECT_EQ(window.expand(5), 65541u);
	EXPECT_EQ(window.expand(65000), 65000u);
}

TEST(NetSecureChannel, RoundTripsAndRejectsForgeries) {
	const SessionKeys keys = randomKeys();
	SecureChannel sender(keys);
	SecureChannel receiver(mirrored(keys));
	const Bytes packet = sealText(sender, "payload");
	EXPECT_EQ(std::search(packet.begin(), packet.end(), "payload", "payload" + 7), packet.end());
	for (size_t index = 0; index < packet.size(); index++) {
		Bytes forged = packet;
		forged[index] ^= 0x01;
		ASSERT_FALSE(openText(receiver, forged).has_value()) << "byte " << index;
	}
	for (size_t size = 0; size < packet.size(); size++) {
		ASSERT_FALSE(openText(receiver, Bytes(packet.begin(), packet.begin() + size)).has_value());
	}
	EXPECT_EQ(openText(receiver, packet), "payload");
	EXPECT_FALSE(openText(receiver, packet).has_value());  // replay
	EXPECT_FALSE(openText(sender, packet).has_value());	   // reflection
}

TEST(NetSecureChannel, SurvivesReorderingBeyondCounterWrap) {
	const SessionKeys keys = randomKeys();
	SecureChannel sender(keys);
	SecureChannel receiver(mirrored(keys));
	for (int i = 0; i < 70000; i += 2) {
		const Bytes first = sealText(sender, "a");
		const Bytes second = sealText(sender, "b");
		ASSERT_EQ(openText(receiver, second), "b");
		ASSERT_EQ(openText(receiver, first), "a");
	}
}

TEST(NetSecureChannel, RefusesSmallBuffers) {
	SecureChannel channel(randomKeys());
	uint8_t out[SecureChannel::kOverhead];
	const uint8_t payload[1] = {1};
	uint64_t counter = 0;
	EXPECT_THROW(channel.seal(payload, 1, out, sizeof(out), counter), std::invalid_argument);
	EXPECT_NO_THROW(channel.seal(payload, 0, out, sizeof(out), counter));
}

TEST(NetHandshake, EstablishesMatchingKeysWithoutAmplification) {
	Exchange exchange;
	exchange.run();
	expectWorkingSession(exchange);
	EXPECT_EQ(exchange.established, 1);
	EXPECT_EQ(exchange.client.serverKey(), exchange.identity.publicKey());
	EXPECT_LE(exchange.bytesToClient, exchange.bytesToServer);
}

TEST(NetHandshake, CompletesUnderHeavyLoss) {
	for (uint32_t seed = 0; seed < 20; seed++) {
		Exchange exchange;
		std::mt19937 random(seed);
		exchange.filter = [&](bool, Bytes&) { return random() % 10 >= 3; };
		exchange.run();
		expectWorkingSession(exchange);
	}
}

TEST(NetHandshake, RecoversFromCorruptedReplies) {
	Exchange exchange;
	int corrupted = 0;
	exchange.filter = [&](bool toServer, Bytes& bytes) {
		if (!toServer && bytes[0] == 4 && corrupted < 2) {
			bytes[bytes.size() / 2] ^= 0x40;
			corrupted++;
		}
		return true;
	};
	exchange.run();
	EXPECT_EQ(corrupted, 2);
	expectWorkingSession(exchange);
}

TEST(NetHandshake, NeverEstablishesWhenKeyIsAltered) {
	Exchange exchange;
	exchange.filter = [](bool toServer, Bytes& bytes) {
		if (toServer && bytes[0] == 3) bytes.back() ^= 0x01;
		return true;
	};
	exchange.run();
	EXPECT_EQ(exchange.client.state(), ClientHandshake::State::Failed);
	EXPECT_EQ(exchange.client.failure(), ClientHandshake::Failure::Timeout);
}

TEST(NetHandshake, EnforcesPinnedIdentity) {
	Exchange impostor(ServerIdentity::generate().publicKey());
	impostor.run();
	EXPECT_EQ(impostor.client.failure(), ClientHandshake::Failure::IdentityMismatch);
	EXPECT_THROW(impostor.client.keys(), std::logic_error);
}

TEST(NetHandshake, ReportsVersionMismatch) {
	Exchange exchange;
	exchange.filter = [](bool toServer, Bytes& bytes) {
		if (!toServer) return true;
		bytes[1] = 99;
		return true;
	};
	exchange.run();
	EXPECT_EQ(exchange.established, 0);
	// The server answers with its real version, which equals the client's own;
	// the client ignores that contradiction instead of trusting a forger.
	EXPECT_EQ(exchange.client.failure(), ClientHandshake::Failure::Timeout);

	Exchange newer;
	newer.filter = [](bool toServer, Bytes& bytes) {
		if (toServer) {
			bytes[1] = 99;
		} else if (bytes[0] == 6) {
			bytes[33] = 99;
		}
		return true;
	};
	newer.run();
	EXPECT_EQ(newer.client.failure(), ClientHandshake::Failure::VersionMismatch);
}

TEST(NetHandshake, CookieIsBoundToAddressAndTime) {
	const ServerIdentity identity = ServerIdentity::generate();
	ServerHandshake server(identity);
	ClientHandshake client(0.0, 60.0, std::nullopt);
	const NetEndpoint owner = NetEndpoint::parse("10.0.0.1", 5000);
	const NetEndpoint thief = NetEndpoint::parse("10.0.0.2", 5000);
	std::vector<Bytes> sent;
	const auto collect = [&](const uint8_t* data, size_t size) {
		sent.emplace_back(data, data + size);
	};
	client.update(0.0, collect);
	Bytes cookie;
	server.handle(owner, sent[0].data(), sent[0].size(), 0.0,
			[&](const uint8_t* data, size_t size) { cookie.assign(data, data + size); });
	EXPECT_EQ(server.pendingCount(), 0u);  // a Hello costs the server no memory
	client.handle(cookie.data(), cookie.size(), 0.0);
	sent.clear();
	client.update(0.0, collect);
	ASSERT_EQ(sent.size(), 2u);
	int answers = 0;
	const auto count = [&](const uint8_t*, size_t) { answers++; };
	for (const Bytes& bytes : sent) {
		EXPECT_FALSE(server.handle(thief, bytes.data(), bytes.size(), 0.0, count));
		EXPECT_FALSE(server.handle(owner, bytes.data(), bytes.size(), 11.0, count));
	}
	EXPECT_EQ(answers, 0);
	EXPECT_EQ(server.pendingCount(), 0u);
	server.handle(owner, sent[1].data(), sent[1].size(), 1.0, count);
	EXPECT_TRUE(server.handle(owner, sent[0].data(), sent[0].size(), 1.0, count));
	EXPECT_EQ(answers, 2);
	server.expire(20.0);
	EXPECT_EQ(server.pendingCount(), 0u);
}

TEST(NetHandshake, LimitsPendingAndExchangeRate) {
	const ServerIdentity identity = ServerIdentity::generate();
	HandshakeLimits limits;
	limits.maxPendingPerAddress = 3;
	limits.exchangesPerSecond = 2.0;
	ServerHandshake server(identity, limits);
	int established = 0;
	for (uint16_t port = 1; port <= 10; port++) {
		const NetEndpoint from = NetEndpoint::parse("10.0.0.1", port);
		ClientHandshake client(0.0, 5.0, std::nullopt);
		for (int round = 0; round < 2; round++) {
			std::vector<Bytes> sent;
			client.update(0.0, [&](const uint8_t* data, size_t size) {
				sent.emplace_back(data, data + size);
			});
			for (const Bytes& bytes : sent) {
				if (server.handle(from, bytes.data(), bytes.size(), 0.0,
							[&](const uint8_t* data, size_t size) {
								client.handle(data, size, 0.0);
							})) {
					established++;
				}
			}
		}
	}
	EXPECT_EQ(server.pendingCount(), 3u);
	EXPECT_EQ(established, 2);
}

TEST(NetHandshake, IgnoresRandomDatagrams) {
	const ServerIdentity identity = ServerIdentity::generate();
	ServerHandshake server(identity);
	ClientHandshake client(0.0, 5.0, std::nullopt);
	const NetEndpoint from = NetEndpoint::parse("10.0.0.1", 1);
	std::mt19937 random(17);
	for (int i = 0; i < 50000; i++) {
		Bytes bytes(random() % kNetMaxDatagram);
		for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
		if (!bytes.empty()) bytes[0] = static_cast<uint8_t>(random() % 7);
		EXPECT_FALSE(server.handle(
				from, bytes.data(), bytes.size(), 0.0, [](const uint8_t*, size_t) {}));
		client.handle(bytes.data(), bytes.size(), 0.0);
	}
	EXPECT_EQ(server.pendingCount(), 0u);
	EXPECT_EQ(client.state(), ClientHandshake::State::AwaitingCookie);
}

TEST(NetServerIdentity, PersistsAndRejectsMalformedFiles) {
	const std::string path =
			(std::filesystem::temp_directory_path() /
					("bird_identity_" +
							std::to_string(
									std::chrono::steady_clock::now().time_since_epoch().count())))
					.string();
	const ServerIdentity created = ServerIdentity::loadOrCreate(path);
	EXPECT_EQ(ServerIdentity::loadOrCreate(path).publicKey(), created.publicKey());
	EXPECT_EQ(parseFingerprint(toFingerprint(created.publicKey())), created.publicKey());
#if !defined(_WIN32)
	EXPECT_EQ(std::filesystem::status(path).permissions(),
			std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
	std::ofstream(path, std::ios::trunc) << "not a key";
	EXPECT_THROW(ServerIdentity::loadOrCreate(path), NetCryptoError);
	std::filesystem::remove(path);
	EXPECT_THROW(ServerIdentity::loadOrCreate("/nonexistent/directory/key"), NetCryptoError);
	EXPECT_THROW(parseFingerprint("abc"), std::invalid_argument);
}

TEST(NetPassword, VerifiesOnlyTheOriginal) {
	const std::string hash = hashPassword("correct horse");
	EXPECT_EQ(hash.find("correct"), std::string::npos);
	EXPECT_EQ(hash.rfind("$argon2id$", 0), 0u);
	EXPECT_TRUE(verifyPassword(hash, "correct horse"));
	EXPECT_FALSE(verifyPassword(hash, "correct horsf"));
	EXPECT_FALSE(verifyPassword("garbage", "correct horse"));
}

}  // namespace
