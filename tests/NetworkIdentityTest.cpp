#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "events/EventBus.h"
#include "network/NetErrors.h"
#include "network/NetworkSystem.h"
#include "network/identity/BanList.h"
#include "network/identity/Whitelist.h"
#include "network/identity/DeviceIdentity.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/PrefabManager.h"

using namespace bird;
namespace fs = std::filesystem;

namespace {

constexpr double kFrame = 1.0 / 60.0;
constexpr NetConditions kBadLink{0.04, 0.01, 0.05, 0.02};

/** A folder that ends with the test. */
struct TemporaryFolder {
	TemporaryFolder()
		: path(fs::temp_directory_path() /
				  ("bird-identity-" +
						  std::to_string(
								  std::chrono::steady_clock::now().time_since_epoch().count()))) {
		fs::create_directories(path);
	}
	~TemporaryFolder() {
		std::error_code ignored;
		fs::remove_all(path, ignored);
	}
	std::string file(const char* name) const {
		return (path / name).string();
	}
	fs::path path;
};

IdentityRequest randomRequest() {
	IdentityRequest request;
	randomBytes(request.challenge.data(), 32);
	randomBytes(request.server.data(), request.server.size());
	return request;
}

/** Accounts of an imaginary service, which answers when the test says so. */
struct Service final : IdentityProvider {
	std::string name() const override {
		return "service";
	}
	std::future<std::vector<uint8_t>> prove(const IdentityRequest&) override {
		std::promise<std::vector<uint8_t>> proof;
		proof.set_value(token);
		return proof.get_future();
	}
	std::future<std::string> verify(const IdentityRequest&, std::vector<uint8_t> proof) override {
		verified++;
		received = std::move(proof);
		if (broken) throw std::runtime_error("no connection");
		answer = std::promise<std::string>();
		return answer.get_future();
	}
	std::vector<uint8_t> token{1, 2, 3};
	std::vector<uint8_t> received;
	std::promise<std::string> answer;
	bool broken = false;
	int verified = 0;
};

/** Passes on what another server was told. */
struct Thief final : IdentityProvider {
	std::string name() const override {
		return "device";
	}
	std::future<std::vector<uint8_t>> prove(const IdentityRequest&) override {
		std::promise<std::vector<uint8_t>> proof;
		proof.set_value(stolen);
		return proof.get_future();
	}
	std::future<std::string> verify(
			const IdentityRequest& request, std::vector<uint8_t> proof) override {
		stolen = proof;
		return honest.verify(request, std::move(proof));
	}
	DeviceIdentity honest;
	std::vector<uint8_t> stolen;
};

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.setScene(&scene);
		for (const char* level : {"arena", "cave"}) {
			system.levels().registerLevel(level, [this, level](Scene&) {
				log.push_back(std::string("level ") + level);
			});
		}
		for (const char* name : {"net.peer_joined", "net.peer_left", "net.peer_lost",
					 "net.peer_returned", "net.player_ready"}) {
			events.subscribe(name, [this, name](const EventPayload& payload) {
				const auto id = static_cast<uint32_t>(payload.getInt("peerId"));
				log.push_back(std::string(name).substr(4) + " " + std::to_string(id));
				if (std::strcmp(name, "net.player_ready") == 0 && id != 0) {
					system.replication().spawn("actor", {}, {1, 0, 0, 0}, id);
				}
			});
		}
		for (const char* name : {"net.failed", "net.disconnected"}) {
			events.subscribe(name,
					[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		}
	}
	NetSession& session() {
		return system.session();
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	std::vector<std::string> log;
	std::string ending;
	/** Off, as after a crash or with a broken link. */
	bool running = true;
};

using Log = std::vector<std::string>;

class NetIdentityTest : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		PrefabManager::get()->clear();
		WorldObject actor;
		ASSERT_TRUE(PrefabManager::get()->registerPrefabFromEntity("actor", &actor));
		settings.timeoutSeconds = 2.0f;
		settings.reconnectSeconds = 5.0f;
		settings.scene = "arena";
	}
	void TearDown() override {
		machines.clear();
		PrefabManager::get()->clear();
	}

