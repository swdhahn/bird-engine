#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "NetworkTestGame.h"
#include "network/NetErrors.h"
#include "network/connection/NetConnection.h"
#include "network/crypto/Handshake.h"
#include "network/crypto/SealedFile.h"
#include "network/discovery/DirectoryProtocol.h"
#include "network/discovery/ServerBrowser.h"
#include "network/discovery/ServerQuery.h"
#include "network/identity/BanList.h"
#include "network/recording/SessionRecording.h"
#include "network/session/KnownServers.h"
#include "network/session/ServerSettings.h"
#include "network/wire/NetBuffer.h"

using namespace bird;
using namespace bird::testgame;
namespace fs = std::filesystem;

namespace {

using Bytes = std::vector<uint8_t>;

/** Alters genuine data as an attacker or a defect might. */
class Vandal {
   public:
	explicit Vandal(uint32_t seed) : m_random(seed) {}

	bool chance(uint32_t percent) {
		return m_random() % 100 < percent;
	}
	size_t below(size_t limit) {
		return m_random() % limit;
	}
	Bytes damage(Bytes bytes) {
		if (bytes.empty()) return {static_cast<uint8_t>(m_random())};
		const size_t at = below(bytes.size());
		switch (m_random() % 6) {
			case 0:
				bytes[at] ^= static_cast<uint8_t>(1u << below(8));
				break;
			case 1:
				bytes[at] = static_cast<uint8_t>(m_random());
				break;
			case 2:	 // extreme counts, lengths, and numbers that are none
				for (size_t index = at; index < std::min(bytes.size(), at + 4); index++) {
					bytes[index] = 0xff;
				}
				break;
			case 3:
				bytes.resize(1 + at);
				break;
			case 4:
				for (size_t extra = 1 + below(12); extra > 0; extra--) {
					bytes.push_back(static_cast<uint8_t>(m_random()));
				}
				break;
			default: {
				const Bytes piece(bytes.begin() + static_cast<ptrdiff_t>(at), bytes.end());
				bytes.insert(bytes.begin() + static_cast<ptrdiff_t>(below(bytes.size())),
						piece.begin(), piece.end());
				break;
			}
		}
		return bytes;
	}

   private:
	std::mt19937 m_random;
};

/**
 * Stands between one client and the server, and alters what they say.
 *
 * Holds a genuine, encrypted connection with each, so its messages pass every
 * cryptographic check and reach the decoders. The client joins as a guest,
 * because a proof of identity would reveal the intruder.
 */
class Intruder {
   public:
	Intruder(MemoryHub& hub, const NetEndpoint& server, uint32_t seed)
		: m_front(hub.open()), m_back(hub.open()), m_server(server), vandal(seed) {}

	NetEndpoint address() const {
		return m_front->localEndpoint();
	}

	void update(double now) {
		Bytes buffer(kNetMaxDatagram);
		NetEndpoint from;
		size_t size = 0;
		while (m_front->receive(from, buffer.data(), buffer.size(), size)) {
			if (handshake::isHandshakePacket(buffer.data(), size)) {
				const auto reply = [&](const uint8_t* data, size_t bytes) {
					m_front->send(from, data, bytes);
				};
				if (const auto keys = m_listener.handle(from, buffer.data(), size, now, reply)) {
					begin(from, *keys, now);
				}
			} else if (m_toClient) {
				m_toClient->receive(buffer.data(), size, now,
						[&](NetChannel channel, const uint8_t* data, size_t bytes) {
							m_waiting.push_back({channel, pass(Bytes(data, data + bytes), 0)});
						});
			}
		}
		while (m_back->receive(from, buffer.data(), buffer.size(), size)) {
			if (m_caller && handshake::isHandshakePacket(buffer.data(), size)) {
				m_caller->handle(buffer.data(), size, now);
			} else if (m_toServer) {
				m_toServer->receive(buffer.data(), size, now,
						[&](NetChannel channel, const uint8_t* data, size_t bytes) {
							if (!m_toClient) return;
							send(*m_toClient, channel, pass(Bytes(data, data + bytes), 1));
						});
			}
		}
		if (m_caller) {
			m_caller->update(now, [&](const uint8_t* data, size_t bytes) {
				m_back->send(m_server, data, bytes);
			});
			if (m_caller->state() == ClientHandshake::State::Established) {
				m_toServer = std::make_unique<NetConnection>(m_caller->keys(), now,
						NetConnectionSettings{}, [this](const uint8_t* data, size_t bytes) {
							m_back->send(m_server, data, bytes);
						});
				m_caller.reset();
			}
		}
		if (m_toServer) {
			for (const Message& message : m_waiting) {
				send(*m_toServer, message.channel, message.bytes);
			}
			m_waiting.clear();
			m_toServer->flush(now);
		}
		if (m_toClient) m_toClient->flush(now);
		// Neither side may be deceived about the end of the other.
		if ((m_toServer && m_toServer->failed(now)) || (m_toClient && m_toClient->failed(now))) {
			m_toServer.reset();
			m_toClient.reset();
		}
	}

