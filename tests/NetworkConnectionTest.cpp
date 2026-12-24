#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/network/connection/NetConnection.h"
#include "../src/network/socket/MemoryHub.h"
#include "../src/network/socket/NetSimulator.h"

using namespace bird;

namespace {

using Bytes = std::vector<uint8_t>;

SessionKeys fixedKeys(uint8_t send, uint8_t receive) {
	SessionKeys keys;
	std::fill_n(keys.send.data(), 32, send);
	std::fill_n(keys.receive.data(), 32, receive);
	return keys;
}

/** One end of a simulated link. */
struct Side {
	Side(MemoryHub& hub, const NetConditions& conditions, uint32_t seed, const SessionKeys& keys,
			const NetConnectionSettings& settings)
		: socket(hub.open()),
		  simulator(*socket, conditions, seed),
		  connection(keys, 0.0, settings, [this](const uint8_t* data, size_t size) {
			  largest = std::max(largest, size);
			  simulator.send(remote, data, size);
		  }) {}

	void poll(double now) {
		simulator.update(now);
		NetEndpoint from;
		uint8_t buffer[kNetMaxDatagram];
		size_t size = 0;
		while (simulator.receive(from, buffer, sizeof(buffer), size)) {
			connection.receive(buffer, size, now,
					[this](NetChannel channel, const uint8_t* data, size_t length) {
						(channel == NetChannel::Reliable ? reliable : unreliable)
								.emplace_back(data, data + length);
					});
		}
		for (const NetConnection::Outcome& outcome : connection.takeOutcomes()) {
			outcomes[outcome.tag].push_back(outcome.delivered);
		}
	}

	std::unique_ptr<NetSocket> socket;
	NetSimulator simulator;
	NetEndpoint remote;
	NetConnection connection;
	std::vector<Bytes> reliable;
	std::vector<Bytes> unreliable;
	std::map<uint32_t, std::vector<bool>> outcomes;
	size_t largest = 0;
};

struct Link {
	explicit Link(
			NetConditions conditions = {}, uint32_t seed = 1, NetConnectionSettings settings = {})
		: a(hub, conditions, seed, fixedKeys(1, 2), settings),
		  b(hub, conditions, seed + 1000, fixedKeys(2, 1), settings) {
		a.remote = b.socket->localEndpoint();
		b.remote = a.socket->localEndpoint();
	}

	void tick() {
		a.poll(now);
		b.poll(now);
		a.connection.flush(now);
		b.connection.flush(now);
		now += 1.0 / 60.0;
	}

	void run(double seconds) {
		const double end = now + seconds;
		while (now < end) tick();
	}