	Machine& add(const NetConditions& conditions = {}) {
		machines.push_back(std::make_unique<Machine>(
				hub, conditions, static_cast<uint32_t>(machines.size() + 1)));
		return *machines.back();
	}
	JoinSettings request(Machine& server) {
		const NetEndpoint address = server.socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings join;
		join.host = text.substr(1, text.find(']') - 1);
		join.port = address.port;
		return join;
	}
	/** A computer with this device key joins. */
	Machine& join(Machine& server, const std::shared_ptr<IdentityProvider>& device = nullptr) {
		Machine& client = add(kBadLink);
		if (device) client.session().registerIdentityProvider(device);
		client.session().join(request(server));
		return client;
	}
	void run(double seconds) {
		for (const double end = now + seconds; now < end; now += kFrame) {
			for (auto& machine : machines) {
				if (!machine->running) continue;
				machine->socket.update(now);
				machine->system.receive(now);
				machine->events.dispatchQueued();
				machine->system.transmit(now, now);
			}
		}
	}

	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	ServerSettings settings;
	double now = 1000.0;
};

}  // namespace

TEST(DeviceIdentityTest, OneIdForEachServerAndNoneForStrangers) {
	const TemporaryFolder folder;
	const std::string path = folder.file("nested/device.key");
	DeviceIdentity device(path);
	const IdentityRequest here = randomRequest();
	const std::vector<uint8_t> proof = device.prove(here).get();
	const std::string id = DeviceIdentity().verify(here, proof).get();
	EXPECT_EQ(id, device.idFor(here.server));
	EXPECT_EQ(id, DeviceIdentity(path).idFor(here.server)) << "the key outlives the program";

	// Neither ids nor public keys connect two servers.
	const IdentityRequest elsewhere = randomRequest();
	EXPECT_NE(device.idFor(elsewhere.server), id);
	EXPECT_NE(DeviceIdentity().idFor(here.server), id);

	// A proof is worthless on another connection, even with the same server.
	IdentityRequest next = here;
	randomBytes(next.challenge.data(), 32);
	EXPECT_THROW(device.verify(next, proof).get(), NetCryptoError);
	for (size_t byte : {size_t{0}, size_t{40}, proof.size() - 1}) {
		std::vector<uint8_t> altered = proof;
		altered[byte] ^= 1;
		EXPECT_THROW(device.verify(here, altered).get(), NetCryptoError);
	}
	EXPECT_THROW(device.verify(here, {}).get(), NetCryptoError);
	EXPECT_THROW(device.verify(here, std::vector<uint8_t>(96)).get(), NetCryptoError);

	std::ofstream(folder.file("bad.key")) << "not a key";
	EXPECT_THROW(DeviceIdentity(folder.file("bad.key")).prove(here).get(), NetCryptoError);
}

