#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "../src/network/NetErrors.h"
#include "../src/network/session/NetSession.h"
#include "../src/network/socket/MemoryHub.h"
#include "../src/network/socket/NetSimulator.h"

using namespace bird;
using Kind = NetSession::Event::Kind;

namespace {

/** A session on a simulated link, recording everything it reports. */
struct Node {
	Node(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: socket(hub.open()), simulator(*socket, conditions, seed), session(simulator) {
		session.setMessageHandler(
				[this](uint32_t peerId, NetChannel, const uint8_t* data, size_t size) {
					messages.push_back(std::to_string(peerId) + ":" +
									   std::string(reinterpret_cast<const char*>(data), size));
				});
	}

	bool saw(Kind kind, const std::string& text) const {
		for (const NetSession::Event& event : events) {
			if (event.kind == kind && event.text == text) return true;
		}
		return false;
	}

	void send(uint32_t peerId, const std::string& text) {
		session.send(peerId, NetChannel::Reliable, reinterpret_cast<const uint8_t*>(text.data()),
				text.size());
	}

	std::unique_ptr<NetSocket> socket;
	NetSimulator simulator;
	NetSession session;
	std::vector<NetSession::Event> events;
	std::vector<std::string> messages;
};

struct World {
	explicit World(NetConditions conditions = {}) : conditions(conditions) {
		nodes.push_back(std::make_unique<Node>(hub, conditions, 100));
		settings.scene = "levels/arena.scene";
	}

	Node& host() {
		return *nodes[0];
	}

	Node& addClient() {
		nodes.push_back(std::make_unique<Node>(hub, conditions, 100 + nodes.size()));
		return *nodes.back();
	}

	JoinSettings joinSettings(const std::string& name) {
		const std::string text = host().socket->localEndpoint().toString();
		JoinSettings join;
		join.host = text.substr(1, text.find(']') - 1);
		join.port = host().socket->localEndpoint().port;
		join.playerName = name;
		return join;
	}

	Node& join(const std::string& name) {
		Node& client = addClient();
		client.session.join(joinSettings(name));
		return client;
	}

	void run(double seconds, bool realTime = false) {
		for (const double end = now + seconds; now < end; now += 1.0 / 60.0) {
			host().session.setSimulationSeconds(now * 1.0 + 500.0);
			for (auto& node : nodes) {
				node->simulator.update(now);
				node->session.poll(now);
				for (NetSession::Event& event : node->session.takeEvents()) {
					node->events.push_back(event);
				}
			}
			for (auto& node : nodes) node->session.flush(now);
			if (realTime) std::this_thread::sleep_for(std::chrono::milliseconds(3));
		}
	}