	/** Percentage of messages altered. */
	uint32_t rate = 0;
	int altered = 0;
	/** Kinds of messages altered, from the client and from the server. */
	std::array<std::set<int>, 2> kinds;

   private:
	struct Message {
		NetChannel channel;
		Bytes bytes;
	};

	void begin(const NetEndpoint& client, const SessionKeys& keys, double now) {
		m_waiting.clear();
		m_toServer.reset();
		// The server tells its guests apart by address.
		m_toClient = std::make_unique<NetConnection>(keys, now, NetConnectionSettings{},
				[this, client](
						const uint8_t* data, size_t bytes) { m_front->send(client, data, bytes); });
		m_caller = std::make_unique<ClientHandshake>(now, 5.0, std::nullopt);
	}
	Bytes pass(Bytes bytes, size_t direction) {
		if (bytes.empty() || !vandal.chance(rate)) return bytes;
		altered++;
		kinds[direction].insert(bytes[0]);
		// Mostly the content, for a changed kind is soon rejected.
		if (bytes.size() == 1 || vandal.chance(3)) return vandal.damage(std::move(bytes));
		Bytes content = vandal.damage(Bytes(bytes.begin() + 1, bytes.end()));
		content.insert(content.begin(), bytes[0]);
		return content;
	}
	static void send(NetConnection& to, NetChannel channel, const Bytes& bytes) {
		if (channel == NetChannel::Reliable || bytes.size() > NetConnection::kMaxUnreliable) {
			to.sendReliable(bytes.data(), bytes.size());
		} else {
			to.sendUnreliable(bytes.data(), bytes.size());
		}
	}

	std::unique_ptr<NetSocket> m_front;
	std::unique_ptr<NetSocket> m_back;
	NetEndpoint m_server;
	ServerIdentity m_identity = ServerIdentity::generate();
	ServerHandshake m_listener{m_identity};
	std::unique_ptr<NetConnection> m_toClient;
	std::unique_ptr<NetConnection> m_toServer;
	std::unique_ptr<ClientHandshake> m_caller;
	std::deque<Message> m_waiting;

   public:
	Vandal vandal;
};

/** A folder that ends with the test. */
struct TemporaryFolder {
	TemporaryFolder()
		: path(fs::temp_directory_path() /
				  ("bird-hostile-" +
						  std::to_string(
								  std::chrono::steady_clock::now().time_since_epoch().count()))) {
		fs::create_directories(path);
	}
	~TemporaryFolder() {
		std::error_code ignored;
		fs::remove_all(path, ignored);
	}
	std::string file(const std::string& name) const {
		return (path / name).string();
	}
	fs::path path;
};

using NetHostile = Game;

}  // namespace