TEST(BanListTest, OutlivesTheServerAndEndsOnTime) {
	const TemporaryFolder folder;
	const std::string path = folder.file("server.bans.json");
	const NetEndpoint home = NetEndpoint::parse("203.0.113.5", 4000);
	const NetEndpoint away = NetEndpoint::parse("198.51.100.7", 4000);
	{
		std::ofstream(path + ".tmp") << "left behind by a crash";
		BanList bans(path);
		EXPECT_THROW(bans.add({}, 0), std::invalid_argument);
		bans.add({"device:a", "", "Ada", "cheating \"loudly\"", 0}, 100);
		bans.add({"device:b", "", "Bob", "", 200}, 100);
		bans.add({"", BanList::addressOf(home), "", "", 0}, 100);
	}
	BanList bans(path);
	EXPECT_EQ(bans.entries().size(), 3u);
	ASSERT_TRUE(bans.find("device:a", away, 150));
	EXPECT_EQ(bans.find("device:a", away, 150)->reason, "cheating \"loudly\"");
	EXPECT_TRUE(bans.find("device:b", away, 199));
	EXPECT_FALSE(bans.find("device:b", away, 200));
	EXPECT_TRUE(bans.find("device:c", home, 150));
	EXPECT_FALSE(bans.find("", away, 150)) << "a guest matches no identity";

	bans.add({"device:a", "", "Ada", "again", 0}, 300);
	EXPECT_EQ(bans.entries().size(), 2u) << "replaced one, dropped the one that ended";
	EXPECT_TRUE(bans.remove("203.0.113.5"));
	EXPECT_FALSE(bans.remove("203.0.113.5"));
	EXPECT_FALSE(bans.remove(""));
	EXPECT_EQ(BanList(path).entries().size(), 1u);
	EXPECT_FALSE(fs::exists(path + ".tmp"));

	for (const char* text : {"", "{}", "[1]", "[{}]", R"([{"playerId":1}])",
				 R"([{"playerId":"a","until":-1}])", R"([{"playerId":"a","until":"soon"}])"}) {
		std::ofstream(path, std::ios::trunc) << text;
		EXPECT_THROW(BanList{path}, NetError) << text;
	}
}

TEST(BanListTest, AnIPv6BanCoversTheWholeNetwork) {
	BanList bans;
	bans.add({"", BanList::addressOf(NetEndpoint::parse("2001:db8:1:2::5", 1)), "", "", 0}, 0);
	EXPECT_TRUE(bans.find("", NetEndpoint::parse("2001:db8:1:2:ffff::9", 7), 0));
	EXPECT_FALSE(bans.find("", NetEndpoint::parse("2001:db8:1:3::5", 1), 0));
}

TEST(WhitelistTest, KnowsPlayersByIdentityAlone) {
	const TemporaryFolder folder;
	const std::string path = folder.file("server.whitelist.json");
	{
		Whitelist list(path);
		for (const char* id : {"", "Ada", ":a", "device:", "device:\n"}) {
			EXPECT_THROW(list.add({id, "Ada"}), std::invalid_argument) << id;
		}
		EXPECT_THROW(list.add({"device:a", "A\nda"}), std::invalid_argument);
		list.add({"device:a", "Ada"});
		list.add({"device:b", ""});
		list.add({"device:a", "Ada L."});
	}
	Whitelist list(path);
	ASSERT_EQ(list.entries().size(), 2u);
	EXPECT_EQ(list.entries()[0].name, "Ada L.");
	EXPECT_TRUE(list.contains("device:a"));
	EXPECT_FALSE(list.contains("Ada L."));
	EXPECT_FALSE(list.contains("")) << "a guest";
	EXPECT_TRUE(list.remove("device:a"));
	EXPECT_FALSE(list.remove("device:a"));
	EXPECT_FALSE(Whitelist(path).contains("device:a"));

	for (const char* text : {"", "{}", "[1]", "[{}]", R"([{"playerId":"Ada"}])",
				 R"([{"playerId":"device:a","name":1}])"}) {
		std::ofstream(path, std::ios::trunc) << text;
		EXPECT_THROW(Whitelist{path}, NetError) << text;
	}
}

