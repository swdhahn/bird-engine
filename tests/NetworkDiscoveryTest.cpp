#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "network/discovery/DirectoryProtocol.h"
#include "network/discovery/LocalNetworks.h"
#include "network/discovery/ServerAnnouncer.h"
#include "network/discovery/ServerBrowser.h"
#include "network/discovery/ServerDirectory.h"
#include "network/discovery/ServerQuery.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "network/socket/UdpSocket.h"
#include "network/wire/NetBuffer.h"

using namespace bird;

namespace {

constexpr double kFrame = 1.0 / 60.0;
constexpr NetConditions kBadLink{0.04, 0.01, 0.05, 0.02};

ServerSettings publicServer(const std::string& name) {
	ServerSettings settings;
	settings.name = name;
	settings.scene = "arena";
	settings.gameId = "game-1";
	settings.publicListing = true;
	settings.dedicated = true;
	return settings;
}

std::string textOf(const NetEndpoint& endpoint) {
	return endpoint.toString();
}

/** A socket that counts what it sends, and degrades it on request. */
struct Plug {
	Plug(std::unique_ptr<NetSocket> opened, const NetConditions& conditions, uint32_t seed)
		: socket(std::move(opened)), simulator(*socket, conditions, seed) {}
	std::unique_ptr<NetSocket> socket;
	NetSimulator simulator;
};

/** A game server together with its link to the list service. */
struct Server {
	Server(MemoryHub& hub, const ServerSettings& settings, uint32_t seed)
		: game(hub.open(), kBadLink, seed),
		  link(hub.openBeside(*game.socket), kBadLink, seed + 1),
		  session(game.simulator),
		  announcer(session, &link.simulator) {
		session.host(settings);
	}
	Plug game;
	Plug link;
	NetSession session;
	ServerAnnouncer announcer;
	/** Off, as when a router blocks the port of the game. */
	bool reachable = true;
};

class NetDiscovery : public ::testing::Test {
   protected:
	void openDirectory() {
		directoryPlug = std::make_unique<Plug>(hub.open(), kBadLink, 91);
		questionPlug = std::make_unique<Plug>(hub.open(), kBadLink, 92);
		directory = std::make_unique<ServerDirectory>(
				ServerSettings(), directoryPlug->simulator, questionPlug->simulator);
	}
	Server& addServer(ServerSettings settings) {
		if (directory) settings.directory = textOf(directory->localEndpoint());
		servers.push_back(std::make_unique<Server>(
				hub, settings, static_cast<uint32_t>(10 * servers.size() + 1)));
		return *servers.back();
	}
	ServerBrowser& search(ServerSearch wanted, std::vector<NetEndpoint> nearby = {}) {
		if (directory) wanted.directory = textOf(directory->localEndpoint());
		browser.reset();
		browserPlug = std::make_unique<Plug>(hub.open(), kBadLink, 93);
		browserLink = std::make_unique<Plug>(hub.open(), kBadLink, 94);
		browser = std::make_unique<ServerBrowser>(
				wanted, browserPlug->simulator, browserLink->simulator, std::move(nearby));
		return *browser;
	}
	static ServerSearch forGame(const std::string& gameId = "game-1") {
		ServerSearch wanted;
		wanted.gameId = gameId;
		return wanted;
	}
	void run(double seconds) {
		for (const double end = now + seconds; now < end; now += kFrame) {
			for (Plug* plug : {directoryPlug.get(), questionPlug.get(), browserPlug.get(),
						 browserLink.get()}) {
				if (plug != nullptr) plug->simulator.update(now);
			}
			for (auto& server : servers) {
				server->link.simulator.update(now);
				if (server->reachable) {
					server->game.simulator.update(now);
					server->session.poll(now);
					server->session.flush(now);
				}
				server->announcer.update(now);
			}
			if (directory) directory->update(now);
			if (browser) browser->update(now);
		}
	}

	MemoryHub hub;
	std::unique_ptr<Plug> directoryPlug, questionPlug, browserPlug, browserLink;
	std::unique_ptr<ServerDirectory> directory;
	std::vector<std::unique_ptr<Server>> servers;
	std::unique_ptr<ServerBrowser> browser;
	double now = 1000.0;
};

}  // namespace

