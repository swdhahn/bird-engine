#ifndef BIRD_NETWORK_SOCKET_NETSIMULATOR_H
#define BIRD_NETWORK_SOCKET_NETSIMULATOR_H

#include <cstdint>
#include <random>
#include <vector>

#include "NetSocket.h"

namespace bird {

/** Fault model applied to outgoing datagrams. Probabilities lie in [0, 1]. */
struct NetConditions {
	double latencySeconds = 0.0;
	/** Uniform extra delay in [0, jitterSeconds]. Reorders datagrams naturally. */
	double jitterSeconds = 0.0;
	double lossProbability = 0.0;
	double duplicateProbability = 0.0;

	bool perfect() const {
		return latencySeconds == 0.0 && jitterSeconds == 0.0 && lossProbability == 0.0 &&
			   duplicateProbability == 0.0;
	}
};

/**
 * Decorator that degrades the outgoing traffic of another socket.
 *
 * Results depend only on the seed, the traffic, and the clock passed to
 * update(), so a failing test replays identically on every platform. Wrap both
 * ends to degrade both directions. The wrapped socket must outlive this object.
 */
class NetSimulator final : public NetSocket {
   public:
	/** @throws std::invalid_argument for a negative delay or a probability outside [0, 1]. */
	NetSimulator(NetSocket& inner, const NetConditions& conditions, uint32_t seed);

	/** @throws std::invalid_argument for a negative delay or a probability outside [0, 1]. */
	static void requireValid(const NetConditions& conditions);

	/** Replaces the fault model. Datagrams already in flight keep their schedule. */
	void setConditions(const NetConditions& conditions);

	/**
	 * Holds the datagram until update() reaches its delivery time. Perfect
	 * conditions forward at once.
	 */
	bool send(const NetEndpoint& to, const uint8_t* data, size_t size) override;
	bool receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) override {
		return m_inner.receive(from, buffer, capacity, size);
	}

	/** Forwards every datagram due at `nowSeconds`. */
	void update(double nowSeconds) override;
	NetEndpoint localEndpoint() const override {
		return m_inner.localEndpoint();
	}

   private:
	struct Pending {
		double dueSeconds = 0.0;
		uint64_t order = 0;
		NetEndpoint to;
		std::vector<uint8_t> bytes;
	};

	static bool laterThan(const Pending& left, const Pending& right);
	double roll();
	void schedule(const NetEndpoint& to, const uint8_t* data, size_t size);

	NetSocket& m_inner;
	NetConditions m_conditions;
	std::mt19937 m_random;
	std::vector<Pending> m_pending;	 // min-heap on due time, then send order
	double m_now = 0.0;
	uint64_t m_nextOrder = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_NETSIMULATOR_H
