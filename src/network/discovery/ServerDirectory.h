#ifndef BIRD_NETWORK_DISCOVERY_SERVERDIRECTORY_H
#define BIRD_NETWORK_DISCOVERY_SERVERDIRECTORY_H

#include <map>
#include <memory>
#include <string>

#include "../session/NetSession.h"
#include "ServerQuery.h"

namespace bird {

/**
 * List of public servers, run by whoever publishes a game.
 *
 * A server stays connected and is listed only while it answers questions at
 * the address from which it connected, signed by the key it announced. Nobody
 * can therefore list another's address. The service stores no more than
 * address, key, and game id; everything else, players ask the servers
 * themselves. One service may list any number of games.
 */
class ServerDirectory {
   public:
	/**
	 * Opens the service.
	 * @param settings Address, port, and identity file; the remainder is ignored.
	 * @throws NetError when a port or the identity file is unavailable.
	 */
	explicit ServerDirectory(const ServerSettings& settings);
	/** Uses existing sockets, which must outlive this object. For tests. */
	ServerDirectory(const ServerSettings& settings, NetSocket& visitors, NetSocket& questions);

	/** Serves everybody waiting. Call many times per second. */
	void update(double nowSeconds);

	/** Number of servers listed at present. */
	size_t count() const;
	NetEndpoint localEndpoint() const {
		return m_session.localEndpoint();
	}
	/** Key that identifies this service to players. */
	std::string fingerprint() const {
		return m_session.serverFingerprint();
	}

   private:
	struct Visitor {
		/** Network address, for limits; see BanList::addressOf(). */
		std::string address;
		/** When a visitor who has not announced a server must leave. */
		double deadline = 0.0;
		bool announced = false;
		bool answeredList = false;
		NetEndpoint server;
		ServerPublicKey key{};
		std::string gameId;
		/** Answered from outside recently. */
		bool reachable = false;
		query::QuestionId pending{};
		bool awaiting = false;
		int misses = 0;
		double nextQuestion = 0.0;
	};

	void open(const ServerSettings& settings);
	void welcome(uint32_t peerId, double nowSeconds);
	/** @return False when the visitor must leave. */
	bool handle(uint32_t peerId, const uint8_t* data, size_t size);
	bool announce(Visitor& visitor, uint32_t peerId, const uint8_t* data, size_t size);
	bool list(Visitor& visitor, uint32_t peerId, const uint8_t* data, size_t size);
	void receiveAnswers(double nowSeconds);
	void question(uint32_t peerId, Visitor& visitor, double nowSeconds);
	void report(uint32_t peerId, Visitor& visitor, bool reachable);

	std::unique_ptr<NetSocket> m_ownSocket;
	NetSocket& m_questions;
	NetSession m_session;
	std::map<uint32_t, Visitor> m_visitors;
	double m_now = 0.0;
	double m_nextFlush = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_DISCOVERY_SERVERDIRECTORY_H