TEST_F(NetIdentityTest, AReturningPlayerResumesTheSamePlace) {
	Machine& server = add(kBadLink);
	server.session().host(settings);
	Machine& other = join(server);
	run(2.0);
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& before = join(server, device);
	run(2.0);
	ASSERT_EQ(before.session().localPeerId(), 2u);
	ASSERT_NE(before.system.replication().find(2), nullptr);
	const std::string id = server.session().playerId(2);
	EXPECT_EQ(id.rfind("device:", 0), 0u);
	EXPECT_NE(id, server.session().playerId(1));
	EXPECT_NE(server.session().playerId(0), "");
	EXPECT_EQ(other.session().playerId(2), "") << "only the host learns identities";
	WorldObject* object = server.system.replication().find(2);
	server.log.clear();
	other.log.clear();

	before.running = false;	 // the program was terminated
	run(3.0);
	EXPECT_EQ(server.log, Log{"peer_lost 2"});
	EXPECT_EQ(other.log, Log{"peer_lost 2"});
	EXPECT_EQ(server.session().roster().count(2), 1u);
	EXPECT_FALSE(server.session().stats(2));

	Machine& after = join(server, device);
	run(2.0);
	EXPECT_EQ(after.session().localPeerId(), 2u);
	EXPECT_EQ(server.system.replication().find(2), object) << "the same object";
	const WorldObject* mirrored = after.system.replication().find(2);
	ASSERT_NE(mirrored, nullptr);
	EXPECT_TRUE(
			NetworkIdentityComponent::find(*const_cast<WorldObject*>(mirrored))->isLocallyOwned());
	EXPECT_EQ(server.log, (Log{"peer_lost 2", "peer_returned 2"})) << "ready only once";
	EXPECT_EQ(other.log, (Log{"peer_lost 2", "peer_returned 2"}));

	// Movement still reaches everyone.
	object->setWorldPosition({5.0, 0.0, 0.0});
	server.system.replication().find(1)->setWorldPosition({7.0, 0.0, 0.0});
	run(1.0);
	EXPECT_NEAR(mirrored->getWorldPosition().x, 5.0, 0.01);
	EXPECT_NEAR(after.system.replication().find(1)->getWorldPosition().x, 7.0, 0.01);

	// The next newcomer is somebody else.
	Machine& late = join(server);
	run(2.0);
	EXPECT_GT(late.session().localPeerId(), 2u);
}

TEST_F(NetIdentityTest, ObjectsMayDisappearDuringTheAbsence) {
	Machine& server = add(kBadLink);
	server.session().host(settings);
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& before = join(server, device);
	run(2.0);
	before.running = false;
	run(3.0);
	// Removed and created in the very frame of the return, before any transmission.
	server.events.subscribe("net.peer_returned", [&](const EventPayload&) {
		auto& replication = server.system.replication();
		replication.despawn(replication.find(1));
		replication.spawn("actor", {3.0, 0.0, 0.0}, {1, 0, 0, 0}, 1);
	});
	Machine& after = join(server, device);
	run(2.0);
	EXPECT_EQ(after.system.replication().count(), 1u);
	WorldObject* object = server.system.replication().find(2);
	ASSERT_NE(object, nullptr);
	object->setWorldPosition({8.0, 0.0, 0.0});
	run(1.0);
	ASSERT_NE(after.system.replication().find(2), nullptr);
	EXPECT_NEAR(after.system.replication().find(2)->getWorldPosition().x, 8.0, 0.01);
}

TEST_F(NetIdentityTest, ASecondArrivalReplacesTheFirst) {
	Machine& server = add(kBadLink);
	server.session().host(settings);
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& first = join(server, device);
	run(2.0);
	Machine& second = join(server, device);
	run(2.0);
	EXPECT_EQ(first.ending, "joined from elsewhere");
	EXPECT_TRUE(second.session().active());
	EXPECT_EQ(second.session().localPeerId(), 1u);
	EXPECT_EQ(server.session().roster().size(), 2u);
	EXPECT_EQ(server.system.replication().count(), 1u);
	EXPECT_NE(second.system.replication().find(1), nullptr);
}