	MemoryHub hub;
	Side a;
	Side b;
	double now = 0.0;
};

NetConditions roughNetwork() {
	NetConditions conditions;
	conditions.latencySeconds = 0.05;
	conditions.jitterSeconds = 0.03;
	conditions.lossProbability = 0.3;
	conditions.duplicateProbability = 0.05;
	return conditions;
}

Bytes patterned(size_t size, uint32_t seed) {
	std::mt19937 random(seed);
	Bytes bytes(size);
	for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
	return bytes;
}

TEST(NetConnection, ReliableMessagesSurviveHeavyLossInOrder) {
	for (uint32_t seed = 1; seed <= 5; seed++) {
		Link link(roughNetwork(), seed);
		std::vector<Bytes> sent;
		std::mt19937 random(seed);
		for (int i = 0; i < 300; i++) {
			sent.push_back(patterned(1 + random() % 200, i));
			link.a.connection.sendReliable(sent.back().data(), sent.back().size());
			link.tick();
		}
		link.run(10.0);
		ASSERT_EQ(link.b.reliable, sent) << "seed " << seed;
		EXPECT_TRUE(link.a.connection.reliableIdle());
	}
}

TEST(NetConnection, LargestMessageIsFragmentedAndReassembled) {
	Link link(roughNetwork(), 9);
	const Bytes large = patterned(NetConnection::kMaxReliable, 4);
	const Bytes trailing = patterned(10, 5);
	link.a.connection.sendReliable(large.data(), large.size());
	link.a.connection.sendReliable(trailing.data(), trailing.size());
	link.run(40.0);
	ASSERT_EQ(link.b.reliable.size(), 2u);
	EXPECT_EQ(link.b.reliable[0], large);
	EXPECT_EQ(link.b.reliable[1], trailing);
	EXPECT_LE(link.a.largest, kNetMaxDatagram);
	EXPECT_THROW(
			link.a.connection.sendReliable(large.data(), large.size() + 1), std::invalid_argument);
}

TEST(NetConnection, ReportsTheFateOfEveryTaggedMessageOnce) {
	Link link(roughNetwork(), 21);
	for (uint32_t tag = 1; tag <= 600; tag++) {
		const uint8_t payload[2] = {static_cast<uint8_t>(tag), static_cast<uint8_t>(tag >> 8)};
		link.a.connection.sendUnreliable(payload, sizeof(payload), tag);
		link.tick();
	}
	link.run(3.0);
	ASSERT_EQ(link.a.outcomes.size(), 600u);
	std::vector<bool> arrived(601, false);
	for (const Bytes& message : link.b.unreliable) arrived[message[0] | (message[1] << 8)] = true;
	int delivered = 0;
	for (const auto& [tag, fates] : link.a.outcomes) {
		ASSERT_EQ(fates.size(), 1u) << "tag " << tag;
		if (!fates[0]) continue;  // may be a false negative when acknowledgements are lost
		delivered++;
		EXPECT_TRUE(arrived[tag]) << "tag " << tag;
	}
	EXPECT_GT(delivered, 300);
	EXPECT_LT(delivered, 500);
}

TEST(NetConnection, MeasuresRoundTripAndLoss) {
	NetConditions conditions;
	conditions.latencySeconds = 0.08;
	Link clean(conditions);
	clean.run(5.0);
	EXPECT_NEAR(clean.a.connection.stats().rttSeconds, 0.16, 0.035);
	EXPECT_LT(clean.a.connection.stats().packetLoss, 0.01);

	conditions.lossProbability = 0.2;
	Link lossy(conditions, 3);
	for (int i = 0; i < 1200; i++) {
		const uint8_t payload = 1;
		lossy.a.connection.sendUnreliable(&payload, 1);
		lossy.tick();
	}
	EXPECT_NEAR(lossy.a.connection.stats().packetLoss, 0.2, 0.15);
}

TEST(NetConnection, RecoversWhenTheRoundTripGrowsBeyondTheTimeout) {
	Link link;
	link.run(3.0);
	NetConditions distant;
	distant.latencySeconds = 0.15;
	link.a.simulator.setConditions(distant);
	link.b.simulator.setConditions(distant);
	std::vector<Bytes> sent;
	// More than the window holds, so chunks nobody saw acknowledged would stall it.
	for (int i = 0; i < 600; i++) {
		sent.push_back(patterned(20, i));
		link.a.connection.sendReliable(sent.back().data(), sent.back().size());
		link.tick();
	}
	link.run(2.0);
	EXPECT_EQ(link.b.reliable, sent);
	EXPECT_TRUE(link.a.connection.reliableIdle());
	EXPECT_NEAR(link.a.connection.stats().rttSeconds, 0.3, 0.05);
	EXPECT_LT(link.a.connection.stats().packetLoss, 0.05);
}

TEST(NetConnection, IdleLinksStayAliveCheaply) {
	Link link;
	link.run(20.0);
	EXPECT_FALSE(link.a.connection.failed(link.now));
	EXPECT_FALSE(link.b.connection.failed(link.now));
	// Four keepalives and four acknowledgements per second, and no echo storm.
	EXPECT_LT(link.a.connection.stats().packetsSent, 200u);
}

TEST(NetConnection, SilentPeerTimesOut) {
	NetConnectionSettings settings;
	settings.timeoutSeconds = 2.0;
	NetConnection lonely(fixedKeys(1, 2), 0.0, settings, [](const uint8_t*, size_t) {});
	lonely.flush(1.9);
	EXPECT_FALSE(lonely.failed(1.9));
	EXPECT_TRUE(lonely.failed(2.1));
	EXPECT_EQ(lonely.failureReason(2.1), "timeout");
}

TEST(NetConnection, HonoursTheBandwidthAllowance) {
	NetConnectionSettings settings;
	settings.minimumRate = settings.initialRate = settings.maximumRate = 32.0 * 1024.0;
	Link link({}, 1, settings);
	const Bytes message = patterned(NetConnection::kMaxUnreliable, 1);
	for (int i = 0; i < 600; i++) {
		for (int copy = 0; copy < 4; copy++) {
			link.a.connection.sendUnreliable(message.data(), message.size());
		}
		link.tick();
	}
	const double rate = link.a.connection.stats().bytesSent / link.now;
	EXPECT_LT(rate, 32.0 * 1024.0 * 1.1);
	EXPECT_GT(rate, 32.0 * 1024.0 * 0.85);
}

TEST(NetConnection, ReliableDataProgressesBesideSnapshots) {
	NetConnectionSettings settings;
	settings.minimumRate = settings.initialRate = settings.maximumRate = 64.0 * 1024.0;
	Link link({}, 1, settings);
	const Bytes level = patterned(100 * 1024, 2);
	link.a.connection.sendReliable(level.data(), level.size());
	const Bytes snapshot = patterned(400, 1);
	for (int i = 0; i < 600; i++) {
		size_t budget = link.a.connection.unreliableBudget(link.now);
		while (budget >= snapshot.size()) {
			link.a.connection.sendUnreliable(snapshot.data(), snapshot.size());
			budget -= snapshot.size();
		}
		link.tick();
	}
	ASSERT_EQ(link.b.reliable.size(), 1u);
	EXPECT_EQ(link.b.reliable[0], level);
	EXPECT_GT(link.b.unreliable.size(), 300u);
}

TEST(NetConnection, UnresponsivePeerCannotExhaustMemory) {
	NetConnection connection(fixedKeys(1, 2), 0.0, {}, [](const uint8_t*, size_t) {});
	const Bytes message = patterned(NetConnection::kMaxReliable, 1);
	for (int i = 0; i < 20; i++) connection.sendReliable(message.data(), message.size());
	EXPECT_EQ(connection.failureReason(0.0), "overflow");
}

TEST(NetConnection, AuthenticatedGarbageFailsSafely) {
	std::mt19937 random(23);
	int failures = 0;
	for (int round = 0; round < 20000; round++) {
		SecureChannel attacker(fixedKeys(2, 1));
		NetConnection victim(fixedKeys(1, 2), 0.0, {}, [](const uint8_t*, size_t) {});
		Bytes payload(random() % 64);
		for (uint8_t& byte : payload) byte = static_cast<uint8_t>(random());
		if (payload.size() > 7) payload[7] = static_cast<uint8_t>(random() % 4);
		uint8_t packet[kNetMaxDatagram];
		uint64_t counter = 0;
		const size_t size =
				attacker.seal(payload.data(), payload.size(), packet, sizeof(packet), counter);
		victim.receive(packet, size, 0.0, [](NetChannel, const uint8_t*, size_t) {});
		victim.flush(0.1);
		if (victim.failed(0.0)) failures++;
	}
	EXPECT_GT(failures, 10000);
}

}  // namespace