TEST(NetQuery, AnswersAreSignedAndNeverLargerThanQuestions) {
	const ServerIdentity identity = ServerIdentity::generate();
	query::Question question;
	randomBytes(question.id.data(), question.id.size());
	question.gameId = std::string(query::kMaxTextBytes, 'g');
	const auto asked = query::writeQuestion(question);
	EXPECT_EQ(asked.size(), query::kQuestionBytes);
	ASSERT_TRUE(query::readQuestion(asked.data(), asked.size()));
	EXPECT_EQ(query::readQuestion(asked.data(), asked.size())->gameId, question.gameId);
	EXPECT_FALSE(query::readQuestion(asked.data(), asked.size() - 1)) << "no padding, no answer";

	query::ServerInfo info;
	info.name = std::string(query::kMaxTextBytes, 'n');
	info.level = std::string(query::kMaxTextBytes, 'l');
	info.gameId = question.gameId;
	info.players = 3;
	info.maxPlayers = 65535;
	info.passwordRequired = true;
	const auto answered = query::writeAnswer(question.id, info, identity);
	EXPECT_LT(answered.size(), asked.size());
	const auto answer = query::readAnswer(answered.data(), answered.size());
	ASSERT_TRUE(answer);
	EXPECT_EQ(answer->id, question.id);
	EXPECT_EQ(answer->key, identity.publicKey());
	EXPECT_EQ(answer->info.level, info.level);
	EXPECT_EQ(answer->info.maxPlayers, 65535);
	EXPECT_TRUE(answer->info.passwordRequired);
	for (size_t byte = 0; byte < answered.size(); byte++) {
		std::vector<uint8_t> altered = answered;
		altered[byte] ^= 1;
		EXPECT_FALSE(query::readAnswer(altered.data(), altered.size())) << byte;
		EXPECT_FALSE(query::readAnswer(answered.data(), byte)) << byte;
	}
	info.name += "n";
	EXPECT_THROW(query::writeAnswer(question.id, info, identity), std::invalid_argument);
}

TEST_F(NetDiscovery, OnlyWillingServersOfTheSameGameAnswer) {
	Server& arena = addServer(publicServer("Arena"));
	ServerSettings silent = publicServer("Silent");
	silent.publicListing = false;
	ServerSettings foreign = publicServer("Foreign");
	foreign.gameId = "game-2";
	std::vector<NetEndpoint> nearby;
	for (const Server* server : {&arena, &addServer(silent), &addServer(foreign)}) {
		nearby.push_back(server->session.localEndpoint());
	}
	ServerBrowser& found = search(forGame(), nearby);
	run(1.9);
	EXPECT_FALSE(found.finished());
	run(0.3);
	EXPECT_TRUE(found.finished());
	EXPECT_EQ(found.problem(), "");
	ASSERT_EQ(found.servers().size(), 1u);
	const ServerListing& listing = found.servers()[0];
	EXPECT_EQ(listing.info.name, "Arena");
	EXPECT_EQ(listing.info.level, "arena");
	EXPECT_EQ(listing.endpoint, arena.session.localEndpoint());
	EXPECT_EQ(toFingerprint(listing.key), arena.session.serverFingerprint());
	EXPECT_TRUE(listing.nearby);
	EXPECT_GT(listing.delaySeconds, 0.05);
	EXPECT_LT(listing.delaySeconds, 0.15);

	ServerSettings contradictory = publicServer("x");
	contradictory.publicListing = false;
	contradictory.directory = "list.example";
	Plug plug(hub.open(), {}, 1);
	NetSession session(plug.simulator);
	EXPECT_THROW(session.host(contradictory), std::invalid_argument);
	ServerSettings unnamed = publicServer("");
	EXPECT_THROW(session.host(unnamed), std::invalid_argument);
}

TEST_F(NetDiscovery, AFloodOfQuestionsMeetsALimit) {
	Server& server = addServer(publicServer("Arena"));
	auto asker = hub.open();
	const auto question = query::writeQuestion({{}, "game-1"});
	for (int count = 0; count < 5000; count++) {
		asker->send(server.session.localEndpoint(), question.data(), question.size());
	}
	run(0.5);
	uint8_t buffer[kNetMaxDatagram];
	NetEndpoint from;
	size_t size = 0;
	int answers = 0;
	while (asker->receive(from, buffer, sizeof(buffer), size)) answers++;
	EXPECT_GT(answers, 50);
	EXPECT_LE(answers, 160);
}

