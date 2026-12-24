#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "ServerConsole.h"
#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/socket/MemoryHub.h"
#include "scene/Scene.h"

using namespace bird;

namespace {

class ServerConsoleTest : public ::testing::Test {
   protected:
	void SetUp() override {
		scene.init(nullptr);
		network.setScene(&scene);
		network.levels().registerLevel("arena", [](Scene&) {});
		ServerSettings settings;
		settings.dedicated = true;
		settings.allowGuests = true;
		network.session().host(settings);
		JoinSettings join;
		const std::string address = serverSocket->localEndpoint().toString();
		join.host = address.substr(1, address.find(']') - 1);
		join.port = serverSocket->localEndpoint().port;
		join.playerName = "Ada";
		client.join(join);
		run();
	}
	void run() {
		for (int frame = 0; frame < 60; frame++, now += 1.0 / 60.0) {
			network.receive(now);
			events.dispatchQueued();
			network.transmit(now, now);
			client.poll(now);
			for (const auto& event : client.takeEvents()) heard = event;
			client.flush(now);
		}
	}
	bool contains(const std::string& text, const std::string& part) {
		return text.find(part) != std::string::npos;
	}

	MemoryHub hub;
	std::unique_ptr<NetSocket> serverSocket = hub.open();
	std::unique_ptr<NetSocket> clientSocket = hub.open();
	EventBus events;
	Scene scene;
	NetworkSystem network{events, *serverSocket};
	NetSession client{*clientSocket};
	NetSession::Event heard;
	bool stopped = false;
	ServerConsole console{network, [this] { stopped = true; }};
	double now = 1000.0;
};

using Kind = NetSession::Event::Kind;

}  // namespace

TEST_F(ServerConsoleTest, ManagesPlayers) {
	const std::string id = network.session().playerId(1);
	EXPECT_TRUE(contains(console.execute("players"), "1  Ada  " + id + "  "));
	EXPECT_TRUE(contains(console.execute("help"), "banip"));
	EXPECT_EQ(console.execute("  "), "");
	console.execute("say Restart in five minutes");
	run();
	EXPECT_EQ(heard.kind, Kind::Notice);
	EXPECT_EQ(heard.text, "Restart in five minutes");

	EXPECT_EQ(console.execute("ban 1 7d too  loud"), "banned");
	run();
	EXPECT_EQ(heard.kind, Kind::Disconnected);
	EXPECT_EQ(heard.text, "banned: too  loud");
	ASSERT_EQ(network.session().bans().size(), 1u);
	EXPECT_GT(network.session().bans()[0].until, 0);
	EXPECT_TRUE(network.session().bans()[0].address.empty());
	EXPECT_TRUE(contains(console.execute("bans"), "Ada  " + id));
	EXPECT_EQ(console.execute("unban nobody"), "nobody is banned under that name");
	EXPECT_EQ(console.execute("unban " + id), "ban lifted");
	EXPECT_EQ(console.execute("bans"), "nobody is banned");

	client.rejoin();
	run();
	ASSERT_TRUE(client.active());
	const std::string number = std::to_string(client.localPeerId());
	EXPECT_EQ(console.execute("banip " + number + " rude"), "banned");
	EXPECT_EQ(network.session().bans()[0].until, 0);
	EXPECT_EQ(network.session().bans()[0].reason, "rude");
	EXPECT_FALSE(network.session().bans()[0].address.empty());
}

TEST_F(ServerConsoleTest, KeepsTheWhitelist) {
	const std::string id = network.session().playerId(1);
	EXPECT_EQ(console.execute("allowed"), "the whitelist is off; everybody may join");
	EXPECT_EQ(console.execute("allow " + id + " Ada of Town"), "allowed");
	EXPECT_TRUE(contains(console.execute("allowed"), id + "  Ada of Town"));
	EXPECT_EQ(console.execute("allow Ada"), "a player id has the form provider:id");
	EXPECT_EQ(console.execute("disallow " + id), "no longer allowed");
	EXPECT_EQ(console.execute("disallow " + id), "nobody is allowed under that id");
}

TEST_F(ServerConsoleTest, RemovesChangesAndStops) {
	EXPECT_EQ(console.execute("kick 1"), "removed");
	run();
	EXPECT_EQ(heard.text, "removed by the server");
	EXPECT_EQ(console.execute("level arena"), "changing the level");
	run();
	EXPECT_EQ(network.levels().current(), "arena");
	EXPECT_FALSE(stopped);
	console.execute("stop");
	EXPECT_TRUE(stopped);
}

TEST_F(ServerConsoleTest, ExplainsMistakes) {
	for (const char* line : {"kick", "kick x", "kick 0", "kick 9", "ban -1", "banip"}) {
		EXPECT_TRUE(contains(console.execute(line), "name the number of a player")) << line;
	}
	EXPECT_TRUE(contains(console.execute("level nowhere"), "nowhere"));
	EXPECT_TRUE(contains(console.execute("level"), "name a level"));
	EXPECT_TRUE(contains(console.execute("say"), "name a text"));
	EXPECT_TRUE(contains(console.execute("dance"), "unknown command 'dance'"));
	EXPECT_EQ(network.session().roster().size(), 1u);
}
