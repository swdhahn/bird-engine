#include <gtest/gtest.h>

#include <cstddef>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "NetworkTestGame.h"
#include "network/identity/DeviceIdentity.h"
#include "network/replication/NetworkIdentityComponent.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// After windows.h, which it requires.
#include <psapi.h>
#else
#include <unistd.h>

#include <fstream>
#endif

namespace bird::testgame {
namespace {

/** Memory that this program alone occupies, in bytes. */
size_t memoryInUse() {
#if defined(_WIN32)
	PROCESS_MEMORY_COUNTERS_EX counters{};
	GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
			sizeof(counters));
	return counters.PrivateUsage;
#else
	size_t total = 0;
	size_t resident = 0;
	std::ifstream("/proc/self/statm") >> total >> resident;
	return resident * static_cast<size_t>(sysconf(_SC_PAGESIZE));
#endif
}

constexpr NetConditions kLink{0.03, 0.01, 0.02, 0.01};
constexpr size_t kPlayers = 32;

/** One person, who keeps a key while machines come and go. */
struct Player {
	std::shared_ptr<DeviceIdentity> key = std::make_shared<DeviceIdentity>();
	Machine* machine = nullptr;
	/** When this player returns, or 0 while present. */
	double returnsAt = 0.0;
	/** The id to regain after a crash, or 0. */
	uint32_t heldId = 0;
};

class NetEndurance : public Game {
   protected:
	void join(Player& player) {
		player.returnsAt = 0.0;
		player.machine->running = true;
		player.machine->session().join(requestTo(machines[0]->socket.localEndpoint()));
	}
	void replaceMachine(Player& player) {
		for (auto& machine : machines) {
			if (machine.get() != player.machine) continue;
			machine = std::make_unique<Machine>(hub, kLink, m_random());
			player.machine = machine.get();
			player.machine->session().registerIdentityProvider(player.key);
		}
	}

	/** One player does something inconvenient. */
	void disturb() {
		Player& player = players[m_random() % players.size()];
		if (player.returnsAt != 0.0 || !player.machine->session().active()) return;
		const double pause = 0.2 + (m_random() % 50) * 0.1;
		if (m_random() % 2 == 0) {
			player.machine->session().close();
			player.heldId = 0;
			departures++;
		} else {
			player.heldId = player.machine->session().localPeerId();
			player.machine->running = false;  // a crash: no farewell
			crashes++;
		}
		player.returnsAt = now + pause;
	}
	void welcomeBack() {
		for (Player& player : players) {
			if (player.returnsAt != 0.0 && now >= player.returnsAt) {
				if (!player.machine->running) replaceMachine(player);
				join(player);
			} else if (player.heldId != 0 && player.machine->session().active()) {
				if (player.machine->session().localPeerId() == player.heldId) resumed++;
				player.heldId = 0;
			}
		}
	}

	bool hostMoves() {
		for (const auto& child : machines[0]->scene.getChildren()) {
			if (componentOf<NetworkIdentityComponent>(*child) == nullptr) continue;
			const auto* body = componentOf<RigidBodyComponent>(*child);
			if (glm::length(Vector3(body->getLinearVelocity())) > 0.001f) return true;
		}
		return false;
	}

	/** Lets everything come to rest, then compares every machine with the host. */
	void compare() {
		for (Player& player : players) {
			if (player.returnsAt != 0.0) player.returnsAt = now;
		}
		const double begun = now;
		for (double stillSince = now; now < stillSince + 2.0;) {
			ASSERT_LT(now, begun + 60.0) << "something never comes to rest";
			welcomeBack();
			resting = now > begun + 2.0;
			frame();
			// Copies trail the host, so they need the time that follows.
			if (!resting || hostMoves()) stillSince = now;
		}
		resting = false;
		ReplicationSystem& host = machines[0]->system.replication();
		ASSERT_EQ(host.count(), kPlayers + 1);
		for (Player& player : players) {
			Machine& machine = *player.machine;
			ASSERT_TRUE(machine.session().active()) << machine.ending;
			ASSERT_EQ(machine.system.levels().current(), machines[0]->system.levels().current());
			ASSERT_EQ(machine.system.replication().count(), host.count());
			for (const auto& child : machines[0]->scene.getChildren()) {
				const auto* identity = componentOf<NetworkIdentityComponent>(*child);
				if (identity == nullptr) continue;
				WorldObject* copy = machine.system.replication().find(identity->getNetId());
				ASSERT_NE(copy, nullptr);
				const double distance =
						glm::length(copy->getWorldPosition() - child->getWorldPosition());
				worst = std::max(worst, distance);
				ASSERT_GT(child->getWorldPosition().y, 0.0) << "fell off the floor";
				ASSERT_LT(distance, 0.05) << "object " << identity->getNetId();
			}
		}
	}

	std::vector<Player> players{kPlayers};
	int departures = 0;
	int crashes = 0;
	int resumed = 0;
	double worst = 0.0;

   private:
	std::mt19937 m_random{seedOr(17)};
};

}  // namespace

TEST_F(NetEndurance, ThirtyTwoRestlessPlayers) {
	Machine& server = add(kLink);
	ServerSettings settings;
	settings.scene = "meadow";
	settings.maxPlayers = 40;
	settings.timeoutSeconds = 2.0f;
	settings.reconnectSeconds = 20.0f;
	server.session().host(settings);
	for (Player& player : players) {
		player.machine = &add(kLink);
		player.machine->session().registerIdentityProvider(player.key);
		join(player);
	}
	run(4.0);

	const int rounds = longRun() ? 120 : 2;
	size_t settled = 0;
	for (int round = 1; round <= rounds; round++) {
		for (int second = 0; second < 20; second++) {
			disturb();
			if (second % 10 == 5) {
				server.system.levels().change(round % 2 == second / 10 ? "cave" : "meadow");
			}
			for (Player& player : players) {
				if (player.machine->session().active()) {
					player.machine->system.calls().call("wave", nullptr, Push{0.5f, 0.5f});
				}
			}
			for (const double end = now + 1.0; now < end;) {
				welcomeBack();
				frame();
			}
		}
		compare();
		if (HasFatalFailure()) return;
		// Buffers reach their size, and allocators theirs, within the first quarter.
		if (round == (rounds + 3) / 4) settled = memoryInUse();
		if (round % 10 == 0 || round == rounds) {
			std::cout << "round " << round << ": " << memoryInUse() / 1024 / 1024 << " MB, "
					  << departures << " departures, " << crashes << " crashes, " << resumed
					  << " resumed, worst difference " << worst << " m\n";
		}
	}
	EXPECT_EQ(resumed, crashes);
	EXPECT_LT(memoryInUse(), settled + settled / 10) << "memory grows without end";
}

}  // namespace bird::testgame