TEST_F(NetDiscovery, TheServiceListsWhoeverCanBeReached) {
	openDirectory();
	Server& arena = addServer(publicServer("Arena"));
	Server& blocked = addServer(publicServer("Blocked"));
	blocked.reachable = false;
	ServerSettings other = publicServer("Other");
	other.gameId = "game-2";
	addServer(other);
	run(10.0);
	EXPECT_TRUE(arena.announcer.listed());
	EXPECT_FALSE(blocked.announcer.listed());
	EXPECT_EQ(directory->count(), 2u);

	ServerBrowser& found = search(forGame());
	run(4.0);
	EXPECT_TRUE(found.finished());
	EXPECT_EQ(found.problem(), "");
	ASSERT_EQ(found.servers().size(), 1u);
	EXPECT_EQ(found.servers()[0].info.name, "Arena");
	EXPECT_FALSE(found.servers()[0].nearby);
	EXPECT_EQ(toFingerprint(found.servers()[0].key), arena.session.serverFingerprint());

	// Once the router permits, the next question succeeds.
	blocked.reachable = true;
	run(35.0);
	EXPECT_TRUE(blocked.announcer.listed());
	// A server that stops leaves the list; one that falls silent, a little later.
	arena.session.close();
	run(1.5);
	EXPECT_EQ(directory->count(), 2u);
	blocked.reachable = false;
	run(40.0);
	EXPECT_EQ(directory->count(), 1u);
}

TEST_F(NetDiscovery, AServerFoundTwiceAppearsOnce) {
	openDirectory();
	Server& arena = addServer(publicServer("Arena"));
	run(3.0);
	ServerBrowser& found = search(forGame(), {arena.session.localEndpoint()});
	run(4.0);
	ASSERT_EQ(found.servers().size(), 1u);
	EXPECT_TRUE(found.servers()[0].nearby);
}

TEST_F(NetDiscovery, TheAnnouncerReturnsAfterARestartOfTheService) {
	openDirectory();
	Server& arena = addServer(publicServer("Arena"));
	run(3.0);
	ASSERT_TRUE(arena.announcer.listed());
	directory.reset();
	run(15.0);
	EXPECT_FALSE(arena.announcer.listed());
	directory = std::make_unique<ServerDirectory>(
			ServerSettings(), directoryPlug->simulator, questionPlug->simulator);
	run(20.0);
	EXPECT_TRUE(arena.announcer.listed());
}

TEST_F(NetDiscovery, ASilentServiceIsReported) {
	openDirectory();
	const std::string address = textOf(directory->localEndpoint());
	directory.reset();
	ServerSearch wanted = forGame();
	wanted.directory = address;
	ServerBrowser& found = search(wanted);
	run(6.5);
	EXPECT_TRUE(found.finished());
	EXPECT_EQ(found.problem(), "timeout");
	wanted.seconds = 0.0;
	EXPECT_THROW(search(wanted), std::invalid_argument);
}

