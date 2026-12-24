#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "network/MemoryTransport.h"
#include "network/NetBuffer.h"
#include "network/NetProtocol.h"
#include "network/NetServer.h"
#include "network/ServerSettings.h"
#include "network/SocketTransport.h"

namespace bird {
namespace {

float rotationDot(const Quaternion& a, const Quaternion& b) {
	return std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
}

TEST(NetworkProtocol, InputRoundTrip) {
	PeerInput input;
	input.tick = 1200;
	input.sequence = 9;
	input.moveX = -1.0f;
	input.moveY = 0.5f;
	input.moveZ = 1.0f;
	input.yaw = 1.25f;
	input.pitch = -0.4f;
	input.buttons = 0x000000a5u;
	const std::vector<uint8_t> bytes = encodeInputPacket(input);
	PeerInput decoded;
	ASSERT_TRUE(decodeInputPacket(bytes.data(), bytes.size(), decoded));
	EXPECT_EQ(decoded.tick, input.tick);
	EXPECT_EQ(decoded.sequence, input.sequence);
	EXPECT_NEAR(decoded.moveX, input.moveX, 1.0e-4f);
	EXPECT_NEAR(decoded.moveY, input.moveY, 1.0e-4f);
	EXPECT_NEAR(decoded.moveZ, input.moveZ, 1.0e-4f);
	EXPECT_NEAR(decoded.yaw, input.yaw, 1.0e-3f);
	EXPECT_NEAR(decoded.pitch, input.pitch, 1.0e-3f);
	EXPECT_EQ(decoded.buttons, input.buttons);
	EXPECT_FALSE(decodeInputPacket(nullptr, 0, decoded));
}

TEST(NetworkProtocol, InputRejectsNonFinite) {
	PeerInput input;
	input.moveX = std::nanf("");
	EXPECT_THROW(encodeInputPacket(input), std::invalid_argument);
}

TEST(NetworkProtocol, SnapshotRoundTrip) {
	SnapshotPacket packet;
	packet.tick = 40;
	packet.sequence = 3;
	SnapshotActor still;
	still.netId = 7;
	still.position = Vector3(10.0f, -2.5f, 0.25f);
	still.rotation = glm::angleAxis(1.5707963f, Vector3(0.0f, 1.0f, 0.0f));
	SnapshotActor moving;
	moving.netId = 8;
	moving.position = Vector3(-4.0f, 1.0f, 6.0f);
	moving.rotation = Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
	moving.hasVelocity = true;
	moving.velocity = Vector3(0.0f, 3.0f, -1.0f);
	packet.actors.push_back(still);
	packet.actors.push_back(moving);

	const std::vector<uint8_t> bytes = encodeSnapshotPacket(packet);
	SnapshotPacket decoded;
	ASSERT_TRUE(decodeSnapshotPacket(bytes.data(), bytes.size(), decoded));
	ASSERT_EQ(decoded.actors.size(), 2u);
	EXPECT_EQ(decoded.tick, 40u);
	EXPECT_EQ(decoded.actors[0].netId, 7u);
	EXPECT_FALSE(decoded.actors[0].hasVelocity);
	EXPECT_NEAR(decoded.actors[0].position.x, 10.0f, 1.0e-5f);
	EXPECT_GT(rotationDot(decoded.actors[0].rotation, still.rotation), 0.999f);
	EXPECT_TRUE(decoded.actors[1].hasVelocity);
	EXPECT_NEAR(decoded.actors[1].velocity.y, 3.0f, 1.0e-5f);
	EXPECT_GT(rotationDot(decoded.actors[1].rotation, moving.rotation), 0.999f);

	std::vector<uint8_t> truncated = bytes;
	truncated.pop_back();
	EXPECT_FALSE(decodeSnapshotPacket(truncated.data(), truncated.size(), decoded));
	std::vector<uint8_t> extra = bytes;
	extra.push_back(0);
	EXPECT_FALSE(decodeSnapshotPacket(extra.data(), extra.size(), decoded));
}

TEST(NetworkProtocol, PingRejectsWrongKind) {
	PingPacket ping;
	ping.sequence = 4;
	ping.tick = 15;
	ping.token[0] = 0x11;
	ping.token[15] = 0x22;
	const std::vector<uint8_t> bytes = encodePingPacket(ping);
	PingPacket decoded;
	ASSERT_TRUE(decodePingPacket(bytes.data(), bytes.size(), decoded));
	EXPECT_EQ(decoded.sequence, 4);
	EXPECT_EQ(decoded.token[15], 0x22);
	EXPECT_FALSE(decodePongPacket(bytes.data(), bytes.size(), decoded));
	const std::vector<uint8_t> pong = encodePongPacket(ping);
	ASSERT_TRUE(decodePongPacket(pong.data(), pong.size(), decoded));
	EXPECT_EQ(decoded.tick, 15u);
}

TEST(NetworkProtocol, HelloWelcomeAndDisconnect) {
	HelloMessage hello;
	hello.playerName = "ada";
	hello.password = "secret";
	const std::vector<uint8_t> helloBytes = encodeHelloBody(hello);
	HelloMessage helloOut;
	ASSERT_TRUE(decodeHelloBody(helloBytes.data(), helloBytes.size(), helloOut));
	EXPECT_EQ(helloOut.playerName, "ada");
	EXPECT_EQ(helloOut.password, "secret");

	WelcomeMessage welcome;
	welcome.peerId = 3;
	welcome.token[1] = 9;
	welcome.serverTick = 100;
	welcome.interpolationDelay = 0.1f;
	welcome.scenePath = "levels/main.scene";
	const std::vector<uint8_t> welcomeBytes = encodeWelcomeBody(welcome);
	WelcomeMessage welcomeOut;
	ASSERT_TRUE(decodeWelcomeBody(welcomeBytes.data(), welcomeBytes.size(), welcomeOut));
	EXPECT_EQ(welcomeOut.peerId, 3u);
	EXPECT_EQ(welcomeOut.token[1], 9);
	EXPECT_EQ(welcomeOut.scenePath, "levels/main.scene");
	EXPECT_NEAR(welcomeOut.interpolationDelay, 0.1f, 1.0e-6f);

	welcome.interpolationDelay = -1.0f;
	EXPECT_THROW(encodeWelcomeBody(welcome), std::invalid_argument);

	const std::vector<uint8_t> reasonBytes = encodeDisconnectBody("full");
	std::string reason;
	ASSERT_TRUE(decodeDisconnectBody(reasonBytes.data(), reasonBytes.size(), reason));
	EXPECT_EQ(reason, "full");
}

TEST(NetworkProtocol, TcpFramerPartialReadsAndTwoFrames) {
	HelloMessage hello;
	hello.playerName = "bea";
	const std::vector<uint8_t> body = encodeHelloBody(hello);
	const std::vector<uint8_t> frame =
		encodeTcpFrame(TcpMessageType::Hello, body.data(), body.size());
	const std::vector<uint8_t> second = encodeTcpFrame(TcpMessageType::Disconnect, nullptr, 0);

	TcpFramer framer;
	framer.push(frame.data(), frame.size() - 1);
	TcpFrame out;
	EXPECT_FALSE(framer.next(out));
	std::vector<uint8_t> rest;
	rest.push_back(frame.back());
	rest.insert(rest.end(), second.begin(), second.end());
	framer.push(rest.data(), rest.size());
	ASSERT_TRUE(framer.next(out));
	EXPECT_EQ(out.type, TcpMessageType::Hello);
	HelloMessage decoded;
	ASSERT_TRUE(decodeHelloBody(out.body.data(), out.body.size(), decoded));
	EXPECT_EQ(decoded.playerName, "bea");
	ASSERT_TRUE(framer.next(out));
	EXPECT_EQ(out.type, TcpMessageType::Disconnect);
	EXPECT_TRUE(out.body.empty());
	EXPECT_FALSE(framer.next(out));
}

TEST(NetworkProtocol, TcpFramerRejectsIllegalLength) {
	uint8_t huge[4] = {0xff, 0xff, 0x3f, 0x00};	// length = 4194303 > max
	TcpFramer framer;
	framer.push(huge, 4);
	TcpFrame out;
	EXPECT_FALSE(framer.next(out));
	EXPECT_TRUE(framer.failed());
	uint8_t extra = 1;
	framer.push(&extra, 1);
	EXPECT_FALSE(framer.next(out));
	framer.reset();
	uint8_t zero[4] = {};
	framer.push(zero, 4);
	EXPECT_FALSE(framer.next(out));
	EXPECT_TRUE(framer.failed());
}

TEST(MemoryTransport, UdpLossAndReorder) {
	MemoryTransport server("server");
	MemoryTransport client("client");
	client.pairWith(server);
	server.setIncomingUdpDropEvery(2);
	const uint8_t first[] = {1};
	const uint8_t second[] = {2};
	const uint8_t third[] = {3};
	const uint8_t fourth[] = {4};
	client.sendUdp(client.remoteAddress(), first, 1);
	client.sendUdp(client.remoteAddress(), second, 1);
	client.sendUdp(client.remoteAddress(), third, 1);
	client.sendUdp(client.remoteAddress(), fourth, 1);
	server.poll();
	const std::vector<InboundUdp> kept = server.takeUdp();
	ASSERT_EQ(kept.size(), 2u);
	EXPECT_EQ(kept[0].bytes[0], 1);
	EXPECT_EQ(kept[1].bytes[0], 3);

	MemoryTransport left("left");
	MemoryTransport right("right");
	left.pairWith(right);
	right.setIncomingUdpReorder(true);
	const uint8_t a[] = {'A'};
	const uint8_t b[] = {'B'};
	left.sendUdp(left.remoteAddress(), a, 1);
	left.sendUdp(left.remoteAddress(), b, 1);
	right.poll();
	const std::vector<InboundUdp> swapped = right.takeUdp();
	ASSERT_EQ(swapped.size(), 2u);
	EXPECT_EQ(swapped[0].bytes[0], 'B');
	EXPECT_EQ(swapped[1].bytes[0], 'A');
}

TEST(MemoryTransport, TcpArrivesInChunksAndCloseNotifies) {
	MemoryTransport server("server");
	MemoryTransport client("client");
	client.pairWith(server);
	server.setIncomingTcpChunk(100);
	const std::string payload(250, 'x');
	client.sendTcp(1, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
	std::string received;
	for (int i = 0; i < 3; i++) {
		server.poll();
		for (const InboundTcp& chunk : server.takeTcp()) {
			received.append(chunk.bytes.begin(), chunk.bytes.end());
		}
	}
	EXPECT_EQ(received, payload);

	server.poll();
	ASSERT_FALSE(server.takePeerEvents().empty());
	client.close();
	const std::vector<PeerEvent> events = server.takePeerEvents();
	ASSERT_FALSE(events.empty());
	EXPECT_EQ(events.back().kind, PeerEvent::Kind::Disconnected);
}

TEST(SocketTransport, LoopbackTcpFrameAndUdpPing) {
	SocketTransport server;
	server.listen("127.0.0.1", 0);
	EXPECT_NE(server.boundTcpPort(), 0);
	EXPECT_EQ(server.boundTcpPort(), server.boundUdpPort());

	SocketTransport client;
	client.connect("127.0.0.1", server.boundTcpPort());

	uint32_t clientPeer = 0;
	uint32_t serverPeer = 0;
	for (int attempt = 0; attempt < 200 && (clientPeer == 0 || serverPeer == 0); attempt++) {
		client.poll();
		server.poll();
		for (const PeerEvent& event : client.takePeerEvents()) {
			if (event.kind == PeerEvent::Kind::Connected) clientPeer = event.peerId;
		}
		for (const PeerEvent& event : server.takePeerEvents()) {
			if (event.kind == PeerEvent::Kind::Accepted) serverPeer = event.peerId;
		}
		if (client.isConnected() && clientPeer == 0) clientPeer = 1;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	ASSERT_NE(clientPeer, 0u);
	ASSERT_NE(serverPeer, 0u);

	HelloMessage hello;
	hello.playerName = "ada";
	hello.password = "secret";
	const std::vector<uint8_t> body = encodeHelloBody(hello);
	const std::vector<uint8_t> frame =
		encodeTcpFrame(TcpMessageType::Hello, body.data(), body.size());
	client.sendTcp(clientPeer, frame.data(), frame.size());

	TcpFramer framer;
	bool gotFrame = false;
	HelloMessage decoded;
	for (int attempt = 0; attempt < 100 && !gotFrame; attempt++) {
		server.poll();
		for (const InboundTcp& chunk : server.takeTcp()) {
			framer.push(chunk.bytes.data(), chunk.bytes.size());
		}
		TcpFrame incoming;
		if (framer.next(incoming)) {
			gotFrame = true;
			ASSERT_EQ(incoming.type, TcpMessageType::Hello);
			ASSERT_TRUE(decodeHelloBody(incoming.body.data(), incoming.body.size(), decoded));
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	ASSERT_TRUE(gotFrame);
	EXPECT_EQ(decoded.playerName, "ada");
	EXPECT_EQ(decoded.password, "secret");

	PingPacket ping;
	ping.sequence = 7;
	ping.tick = 99;
	ping.token[0] = 0xab;
	const std::vector<uint8_t> datagram = encodePingPacket(ping);
	NetAddress destination;
	destination.host = "127.0.0.1";
	destination.port = server.boundUdpPort();
	client.sendUdp(destination, datagram.data(), datagram.size());

	bool gotPing = false;
	for (int attempt = 0; attempt < 100 && !gotPing; attempt++) {
		server.poll();
		for (const InboundUdp& packet : server.takeUdp()) {
			PingPacket incoming;
			ASSERT_TRUE(decodePingPacket(packet.bytes.data(), packet.bytes.size(), incoming));
			EXPECT_EQ(incoming.sequence, 7);
			EXPECT_EQ(incoming.tick, 99u);
			EXPECT_EQ(incoming.token[0], 0xab);
			EXPECT_EQ(packet.from.host, "127.0.0.1");
			gotPing = true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	EXPECT_TRUE(gotPing);
}

TEST(ServerSettings, JsonRoundTripAndRejection) {
	ServerSettings settings;
	settings.name = "Dawn";
	settings.bindAddress = "127.0.0.1";
	settings.port = 27015;
	settings.maxPlayers = 4;
	settings.tickRate = 20.0f;
	settings.scene = "levels/main.scene";
	settings.password = "secret";
	settings.timeoutSeconds = 8.0f;
	settings.interpolationDelay = 0.12f;
	const ServerSettings loaded = ServerSettings::fromJson(settings.toJson());
	EXPECT_EQ(loaded.name, "Dawn");
	EXPECT_EQ(loaded.port, 27015);
	EXPECT_EQ(loaded.maxPlayers, 4);
	EXPECT_NEAR(loaded.tickRate, 20.0f, 1.0e-4f);
	EXPECT_EQ(loaded.scene, "levels/main.scene");
	EXPECT_EQ(loaded.password, "secret");
	EXPECT_THROW(ServerSettings::fromJson("{\"port\":0}"), std::invalid_argument);
	EXPECT_THROW(ServerSettings::fromJson("{\"tickRate\":0}"), std::invalid_argument);
	EXPECT_THROW(ServerSettings::fromJson("{\"name\":1}"), std::invalid_argument);
	EXPECT_THROW(ServerSettings::fromJson("{"), std::invalid_argument);

	const std::string path = "/tmp/bird-server-settings-test.json";
	settings.saveFile(path);
	const ServerSettings fromDisk = ServerSettings::loadFile(path);
	std::remove(path.c_str());
	EXPECT_EQ(fromDisk.password, "secret");
	EXPECT_EQ(fromDisk.bindAddress, "127.0.0.1");
}

TEST(NetServer, MemoryHandshakePingAndTimeout) {
	MemoryTransport hostPipe("host");
	MemoryTransport clientPipe("client");
	clientPipe.pairWith(hostPipe);
	NetServer host(hostPipe);
	ServerSettings settings;
	settings.scene = "levels/main.scene";
	settings.tickRate = 30.0f;
	settings.timeoutSeconds = 0.1f;
	settings.interpolationDelay = 0.1f;
	host.host(settings);
	NetServer client(clientPipe);
	client.connect(clientPipe.remoteAddress().host, clientPipe.remoteAddress().port, "ada", "");

	client.poll(0.0);
	host.poll(0.0);
	client.poll(0.05);
	host.poll(0.05);
	client.poll(0.12);

	EXPECT_EQ(client.localPeerId(), 1u);
	EXPECT_EQ(client.scenePath(), "levels/main.scene");
	EXPECT_EQ(host.peers().size(), 1u);
	EXPECT_NEAR(client.smoothedRtt(), 0.07f, 1.0e-4f);
	bool joined = false;
	bool welcomed = false;
	for (const NetServer::Notice& notice : host.takeNotices()) {
		if (notice.kind == NetServer::Notice::Kind::PeerJoined && notice.text == "ada") joined = true;
	}
	for (const NetServer::Notice& notice : client.takeNotices()) {
		if (notice.kind == NetServer::Notice::Kind::Welcomed) welcomed = true;
	}
	EXPECT_TRUE(joined);
	EXPECT_TRUE(welcomed);

	host.poll(0.05);
	host.poll(1.0);
	EXPECT_EQ(host.serverTick(), 9u);
	host.poll(0.30);
	bool left = false;
	for (const NetServer::Notice& notice : host.takeNotices()) {
		if (notice.kind == NetServer::Notice::Kind::PeerLeft) left = true;
	}
	EXPECT_TRUE(left);
	EXPECT_TRUE(host.peers().empty());
}

TEST(NetServer, RejectsWrongPassword) {
	MemoryTransport hostPipe("host");
	MemoryTransport clientPipe("client");
	clientPipe.pairWith(hostPipe);
	NetServer host(hostPipe);
	ServerSettings settings;
	settings.password = "secret";
	settings.timeoutSeconds = 10.0f;
	host.host(settings);
	NetServer client(clientPipe);
	client.connect(clientPipe.remoteAddress().host, clientPipe.remoteAddress().port, "ada", "nope");
	client.poll(0.0);
	host.poll(0.0);
	client.poll(0.0);
	bool failed = false;
	for (const NetServer::Notice& notice : client.takeNotices()) {
		if (notice.kind == NetServer::Notice::Kind::Failed && notice.text == "password") failed = true;
	}
	EXPECT_TRUE(failed);
	EXPECT_TRUE(host.peers().empty());
}

TEST(NetServer, SocketHandshake) {
	NetServer host;
	ServerSettings settings;
	settings.bindAddress = "127.0.0.1";
	settings.port = 0;
	settings.scene = "levels/main.scene";
	settings.password = "secret";
	host.host(settings);
	ASSERT_NE(host.settings().port, 0);

	NetServer client;
	client.connect("127.0.0.1", host.settings().port, "ada", "secret");
	bool welcomed = false;
	for (int attempt = 0; attempt < 200 && !welcomed; attempt++) {
		const double now = attempt * 0.01;
		client.poll(now);
		host.poll(now);
		for (const NetServer::Notice& notice : client.takeNotices()) {
			if (notice.kind == NetServer::Notice::Kind::Welcomed) welcomed = true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_TRUE(welcomed);
	EXPECT_EQ(client.scenePath(), "levels/main.scene");
	EXPECT_EQ(host.peers().size(), 1u);
}

}  // namespace
}  // namespace bird