TEST_F(NetIdentityTest, APlaceIsHeldOnlyForAWhile) {
	Machine& server = add();
	server.session().host(settings);
	Machine& client = join(server);
	run(2.0);
	client.running = false;
	run(6.0);
	EXPECT_EQ(server.session().roster().size(), 2u);
	run(2.0);
	EXPECT_EQ(server.session().roster().size(), 1u);
	EXPECT_EQ(server.system.replication().count(), 0u);
	EXPECT_EQ(server.log.back(), "peer_left 1");

	// Whoever leaves on purpose, or is removed, loses the place at once.
	Machine& leaving = join(server);
	run(2.0);
	leaving.session().close();
	run(0.5);
	EXPECT_EQ(server.session().roster().size(), 1u);
	Machine& removed = join(server);
	run(2.0);
	removed.running = false;
	run(3.0);
	server.session().kick(removed.session().localPeerId(), "absent");
	run(0.5);
	EXPECT_EQ(server.session().roster().size(), 1u);
	EXPECT_EQ(server.system.replication().count(), 0u);
}

TEST_F(NetIdentityTest, RejoinReturnsToTheLatestServer) {
	Machine& server = add();
	server.session().host(settings);
	Machine& client = add();
	EXPECT_THROW(client.session().rejoin(), std::logic_error);
	JoinSettings wanted = request(server);
	wanted.timeoutSeconds = 1.0f;
	client.session().join(wanted);
	run(1.0);
	EXPECT_THROW(client.session().rejoin(), std::logic_error);
	server.running = false;
	run(1.5);
	EXPECT_EQ(client.ending, "timeout");
	server.running = true;
	client.session().rejoin();
	run(1.0);
	EXPECT_TRUE(client.session().active());
	EXPECT_EQ(client.session().localPeerId(), 1u);
}

TEST_F(NetIdentityTest, BansNameAPersonOrAnAddress) {
	const TemporaryFolder folder;
	settings.banFile = folder.file("bans.json");
	settings.identityFile = folder.file("server.key");
	settings.allowGuests = true;
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& server = add();
	server.session().host(settings);
	Machine& client = join(server, device);
	run(1.0);
	const std::string id = server.session().playerId(1);
	EXPECT_THROW(server.session().ban(0, "myself"), std::invalid_argument);
	EXPECT_THROW(server.session().ban(1, "", -1), std::invalid_argument);
	EXPECT_THROW(client.session().ban(0, ""), std::logic_error);
	server.session().ban(1, "cheating");
	run(1.0);
	EXPECT_EQ(client.ending, "banned: cheating");
	EXPECT_EQ(server.session().bans().at(0).playerId, id);

	// Also after a restart of the server.
	server.session().close();
	server.session().host(settings);
	Machine& again = join(server, device);
	run(1.0);
	EXPECT_EQ(again.ending, "banned: cheating");
	Machine& innocent = join(server);
	run(1.0);
	EXPECT_TRUE(innocent.session().active());
	EXPECT_TRUE(server.session().unban(id));
	EXPECT_FALSE(server.session().unban(id));
	again.session().rejoin();
	run(1.0);
	EXPECT_TRUE(again.session().active());

	// A guest has nothing but an address.
	Machine& guest = add();
	JoinSettings anonymous = request(server);
	anonymous.identityProvider.clear();
	guest.session().join(anonymous);
	run(1.0);
	ASSERT_TRUE(guest.session().active());
	EXPECT_EQ(server.session().playerId(guest.session().localPeerId()), "");
	server.session().ban(guest.session().localPeerId(), "", 3600);
	run(1.0);
	EXPECT_EQ(guest.ending, "banned");
	EXPECT_FALSE(server.session().bans().at(0).address.empty());
	EXPECT_GT(server.session().bans().at(0).until, 0);
}