TEST_F(NetDiscovery, NobodyListsAnother) {
	openDirectory();
	Server& victim = addServer(publicServer("Victim"));
	run(3.0);
	ASSERT_EQ(directory->count(), 1u);

	/** Connects from its own address and sends one message. */
	const auto visit = [&](const std::vector<uint8_t>& message, NetSocket& socket,
							   std::string& ending) {
		NetSession session(socket);
		JoinSettings join;
		join.host = textOf(directory->localEndpoint());
		join.host = join.host.substr(1, join.host.find(']') - 1);
		join.port = directory->localEndpoint().port;
		join.gameId = directory::kGameId;
		join.identityProvider.clear();
		session.join(join);
		for (int frame = 0; frame < 600; frame++) {
			run(kFrame);
			session.poll(now);
			for (const auto& event : session.takeEvents()) {
				if (event.kind == NetSession::Event::Kind::Connected) {
					EXPECT_EQ(session.roster().size(), 1u) << "visitors do not see one another";
					session.send(kHostPeerId, NetChannel::Reliable, message.data(), message.size());
				} else if (event.kind == NetSession::Event::Kind::Disconnected) {
					ending = event.text;
					return;
				} else {
					ADD_FAILURE() << "learned of another visitor: " << event.text;
				}
			}
			session.flush(now);
		}
	};
	const auto announcement = [&](uint16_t port, const ServerPublicKey& key) {
		ByteWriter message;
		message.u8(static_cast<uint8_t>(directory::Message::Announce));
		message.u16(port);
		message.bytes(key.data(), key.size());
		message.str16("game-1");
		return message.data();
	};
	// The victim's key and port, but the impostor's address, where nobody answers.
	const ServerPublicKey key = parseFingerprint(victim.session.serverFingerprint());
	auto socket = hub.open();
	std::string ending;
	visit(announcement(victim.session.localEndpoint().port, key), *socket, ending);
	EXPECT_EQ(ending, "");
	EXPECT_EQ(directory->count(), 1u);

	// A real server at that address, announced under a key it does not have.
	Server& real = addServer([] {
		ServerSettings settings = publicServer("Real");
		return settings;
	}());
	run(3.0);
	ASSERT_EQ(directory->count(), 2u);
	auto beside = hub.openBeside(*real.game.socket);
	visit(announcement(real.session.localEndpoint().port, key), *beside, ending);
	EXPECT_EQ(directory->count(), 2u);

	// Nonsense ends the visit.
	for (const std::vector<uint8_t>& message : {std::vector<uint8_t>{9}, std::vector<uint8_t>{1, 0},
				 std::vector<uint8_t>{2, 9, 9}, announcement(0, key)}) {
		auto stranger = hub.open();
		ending.clear();
		visit(message, *stranger, ending);
		EXPECT_EQ(ending, "invalid request");
	}
}

TEST_F(NetDiscovery, HostilePacketsAreIgnored) {
	Server& server = addServer(publicServer("Arena"));
	ServerBrowser& found = search(forGame(), {server.session.localEndpoint()});
	auto stranger = hub.open();
	std::mt19937 random(7);
	for (int round = 0; round < 2000; round++) {
		std::vector<uint8_t> bytes(1 + random() % 600);
		for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
		bytes[0] = static_cast<uint8_t>(7 + round % 2);
		if (bytes.size() > 1) bytes[1] = 1;
		stranger->send(server.session.localEndpoint(), bytes.data(), bytes.size());
		stranger->send(browserPlug->socket->localEndpoint(), bytes.data(), bytes.size());
	}
	run(2.5);
	ASSERT_EQ(found.servers().size(), 1u);
	EXPECT_EQ(found.servers()[0].info.name, "Arena");
}

/** Real sockets, on this computer and its networks. */
TEST(NetDiscoverySockets, ABroadcastFindsAServerOnThisComputer) {
	const std::vector<NetEndpoint> networks = localNetworks(5);
	ASSERT_FALSE(networks.empty());
	for (const NetEndpoint& network : networks) {
		EXPECT_TRUE(network.isIPv4());
		EXPECT_EQ(network.port, 5);
	}
	ServerSettings settings = publicServer("Real");
	settings.port = 0;
	settings.bindAddress = "127.0.0.1";
	NetSession server;
	server.host(settings);
	ServerSearch wanted;
	wanted.gameId = "game-1";
	wanted.nearbyPort = server.localEndpoint().port;
	wanted.seconds = 1.0;
	ServerBrowser browser(wanted);
	const auto start = std::chrono::steady_clock::now();
	while (!browser.finished()) {
		const double now =
				std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		ASSERT_LT(now, 5.0);
		server.poll(now);
		server.flush(now);
		browser.update(now);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	ASSERT_EQ(browser.servers().size(), 1u);
	EXPECT_EQ(browser.servers()[0].info.name, "Real");
	EXPECT_EQ(toFingerprint(browser.servers()[0].key), server.serverFingerprint());

	// Whether the socket may address a whole network at all.
	UdpSocket socket;
	socket.allowBroadcast();
	const uint8_t byte = 0;
	for (const NetEndpoint& network : networks) {
		EXPECT_TRUE(socket.send(network, &byte, 1)) << network.toString();
	}
}
