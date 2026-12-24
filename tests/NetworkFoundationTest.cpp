#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../src/network/NetErrors.h"
#include "../src/network/socket/MemoryHub.h"
#include "../src/network/socket/NetSimulator.h"
#include "../src/network/socket/SpscRing.h"
#include "../src/network/socket/ThreadedUdpSocket.h"
#include "../src/network/socket/UdpSocket.h"
#include "../src/network/wire/BitBuffer.h"
#include "../src/network/wire/Quantize.h"
#include "../src/platform/ChildProcess.h"

using namespace bird;

namespace {

/** Drains a socket and returns the first byte of every datagram in arrival order. */
std::vector<int> drainFirstBytes(NetSocket& socket) {
	std::vector<int> values;
	NetEndpoint from;
	uint8_t buffer[kNetMaxDatagram];
	size_t size = 0;
	while (socket.receive(from, buffer, sizeof(buffer), size)) values.push_back(buffer[0]);
	return values;
}

TEST(NetBitBuffer, RandomSequencesRoundTrip) {
	std::mt19937 random(7);
	for (int round = 0; round < 200; round++) {
		std::vector<uint8_t> buffer(kNetMaxDatagram, 0xff);
		BitWriter writer(buffer.data(), buffer.size());
		std::vector<std::pair<uint32_t, unsigned>> expected;
		for (int item = 0; item < 250; item++) {
			const unsigned count = 1 + random() % 32;
			const uint32_t value = random() >> (32 - count);
			expected.emplace_back(value, count);
			writer.bits(value, count);
		}
		ASSERT_FALSE(writer.overflowed());
		BitReader reader(buffer.data(), writer.byteCount());
		for (const auto& [value, count] : expected) {
			uint32_t decoded = 0;
			ASSERT_TRUE(reader.bits(decoded, count));
			ASSERT_EQ(decoded, value);
		}
		EXPECT_TRUE(reader.exhausted());
	}
}

TEST(NetBitBuffer, VariableIntegersUseSmallestClass) {
	const std::pair<uint32_t, size_t> cases[] = {{0, 6}, {15, 6}, {16, 10}, {255, 10}, {256, 18},
			{65535, 18}, {65536, 34}, {0xffffffffu, 34}};
	for (const auto& [value, bitCount] : cases) {
		uint8_t buffer[8] = {};
		BitWriter writer(buffer, sizeof(buffer));
		writer.varU32(value);
		EXPECT_EQ(writer.bitCount(), bitCount);
		BitReader reader(buffer, writer.byteCount());
		uint32_t decoded = 0;
		ASSERT_TRUE(reader.varU32(decoded));
		EXPECT_EQ(decoded, value);
	}
}

TEST(NetBitBuffer, OverflowRestoresToMark) {
	uint8_t buffer[2] = {0xff, 0xff};
	BitWriter writer(buffer, sizeof(buffer));
	writer.bits(5, 3);
	const BitWriter::Mark mark = writer.mark();
	writer.bits(0x3ff, 10);
	writer.bits(0xf, 4);
	EXPECT_TRUE(writer.overflowed());
	writer.restore(mark);
	EXPECT_FALSE(writer.overflowed());
	writer.bits(1, 2);
	EXPECT_EQ(writer.byteCount(), 1u);
	EXPECT_EQ(buffer[0], 5 | (1 << 3));
}

TEST(NetBitBuffer, RejectsBadCountsAndShortReads) {
	uint8_t buffer[1] = {0x80};
	BitWriter writer(buffer, sizeof(buffer));
	EXPECT_THROW(writer.bits(0, 0), std::invalid_argument);
	EXPECT_THROW(writer.bits(4, 2), std::invalid_argument);
	BitReader reader(buffer, sizeof(buffer));
	uint32_t value = 99;
	ASSERT_TRUE(reader.bits(value, 7));
	EXPECT_FALSE(reader.exhausted());  // non-zero padding is not canonical
	value = 99;
	EXPECT_FALSE(reader.bits(value, 2));
	EXPECT_EQ(value, 99u);
	EXPECT_FALSE(reader.bits(value, 1));
}

TEST(NetQuantize, RangeHonoursPrecisionAndClamps) {
	const QuantizedRange range(-512.0f, 512.0f, 0.01f);
	EXPECT_EQ(range.bitCount(), 17u);
	std::mt19937 random(11);
	for (int i = 0; i < 20000; i++) {
		const float value = static_cast<float>(random() / 4294967296.0 * 1024.0 - 512.0);
		EXPECT_NEAR(range.decode(range.encode(value)), value, 0.0051f);
	}
	EXPECT_FLOAT_EQ(range.decode(range.encode(9000.0f)), 512.0f);
	EXPECT_FLOAT_EQ(range.decode(range.encode(-9000.0f)), -512.0f);
	EXPECT_THROW(range.encode(std::numeric_limits<float>::quiet_NaN()), std::invalid_argument);
	EXPECT_THROW(QuantizedRange(1.0f, 1.0f, 0.1f), std::invalid_argument);
	EXPECT_THROW(QuantizedRange(0.0f, 1.0f, 0.0f), std::invalid_argument);
	EXPECT_THROW(QuantizedRange(0.0f, 1.0e9f, 0.001f), std::invalid_argument);
}

TEST(NetQuantize, RangeRejectsUnreachableRawValue) {
	const QuantizedRange range(0.0f, 10.0f, 1.0f);	// 11 legal values in 4 bits
	const uint8_t illegal[1] = {15};
	BitReader reader(illegal, 1);
	float value = 0.0f;
	EXPECT_FALSE(range.read(reader, value));
	EXPECT_FALSE(reader.ok());
}

TEST(NetQuantize, RotationsStayWithinAngularTolerance) {
	std::mt19937 random(13);
	auto component = [&] { return static_cast<float>(random() / 2147483648.0 - 1.0); };
	for (int i = 0; i < 20000; i++) {
		Quaternion source(component(), component(), component(), component());
		const float length = std::sqrt(source.x * source.x + source.y * source.y +
									   source.z * source.z + source.w * source.w);
		if (length < 0.01f) continue;
		uint8_t buffer[4] = {};
		BitWriter writer(buffer, sizeof(buffer));
		writeRotation(writer, source);
		ASSERT_EQ(writer.bitCount(), 32u);
		BitReader reader(buffer, sizeof(buffer));
		Quaternion decoded;
		ASSERT_TRUE(readRotation(reader, decoded));
		const float dot = std::fabs(source.x * decoded.x + source.y * decoded.y +
									source.z * decoded.z + source.w * decoded.w) /
						  length;
		ASSERT_GT(dot, 0.99999f);  // below roughly half a degree
	}
}

TEST(NetEndpoint, ParsesFormatsAndHashes) {
	const NetEndpoint ipv4 = NetEndpoint::parse("192.168.1.7", 7777);
	EXPECT_TRUE(ipv4.isIPv4());
	EXPECT_EQ(ipv4.toString(), "192.168.1.7:7777");
	EXPECT_EQ(ipv4, NetEndpoint::parse("::ffff:192.168.1.7", 7777));
	const NetEndpoint ipv6 = NetEndpoint::parse("2001:db8::1", 80);
	EXPECT_FALSE(ipv6.isIPv4());
	EXPECT_EQ(ipv6.toString(), "[2001:db8::1]:80");
	EXPECT_NE(ipv4, ipv6);
	EXPECT_EQ(std::hash<NetEndpoint>{}(ipv4),
			std::hash<NetEndpoint>{}(NetEndpoint::parse("192.168.1.7", 7777)));
	EXPECT_THROW(NetEndpoint::parse("example.com", 1), NetAddressError);
	EXPECT_THROW(NetEndpoint::resolve("", 1), NetAddressError);
}

TEST(NetMemoryHub, RoutesAmongManySockets) {
	MemoryHub hub;
	auto first = hub.open();
	auto second = hub.open();
	auto third = hub.open();
	const uint8_t fromFirst = 1;
	const uint8_t fromSecond = 2;
	EXPECT_TRUE(first->send(third->localEndpoint(), &fromFirst, 1));
	EXPECT_TRUE(second->send(third->localEndpoint(), &fromSecond, 1));
	EXPECT_EQ(drainFirstBytes(*third), (std::vector<int>{1, 2}));
	const NetEndpoint gone = second->localEndpoint();
	second.reset();
	EXPECT_TRUE(first->send(gone, &fromFirst, 1));
	EXPECT_THROW(first->send(gone, nullptr, 0), std::invalid_argument);
	const std::vector<uint8_t> oversized(kNetMaxDatagram + 1);
	EXPECT_THROW(first->send(gone, oversized.data(), oversized.size()), std::invalid_argument);
}

TEST(NetSimulator, DelaysDeliveryUntilLatencyElapses) {
	MemoryHub hub;
	auto sender = hub.open();
	auto receiver = hub.open();
	NetConditions conditions;
	conditions.latencySeconds = 0.1;
	NetSimulator simulator(*sender, conditions, 1);
	const uint8_t payload = 42;
	simulator.send(receiver->localEndpoint(), &payload, 1);
	simulator.update(0.09);
	EXPECT_TRUE(drainFirstBytes(*receiver).empty());
	simulator.update(0.11);
	EXPECT_EQ(drainFirstBytes(*receiver), std::vector<int>{42});
}

TEST(NetSimulator, SeedReproducesLossDuplicationAndReordering) {
	auto run = [](uint32_t seed) {
		MemoryHub hub;
		auto sender = hub.open();
		auto receiver = hub.open();
		NetConditions conditions;
		conditions.latencySeconds = 0.05;
		conditions.jitterSeconds = 0.05;
		conditions.lossProbability = 0.3;
		conditions.duplicateProbability = 0.1;
		NetSimulator simulator(*sender, conditions, seed);
		for (int i = 0; i < 200; i++) {
			simulator.update(i * 0.005);
			const uint8_t payload = static_cast<uint8_t>(i);
			simulator.send(receiver->localEndpoint(), &payload, 1);
		}
		simulator.update(10.0);
		return drainFirstBytes(*receiver);
	};
	const std::vector<int> arrivals = run(5);
	EXPECT_EQ(arrivals, run(5));
	EXPECT_NE(arrivals, run(6));
	EXPECT_GT(arrivals.size(), 110u);
	EXPECT_LT(arrivals.size(), 200u);
	EXPECT_FALSE(std::is_sorted(arrivals.begin(), arrivals.end()));
	MemoryHub hub;
	auto socket = hub.open();
	NetConditions invalid;
	invalid.lossProbability = 1.5;
	EXPECT_THROW(NetSimulator(*socket, invalid, 1), std::invalid_argument);
}

TEST(NetUdpSocket, DualStackSocketExchangesLoopbackDatagrams) {
	UdpSocket server;
	UdpSocket client("127.0.0.1");
	ASSERT_NE(server.localEndpoint().port, 0);
	const uint8_t request = 9;
	ASSERT_TRUE(
			client.send(NetEndpoint::parse("127.0.0.1", server.localEndpoint().port), &request, 1));
	NetEndpoint from;
	uint8_t buffer[kNetMaxDatagram];
	size_t size = 0;
	bool received = false;
	for (int attempt = 0; attempt < 200 && !received; attempt++) {
		received = server.receive(from, buffer, sizeof(buffer), size);
		if (!received) std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	ASSERT_TRUE(received);
	EXPECT_EQ(size, 1u);
	EXPECT_EQ(buffer[0], 9);
	EXPECT_EQ(from, client.localEndpoint());
	EXPECT_FALSE(server.receive(from, buffer, sizeof(buffer), size));
	EXPECT_THROW(UdpSocket("127.0.0.1", client.localEndpoint().port), NetSocketError);
	EXPECT_THROW(UdpSocket("localhost"), NetAddressError);
}

}  // namespace

TEST(SpscRing, HandsEverythingOverInOrderBetweenThreads) {
	SpscRing<uint64_t> ring(64);
	constexpr uint64_t kCount = 500000;
	std::thread producer([&] {
		for (uint64_t value = 1; value <= kCount;) {
			if (uint64_t* slot = ring.back()) {
				*slot = value++;
				ring.push();
			} else {
				std::this_thread::yield();
			}
		}
	});
	uint64_t mistakes = 0;
	for (uint64_t expected = 1; expected <= kCount;) {
		if (const uint64_t* value = ring.front()) {
			mistakes += *value == expected++ ? 0 : 1;
			ring.pop();
		} else {
			std::this_thread::yield();
		}
	}
	producer.join();
	EXPECT_EQ(mistakes, 0u);
	EXPECT_EQ(ring.front(), nullptr);
	for (int index = 0; index < 64; index++) {
		ASSERT_NE(ring.back(), nullptr);
		ring.push();
	}
	EXPECT_EQ(ring.back(), nullptr);
	EXPECT_THROW(SpscRing<int>(48), std::invalid_argument);
}

TEST(NetThreadedUdpSocket, KeepsABurstThatNobodyReads) {
	ThreadedUdpSocket receiver("127.0.0.1");
	UdpSocket sender("127.0.0.1");
	// More than the system's own buffer of 1 MB holds.
	constexpr uint32_t kCount = 2000;
	uint8_t datagram[kNetMaxDatagram] = {};
	for (uint32_t index = 0; index < kCount; index++) {
		std::memcpy(datagram, &index, sizeof(index));
		ASSERT_TRUE(sender.send(receiver.localEndpoint(), datagram, sizeof(datagram)));
		if (index % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	uint32_t received = 0;
	uint32_t next = 0;
	NetEndpoint from;
	size_t size = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (next < kCount && std::chrono::steady_clock::now() < deadline) {
		if (!receiver.receive(from, datagram, sizeof(datagram), size)) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			continue;
		}
		// Another program may still write to a port that has changed hands.
		if (from != sender.localEndpoint()) continue;
		uint32_t index = 0;
		std::memcpy(&index, datagram, sizeof(index));
		EXPECT_GE(index, next);
		EXPECT_EQ(size, sizeof(datagram));
		next = index + 1;
		received++;
	}
	EXPECT_GE(received, kCount * 99 / 100);
	EXPECT_THROW(receiver.receive(from, datagram, 10, size), std::invalid_argument);
}

TEST(ChildProcess, RunsAProgramAndEndsWithItsOwner) {
	const std::string self = platform::executablePath();
	platform::ChildProcess brief(self, {"--gtest_filter=Nothing \"quoted\" at\\all\\"});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (brief.running() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_FALSE(brief.running());
	EXPECT_THROW(platform::ChildProcess("no/such/program", {}), std::runtime_error);
}