/** Every message between a client and a server, in both directions. */
TEST_F(NetHostile, AlteredMessagesHarmNobodyElse) {
	Machine& server = add();
	ServerSettings settings;
	settings.allowGuests = true;
	settings.scene = "meadow";
	settings.timeoutSeconds = 2.0f;
	settings.maxPlayers = 64;
	server.session().host(settings);

	Machine& bystander = add();
	bystander.session().join(requestTo(server.socket.localEndpoint()));
	std::vector<std::unique_ptr<Intruder>> intruders;
	std::vector<Machine*> victims;
	for (uint32_t index = 0; index < 6; index++) {
		intruders.push_back(
				std::make_unique<Intruder>(hub, server.socket.localEndpoint(), index + 1));
		victims.push_back(&add());
	}

	int joined = 0;
	int ended = 0;
	std::vector<bool> present(victims.size(), false);
	const auto play = [&](double seconds) {
		int frames = 0;
		for (const double end = now + seconds; now < end; frames++) {
			for (size_t index = 0; index < victims.size(); index++) {
				NetSession& session = victims[index]->session();
				if (session.active() && !present[index]) joined++;
				if (!session.active() && present[index]) ended++;
				present[index] = session.active();
				if (session.role() == NetRole::Offline) {
					JoinSettings request = requestTo(intruders[index]->address());
					request.identityProvider.clear();
					request.playerName = "Guest " + std::to_string(index);
					session.join(request);
				}
				if (session.active() && frames % 20 == 0) {
					victims[index]->system.calls().call("wave", nullptr, Push{0.5f, 0.5f});
				}
			}
			if (frames % 600 == 599) {
				server.system.levels().change(frames % 1200 == 599 ? "cave" : "meadow");
			}
			if (frames % 300 == 299) server.session().announce("Good evening");
			for (const auto& child : server.scene.getChildren()) {
				auto* animation = componentOf<SkeletalAnimationComponent>(*child);
				if (animation == nullptr || frames % 15 != 0) continue;
				animation->getAnimator().getParameters().setFloat("speed", frames * 0.01f);
				animation->play(frames % 30 == 0 ? "Run" : "Idle");
			}
			frame([&] {
				for (auto& intruder : intruders) intruder->update(now);
			});
		}
	};
	play(3.0);
	ASSERT_EQ(joined, 6) << victims[0]->ending;
	for (auto& intruder : intruders) intruder->rate = 4;
	play(longRun() ? 1200.0 : 60.0);
	int altered = 0;
	std::array<std::set<int>, 2> kinds;
	for (auto& intruder : intruders) {
		intruder->rate = 0;
		altered += intruder->altered;
		for (size_t way : {0, 1}) {
			kinds[way].insert(intruder->kinds[way].begin(), intruder->kinds[way].end());
		}
	}
	std::cout << altered << " altered, " << joined << " joined, " << ended << " ended, kinds "
			  << kinds[0].size() << " and " << kinds[1].size() << "\n";
	EXPECT_GT(altered, 1000);
	EXPECT_GT(ended, 100);
	EXPECT_GE(kinds[0].size(), 3u) << "login, clock, and replication";
	EXPECT_GE(kinds[1].size(), 6u) << "welcome, arrivals, departures, clock, notices, replication";
	EXPECT_TRUE(bystander.session().active());
	EXPECT_EQ(bystander.ending, "");

	// A client believes its host, so a well-formed lie lasts as long as the session.
	for (Machine* victim : victims) victim->session().close();
	play(20.0);
	const size_t objects = server.system.replication().count();
	EXPECT_EQ(objects, server.session().roster().size());
	EXPECT_EQ(objects, victims.size() + 2);
	for (auto& machine : machines) {
		EXPECT_TRUE(machine->session().active()) << machine->ending;
		EXPECT_EQ(machine->system.replication().count(), objects);
	}
}

TEST(NetHostileData, AlteredQuestionsAndAnswersAreIgnored) {
	Vandal vandal(5);
	const ServerIdentity identity = ServerIdentity::generate();
	query::Question question;
	question.gameId = "game-1";
	const Bytes asked = query::writeQuestion(question);
	query::ServerInfo info;
	info.name = "Arena";
	info.level = "meadow";
	info.gameId = "game-1";
	const Bytes answered = query::writeAnswer(question.id, info, identity);
	ASSERT_TRUE(query::readQuestion(asked.data(), asked.size()));
	ASSERT_TRUE(query::readAnswer(answered.data(), answered.size()));
	for (int round = 0; round < 20000; round++) {
		const Bytes strange = vandal.damage(asked);
		if (const auto read = query::readQuestion(strange.data(), strange.size())) {
			EXPECT_LE(read->gameId.size(), query::kMaxTextBytes);
		}
		const Bytes forged = vandal.damage(answered);
		if (forged != answered) {
			EXPECT_FALSE(query::readAnswer(forged.data(), forged.size()));
		}
	}
}