TEST_F(NetIdentityTest, AWhitelistAdmitsNobodyElse) {
	const TemporaryFolder folder;
	settings.whitelist = true;
	settings.whitelistFile = folder.file("whitelist.json");
	settings.identityFile = folder.file("server.key");
	settings.allowGuests = true;
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& server = add();
	server.session().host(settings);
	std::vector<std::string> refused;
	server.events.subscribe("net.peer_refused", [&](const EventPayload& payload) {
		refused.push_back(payload.getString("playerId"));
	});
	Machine& client = join(server, device);
	run(2.0);
	EXPECT_EQ(client.ending, "not on the whitelist");
	EXPECT_EQ(server.session().roster().size(), 1u) << "a stranger never entered";
	ASSERT_EQ(refused.size(), 1u);
	EXPECT_EQ(refused[0].rfind("device:", 0), 0u);

	Machine& guest = add();
	JoinSettings anonymous = request(server);
	anonymous.identityProvider.clear();
	guest.session().join(anonymous);
	run(1.0);
	EXPECT_EQ(guest.ending, "not on the whitelist");
	EXPECT_EQ(refused.size(), 1u) << "a guest has no id to approve";

	EXPECT_THROW(client.session().allow(refused[0], "Ada"), std::logic_error);
	server.session().allow(refused[0], "Ada");
	server.session().close();
	server.session().host(settings);  // the list outlives a restart
	client.ending.clear();
	client.session().join(request(server));
	run(2.0);
	ASSERT_TRUE(client.session().active()) << client.ending;
	EXPECT_EQ(server.session().allowed().at(0).name, "Ada");

	// Neither another device nor a place still held opens the door.
	Machine& impostor = join(server);
	run(2.0);
	EXPECT_EQ(impostor.ending, "not on the whitelist");
	EXPECT_TRUE(server.session().disallow(refused[0]));
	EXPECT_FALSE(server.session().disallow(refused[0]));
	EXPECT_TRUE(client.session().active()) << "applies from the next arrival";
	client.running = false;	 // its place is held
	run(3.0);
	Machine& again = join(server, device);
	run(2.0);
	EXPECT_EQ(again.ending, "not on the whitelist");
}

TEST_F(NetIdentityTest, ServersChooseWhomTheyTrust) {
	Machine& server = add();
	server.session().host(settings);
	Machine& guest = add();
	JoinSettings anonymous = request(server);
	anonymous.identityProvider.clear();
	guest.session().join(anonymous);
	Machine& foreign = add();
	foreign.session().registerIdentityProvider(std::make_shared<Service>());
	JoinSettings account = request(server);
	account.identityProvider = "service";
	foreign.session().join(account);
	run(1.0);
	EXPECT_EQ(guest.ending, "identity required");
	EXPECT_EQ(foreign.ending, "identity provider not accepted");

	account.identityProvider = "missing";
	EXPECT_THROW(foreign.session().join(account), std::invalid_argument);
	EXPECT_THROW(server.session().registerIdentityProvider(nullptr), std::invalid_argument);
	settings.identityProviders.clear();
	EXPECT_THROW(guest.session().host(settings), std::invalid_argument);
}