	MemoryHub hub;
	NetConditions conditions;
	std::vector<std::unique_ptr<Node>> nodes;
	ServerSettings settings;
	double now = 0.0;
};

std::string temporaryPath(const std::string& name) {
	return (std::filesystem::temp_directory_path() /
			(name + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
			.string();
}

TEST(NetSession, PlayersJoinSeeEachOtherAndTalk) {
	NetConditions rough;
	rough.latencySeconds = 0.05;
	rough.jitterSeconds = 0.02;
	rough.lossProbability = 0.1;
	World world(rough);
	world.host().session.host(world.settings, "Hana");
	Node& ada = world.join("Ada");
	world.run(2.0);
	Node& bo = world.join("Bo");
	world.run(2.0);

	EXPECT_TRUE(ada.saw(Kind::Connected, "levels/arena.scene"));
	EXPECT_TRUE(ada.saw(Kind::PeerJoined, "Bo"));
	EXPECT_TRUE(world.host().saw(Kind::PeerJoined, "Ada"));
	const std::map<uint32_t, std::string> expected = {{0, "Hana"}, {1, "Ada"}, {2, "Bo"}};
	EXPECT_EQ(world.host().session.roster(), expected);
	EXPECT_EQ(ada.session.roster(), expected);
	EXPECT_EQ(bo.session.roster(), expected);
	EXPECT_EQ(bo.session.localPeerId(), 2u);

	ada.send(kHostPeerId, "from ada");
	world.host().send(2, "to bo");
	world.host().send(kHostPeerId, "to myself");
	world.host().send(77, "to nobody");
	world.run(1.0);
	EXPECT_EQ(world.host().messages, (std::vector<std::string>{"0:to myself", "1:from ada"}));
	EXPECT_EQ(bo.messages, std::vector<std::string>{"0:to bo"});
	EXPECT_TRUE(ada.messages.empty());
}

TEST(NetSession, DeparturesReachEveryone) {
	World world;
	world.host().session.host(world.settings);
	Node& ada = world.join("Ada");
	Node& bo = world.join("Bo");
	Node& cy = world.join("Cy");
	world.run(1.0);
	ASSERT_EQ(world.host().session.roster().size(), 4u);
	ada.session.close();
	world.host().session.kick(bo.session.localPeerId(), "cheating");
	world.run(1.0);
	EXPECT_TRUE(world.host().saw(Kind::PeerLeft, "left"));
	EXPECT_TRUE(bo.saw(Kind::Disconnected, "cheating"));
	EXPECT_EQ(bo.session.role(), NetRole::Offline);
	EXPECT_TRUE(cy.saw(Kind::PeerLeft, "left"));
	EXPECT_TRUE(cy.saw(Kind::PeerLeft, "cheating"));
	EXPECT_EQ(cy.session.roster().size(), 2u);
	world.host().session.close();
	world.run(0.5);
	EXPECT_TRUE(cy.saw(Kind::Disconnected, "server closed"));

	// Sessions are reusable: nothing survives from the previous one.
	world.host().session.host(world.settings);
	JoinSettings join = world.joinSettings("Cy");
	join.fingerprint = world.host().session.serverFingerprint();
	cy.session.join(join);
	world.run(1.0);
	EXPECT_TRUE(cy.session.active());
	EXPECT_EQ(cy.session.localPeerId(), 1u);
}

TEST(NetSession, BothSidesNoticeSilence) {
	World world;
	world.settings.timeoutSeconds = 1.0f;
	world.host().session.host(world.settings);
	Node& client = world.addClient();
	JoinSettings join = world.joinSettings("Ada");
	join.timeoutSeconds = 1.0f;
	client.session.join(join);
	world.run(1.0);
	ASSERT_TRUE(client.session.active());
	NetConditions severed;
	severed.lossProbability = 1.0;
	client.simulator.setConditions(severed);
	world.host().simulator.setConditions(severed);
	world.run(2.0);
	EXPECT_TRUE(client.saw(Kind::Disconnected, "timeout"));
	EXPECT_TRUE(world.host().saw(Kind::PeerLost, "timeout")) << "the place is held";
}

TEST(NetSession, RefusesFullServersAndOtherGames) {
	World world;
	world.settings.maxPlayers = 2;	// the host and one guest
	world.settings.gameId = "arena-1";
	world.host().session.host(world.settings);
	auto joinAs = [&](const std::string& name, const std::string& game) -> Node& {
		Node& client = world.addClient();
		JoinSettings join = world.joinSettings(name);
		join.gameId = game;
		client.session.join(join);
		world.run(0.5);
		return client;
	};
	EXPECT_TRUE(joinAs("Old", "arena-0").saw(Kind::Disconnected, "different game version"));
	EXPECT_TRUE(joinAs("Ada", "arena-1").session.active());
	EXPECT_TRUE(joinAs("Late", "arena-1").saw(Kind::Disconnected, "server full"));
	EXPECT_EQ(world.host().session.roster().size(), 2u);
}

TEST(NetSession, ChecksPasswordsWithoutBlocking) {
	World world;
	world.settings.setPassword("secret");
	world.host().session.host(world.settings);
	Node& right = world.addClient();
	Node& wrong = world.addClient();
	JoinSettings join = world.joinSettings("Right");
	join.password = "secret";
	right.session.join(join);
	join.playerName = "Wrong";
	join.password = "guess";
	wrong.session.join(join);
	world.run(5.0, true);
	EXPECT_TRUE(right.session.active());
	EXPECT_TRUE(wrong.saw(Kind::Disconnected, "wrong password"));
}

TEST(NetSession, ClosingDoesNotWaitForAPasswordCheck) {
	using Clock = std::chrono::steady_clock;
	World world;
	world.settings.setPassword("secret");
	const auto hashing = Clock::now();
	EXPECT_TRUE(verifyPassword(world.settings.passwordHash, "secret"));
	const auto oneCheck = Clock::now() - hashing;

	world.host().session.host(world.settings);
	Node& client = world.addClient();
	JoinSettings join = world.joinSettings("Ada");
	join.password = "secret";
	client.session.join(join);
	// Stops in the frame after the login arrived, with the check just begun.
	while (client.session.stats(kHostPeerId) == std::nullopt) world.run(1.0 / 60.0);
	world.run(3.0 / 60.0);
	ASSERT_FALSE(client.session.active());
	const auto closing = Clock::now();
	world.host().session.close();
	EXPECT_LT(Clock::now() - closing, oneCheck / 2);
}

TEST(NetSession, AFailedJoinForgetsThePassword) {
	const std::string password = "tr0ub4dor";  // short enough to live inside std::string
	MemoryHub hub;
	const std::unique_ptr<NetSocket> socket = hub.open();
	alignas(NetSession) unsigned char storage[sizeof(NetSession)] = {};
	const auto holdsPassword = [&] {
		const std::string bytes(reinterpret_cast<const char*>(storage), sizeof(storage));
		return bytes.find(password) != std::string::npos;
	};
	auto* session = new (storage) NetSession(*socket);
	JoinSettings join;
	join.host = "::1";
	join.port = 9;	// nobody answers
	join.password = password;
	join.timeoutSeconds = 1.0f;
	session->join(join);
	session->poll(0.0);
	EXPECT_TRUE(holdsPassword());
	session->poll(2.0);
	EXPECT_EQ(session->role(), NetRole::Offline);
	EXPECT_FALSE(holdsPassword());
	session->~NetSession();
}

TEST(NetSession, PinsTheServerIdentity) {
	const std::string known = temporaryPath("bird_known_");
	World world;
	world.host().session.host(world.settings);
	Node& client = world.addClient();
	JoinSettings join = world.joinSettings("Ada");
	join.knownServersFile = known;
	client.session.join(join);
	world.run(0.5);
	ASSERT_TRUE(client.session.active());
	client.session.close();
	world.host().session.close();
	world.host().session.host(world.settings);	// a new throwaway identity
	Node& returning = world.addClient();
	returning.session.join(join);
	world.run(0.5);
	EXPECT_TRUE(returning.saw(Kind::Disconnected, "server identity changed"));

	// Nor does a search that met an impostor replace what the first visit proved.
	Node& deceived = world.addClient();
	join.fingerprint = world.host().session.serverFingerprint();
	deceived.session.join(join);
	world.run(0.5);
	EXPECT_TRUE(deceived.saw(Kind::Disconnected, "server identity changed"));
	std::ofstream(known, std::ios::trunc) << "address nonsense";
	EXPECT_THROW(KnownServers{known}, NetCryptoError);
	std::filesystem::remove(known);
	std::filesystem::remove(known + ".lock");
}

TEST(KnownServers, CopiesOfAGameShareOneFile) {
	const std::string path = temporaryPath("bird_shared_");
	constexpr int kCopies = 8;
	constexpr int kServers = 5;
	const auto keyOf = [](int number) {
		ServerPublicKey key{};
		key[0] = static_cast<uint8_t>(number + 1);
		return key;
	};
	std::vector<std::unique_ptr<KnownServers>> copies;
	for (int i = 0; i < kCopies; i++) copies.push_back(std::make_unique<KnownServers>(path));
	std::vector<std::string> failures(kCopies);
	std::vector<std::thread> threads;
	for (int copy = 0; copy < kCopies; copy++) {
		threads.emplace_back([&, copy] {
			try {
				for (int server = 0; server < kServers; server++) {
					const int number = copy * kServers + server;
					copies[copy]->remember("host" + std::to_string(number), keyOf(number));
					copies[copy]->remember("common", keyOf(100));
					// A copy that starts meanwhile reads a complete list.
					if (KnownServers(path).find("common") != keyOf(100)) {
						failures[copy] = "a reader missed an entry";
					}
				}
			} catch (const NetCryptoError& error) {
				failures[copy] = error.what();
			}
		});
	}
	for (std::thread& thread : threads) thread.join();
	for (const std::string& failure : failures) EXPECT_EQ(failure, "");
	const KnownServers all(path);
	for (int number = 0; number < kCopies * kServers; number++) {
		EXPECT_EQ(all.find("host" + std::to_string(number)), keyOf(number)) << number;
	}
	std::filesystem::remove(path);
	std::filesystem::remove(path + ".lock");
}

TEST(KnownServers, RefusesAKeyThatContradictsAnotherCopy) {
	const std::string path = temporaryPath("bird_contradiction_");
	ServerPublicKey genuine{};
	ServerPublicKey impostor{};
	impostor[0] = 1;
	KnownServers first(path);
	KnownServers second(path);
	first.remember("host", genuine);
	EXPECT_THROW(second.remember("host", impostor), NetCryptoError);
	EXPECT_THROW(first.remember("host", impostor), NetCryptoError);
	EXPECT_EQ(KnownServers(path).find("host"), genuine);
	std::filesystem::remove(path);
	std::filesystem::remove(path + ".lock");
}

TEST(NetSession, NoServerSlowsTheNextOne) {
	World world;
	world.settings.tickRate = 0.01f;
	world.host().session.host(world.settings);
	Node& ada = world.join("Ada");
	world.run(0.5);
	ASSERT_TRUE(ada.session.active());
	EXPECT_FLOAT_EQ(ada.session.settings().tickRate, 0.01f);
	ada.session.close();
	ada.session.rejoin();
	EXPECT_FLOAT_EQ(ada.session.settings().tickRate, ServerSettings{}.tickRate);
}

TEST(NetSession, AFailingHandlerEndsOnlyItsLink) {
	World world;
	world.host().session.host(world.settings);
	Node& ada = world.join("Ada");
	Node& bo = world.join("Bo");
	world.run(0.5);
	const auto fail = [](uint32_t, NetChannel, const uint8_t*, size_t) {
		throw std::runtime_error("a defect in the game");
	};
	const uint8_t byte = 1;
	world.host().session.setMessageHandler(fail);
	ada.session.send(kHostPeerId, NetChannel::Reliable, &byte, 1);
	world.run(0.5);
	EXPECT_TRUE(ada.saw(Kind::Disconnected, "failed message"));
	EXPECT_TRUE(bo.session.active());
	bo.session.setMessageHandler(fail);
	world.host().session.send(bo.session.localPeerId(), NetChannel::Reliable, &byte, 1);
	world.run(0.5);
	EXPECT_TRUE(bo.saw(Kind::Disconnected, "failed message"));
}

TEST(NetSession, ClientsTrackServerTime) {
	NetConditions conditions;
	conditions.latencySeconds = 0.06;
	conditions.jitterSeconds = 0.03;
	conditions.lossProbability = 0.05;
	World world(conditions);
	world.host().session.host(world.settings);
	Node& client = world.join("Ada");
	world.run(3.0);
	double previous = client.session.serverSeconds();
	for (int i = 0; i < 300; i++) {
		world.run(1.0 / 60.0);
		const double current = client.session.serverSeconds();
		ASSERT_GT(current, previous);
		ASSERT_NEAR(current, world.host().session.serverSeconds(), 0.03);
		previous = current;
	}
}

TEST(NetSession, HandlersMayCloseTheSession) {
	World world;
	world.host().session.host(world.settings);
	Node& client = world.join("Ada");
	world.run(0.5);
	client.session.setMessageHandler(
			[&](uint32_t, NetChannel, const uint8_t*, size_t) { client.session.close(); });
	world.host().send(1, "first");
	world.host().send(1, "second");
	world.run(0.5);
	EXPECT_EQ(client.session.role(), NetRole::Offline);
	EXPECT_TRUE(world.host().saw(Kind::PeerLeft, "left"));
}

TEST(NetSession, RejectsMisuse) {
	NetSession session;
	JoinSettings join;
	EXPECT_THROW(session.join(join), std::invalid_argument);
	join.host = "127.0.0.1";
	join.playerName = "bad\nname";
	EXPECT_THROW(session.join(join), std::invalid_argument);
	join.playerName = "\xC3";  // malformed UTF-8
	EXPECT_THROW(session.join(join), std::invalid_argument);
	join.playerName = "Ada";
	join.fingerprint = "xyz";
	EXPECT_THROW(session.join(join), std::invalid_argument);
	EXPECT_EQ(session.role(), NetRole::Offline);
	ServerSettings settings;
	settings.port = 0;
	settings.bindAddress = "127.0.0.1";
	session.host(settings);
	EXPECT_THROW(session.host(settings), std::logic_error);
	EXPECT_THROW(session.send(0, NetChannel::Reliable, nullptr, 0), std::invalid_argument);
}

TEST(NetSession, WorksOverRealSockets) {
	NetSession host;
	NetSession client;
	ServerSettings settings;
	settings.port = 0;
	host.host(settings);
	JoinSettings join;
	join.host = "localhost";  // exercises DNS on the worker
	join.port = host.localEndpoint().port;
	client.join(join);
	const auto start = std::chrono::steady_clock::now();
	double now = 0.0;
	while (!client.active() && now < 5.0) {
		now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		host.poll(now);
		client.poll(now);
		host.flush(now);
		client.flush(now);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	EXPECT_TRUE(client.active());
	EXPECT_EQ(client.serverFingerprint(), host.serverFingerprint());
}

TEST(ServerSettings, RoundTripsAndHashesPasswords) {
	const ServerSettings settings = ServerSettings::fromJson(
			R"({"name":"Arena","port":9000,"password":"hunter2","dedicated":true,"gameId":"g"})");
	EXPECT_TRUE(verifyPassword(settings.passwordHash, "hunter2"));
	const std::string text = settings.toJson();
	EXPECT_EQ(text.find("hunter2"), std::string::npos);
	const ServerSettings copy = ServerSettings::fromJson(text);
	EXPECT_EQ(copy.passwordHash, settings.passwordHash);
	EXPECT_EQ(copy.port, 9000);
	EXPECT_TRUE(copy.dedicated);
	EXPECT_EQ(copy.gameId, "g");
	for (const char* invalid :
			{"[]", "{", R"({"port":0})", R"({"port":1.5})", R"({"port":"1"})", R"({"tickRate":0})",
					R"({"maxPlayers":0})", R"({"dedicated":1})", R"({"timeoutSeconds":0})"}) {
		EXPECT_THROW(ServerSettings::fromJson(invalid), std::invalid_argument) << invalid;
	}
	EXPECT_THROW(ServerSettings::loadFile("/nonexistent/server.json"), std::runtime_error);
}

}  // namespace