/** A list service that has fallen into hostile hands. */
TEST(NetHostileData, AnAlteredListEndsTheSearchInOrder) {
	Vandal vandal(6);
	MemoryHub hub;
	double now = 1000.0;
	for (int round = 0; round < 150; round++) {
		ByteWriter list;
		list.u8(static_cast<uint8_t>(directory::Message::Servers));
		list.u16(3);
		for (int server = 0; server < 3; server++) {
			const NetEndpoint endpoint = NetEndpoint::parse("198.51.100.7", 4000);
			list.bytes(endpoint.address.data(), endpoint.address.size());
			list.u16(static_cast<uint16_t>(4000 + server));
			list.bytes(ServerIdentity::generate().publicKey().data(), 32);
		}
		const Bytes message = vandal.damage(list.data());
		const auto listener = hub.open();
		NetSession service(*listener);
		ServerSettings settings;
		settings.gameId = directory::kGameId;
		settings.allowGuests = true;
		service.host(settings);
		service.setMessageHandler([&](uint32_t peer, NetChannel, const uint8_t*, size_t) {
			service.send(peer, NetChannel::Reliable, message.data(), message.size());
		});
		const auto questions = hub.open();
		const auto link = hub.open();
		ServerSearch wanted;
		wanted.gameId = "game-1";
		wanted.directory = listener->localEndpoint().toString();
		ServerBrowser browser(wanted, *questions, *link, {});
		const double begun = now;
		while (!browser.finished()) {
			ASSERT_LT(now, begun + 60.0) << "round " << round;
			service.poll(now);
			service.flush(now);
			browser.update(now);
			now += kFrame;
		}
		EXPECT_TRUE(browser.servers().empty()) << "nobody confirmed these servers";
	}
}

/** Files are trusted, yet a damaged one must be refused by an exception. */
TEST(NetHostileData, AlteredFilesAreRefused) {
	const TemporaryFolder folder;
	Vandal vandal(7);
	const std::string path = folder.file("file");
	const auto store = [&](const Bytes& bytes) {
		std::ofstream(path, std::ios::binary | std::ios::trunc)
				.write(reinterpret_cast<const char*>(bytes.data()),
						static_cast<std::streamsize>(bytes.size()));
	};
	const auto bytesOf = [](const std::string& text) { return Bytes(text.begin(), text.end()); };
	const Bytes settings = bytesOf(ServerSettings().toJson());
	const Bytes bans = bytesOf(
			R"([{"playerId":"device:17","address":"","name":"Eve","reason":"","until":0},)"
			R"({"playerId":"","address":"203.0.113.5","name":"","reason":"x","until":99}])");
	const Bytes known = bytesOf("host:7777 " + toFingerprint(ServerPublicKey{}) + "\n");
	int refused = 0;
	for (int round = 0; round < 400; round++) {
		Bytes text = settings;
		for (size_t changes = 1 + vandal.below(3); changes > 0; changes--) {
			text = vandal.damage(std::move(text));
		}
		try {
			ServerSettings::fromJson(std::string(text.begin(), text.end()));
		} catch (const std::invalid_argument&) {
			refused++;
		}
		store(vandal.damage(bans));
		try {
			BanList list(path);
		} catch (const NetError&) {
			refused++;
		}
		store(vandal.damage(known));
		try {
			KnownServers list(path);
		} catch (const NetError&) {
			refused++;
		}
	}
	EXPECT_GT(refused, 500);
}

/** Correctly encrypted, yet nonsense inside. */
TEST(NetHostileData, AlteredRecordingsAreRefused) {
	const TemporaryFolder folder;
	Vandal vandal(8);
	const std::string genuine = folder.file("genuine");
	{
		RecordingHeader header;
		header.hosting = true;
		SessionRecorder recorder(genuine, header);
		const uint8_t data[] = {1, 2, 3, 4, 5, 6, 7, 8};
		for (int frame = 0; frame < 12; frame++) {
			recorder.frame(frame);
			recorder.joined(1, "Ada", "device:17");
			recorder.delay(1, 0.1 * frame);
			recorder.message(1, NetChannel::Reliable, frame % 12, data, sizeof(data));
			recorder.input(7, data, 20);
			recorder.lost(1, "timeout");
			recorder.returned(1);
			recorder.left(1, "quit", true);
		}
		recorder.ended("closed");
	}
	std::vector<Bytes> entries;
	SealedFileReader reader(genuine);
	for (Bytes entry; reader.read(entry);) entries.push_back(entry);
	int refused = 0;
	for (int round = 0; round < 300; round++) {
		const std::string path = folder.file("altered" + std::to_string(round));
		{
			SealedFileWriter writer(path, 1 << 20);
			for (const Bytes& entry : entries) {
				const Bytes written = vandal.chance(4) ? vandal.damage(entry) : entry;
				writer.write(written.data(), written.size());
			}
		}
		NetSession session;
		try {
			session.replay(std::make_unique<SessionReplay>(path));
			while (session.replaying() != nullptr && session.replaying()->nextFrame()) {
				session.poll(session.replaying()->seconds());
				session.takeEvents();
			}
		} catch (const NetError&) {
			refused++;
		} catch (const std::invalid_argument&) {
			refused++;	// the settings inside
		}
	}
	EXPECT_GT(refused, 50);
}