TEST_F(NetIdentityTest, ExternalServicesMayTakeTheirTime) {
	const auto accounts = std::make_shared<Service>();
	settings.identityProviders = {"service"};
	settings.setPassword("correct");
	Machine& server = add();
	server.session().registerIdentityProvider(accounts);
	server.session().host(settings);
	EXPECT_EQ(server.session().playerId(0), "") << "the host's device is not asked";
	const auto attempt = [&](const char* password) -> Machine& {
		Machine& client = add();
		auto mine = std::make_shared<Service>();
		mine->token.assign(IdentityProvider::kMaxProofBytes, 7);
		client.session().registerIdentityProvider(mine);
		JoinSettings account = request(server);
		account.identityProvider = "service";
		account.password = SecretString(password);
		account.timeoutSeconds = 30.0f;
		client.session().join(account);
		return client;
	};
	/** Argon2id runs on a real thread, while simulated time flies. */
	const auto settle = [&](const std::function<bool()>& done) {
		for (int i = 0; i < 1000 && !done(); i++) {
			run(kFrame);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	};
	Machine& guesser = attempt("wrong");
	settle([&] { return !guesser.ending.empty(); });
	EXPECT_EQ(guesser.ending, "wrong password");
	EXPECT_EQ(accounts->verified, 0) << "identity comes after the password";

	Machine& player = attempt("correct");
	settle([&] { return accounts->verified == 1; });
	run(5.0);
	EXPECT_FALSE(player.session().active());
	EXPECT_EQ(accounts->received.size(), IdentityProvider::kMaxProofBytes);
	accounts->answer.set_value("account 17");
	run(1.0);
	EXPECT_TRUE(player.session().active());
	EXPECT_EQ(server.session().playerId(player.session().localPeerId()), "service:account 17");

	Machine& unnamed = attempt("correct");
	settle([&] { return accounts->verified == 2; });
	accounts->answer.set_value("");
	run(1.0);
	EXPECT_EQ(unnamed.ending, "identity not verified");
	Machine& forgotten = attempt("correct");
	settle([&] { return accounts->verified == 3; });
	run(11.0);
	EXPECT_EQ(forgotten.ending, "identity not verified");
	accounts->broken = true;
	Machine& unlucky = attempt("correct");
	settle([&] { return accounts->verified == 4; });
	run(1.0);
	EXPECT_EQ(unlucky.ending, "identity not verified");
}

TEST_F(NetIdentityTest, AProofShownToOneServerFailsAtAnother) {
	const auto thief = std::make_shared<Thief>();
	Machine& malicious = add();
	malicious.session().registerIdentityProvider(thief);
	malicious.session().host(settings);
	Machine& victim = join(malicious);
	run(1.0);
	ASSERT_TRUE(victim.session().active());
	ASSERT_EQ(thief->stolen.size(), 96u);
	Machine& honest = add();
	honest.session().host(settings);
	Machine& impostor = join(honest, thief);
	run(1.0);
	EXPECT_EQ(impostor.ending, "identity not verified");
	EXPECT_EQ(honest.session().roster().size(), 1u);
}

/** The level changes while a player is away, who then returns into the new one. */
TEST_F(NetIdentityTest, ARecordingRepeatsLossLevelChangeAndReturn) {
	const TemporaryFolder folder;
	const std::string path = folder.file("host.birdrec");
	Machine& server = add(kBadLink);
	server.session().host(settings);
	server.session().record(path);
	const auto device = std::make_shared<DeviceIdentity>();
	Machine& before = join(server, device);
	run(2.0);
	const std::string id = server.session().playerId(1);
	before.running = false;
	run(3.0);
	// The replay must repeat what the host's game decided, and when.
	const double changed = now;
	server.system.levels().change("cave");
	run(1.0);
	Machine& after = join(server, device);
	run(2.0);
	EXPECT_EQ(after.system.levels().current(), "cave");
	after.running = false;
	run(8.0);
	const Log log = server.log;
	EXPECT_EQ(std::count(log.begin(), log.end(), "level cave"), 1);
	EXPECT_EQ(std::count(log.begin(), log.end(), "peer_returned 1"), 1);
	EXPECT_EQ(log.back(), "peer_left 1");
	machines.clear();

	{
		std::ifstream file(path, std::ios::binary);
		const std::string bytes(std::istreambuf_iterator<char>(file), {});
		EXPECT_EQ(bytes.find(id), std::string::npos) << "the file is encrypted";
	}
	Machine& repeated = add();
	NetSession& session = repeated.session();
	session.replay(std::make_unique<SessionReplay>(path));
	bool identified = false;
	bool repeatedChange = false;
	while (session.replaying()->nextFrame()) {
		const double seconds = session.replaying()->seconds();
		if (!repeatedChange && seconds >= changed) {
			repeated.system.levels().change("cave");
			repeatedChange = true;
		}
		repeated.system.receive(seconds);
		repeated.events.dispatchQueued();
		repeated.system.transmit(seconds, seconds);
		identified |= session.playerId(1) == id;
	}
	EXPECT_EQ(repeated.log, log);
	EXPECT_TRUE(identified);
	machines.clear();  // closes the file
}
