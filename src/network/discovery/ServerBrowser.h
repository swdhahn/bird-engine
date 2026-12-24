#ifndef BIRD_NETWORK_DISCOVERY_SERVERBROWSER_H
#define BIRD_NETWORK_DISCOVERY_SERVERBROWSER_H

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../session/NetSession.h"
#include "ServerQuery.h"

namespace bird {

/** Where, and for what, to search. */
struct ServerSearch {
	/** Only servers of this game answer; see ServerSettings::gameId. */
	std::string gameId;
	/** Whether to ask the local network. */
	bool nearby = true;
	/** First of the eight ports to ask on the local network. */
	uint16_t nearbyPort = 7777;
	/** List service as `host[:port]`. Empty asks none. */
	std::string directory;
	/** Fingerprint of that service. Empty trusts the key pinned on an earlier visit. */
	std::string directoryKey;
	/** File of pinned keys; see JoinSettings::knownServersFile. */
	std::string knownServersFile;
	/** Seconds to wait for answers. A list that arrives late extends them. */
	double seconds = 2.0;
};

/** One server that answered. */
struct ServerListing {
	NetEndpoint endpoint;
	/** Verified. Join with its fingerprint, and even the first visit is protected. */
	ServerPublicKey key{};
	query::ServerInfo info;
	/** Round trip, including up to one frame on either side. */
	double delaySeconds = 0.0;
	/** Found on the local network. */
	bool nearby = false;
};

/**
 * One search for servers, on the local network and at a list service.
 *
 * The service supplies addresses and keys only. Each server is then asked
 * directly, and counts as found once its signed answer arrives.
 */
class ServerBrowser {
   public:
	/**
	 * Begins a search.
	 * @throws std::invalid_argument for invalid settings.
	 * @throws NetError when no socket is available or the pinned-key file is malformed.
	 */
	explicit ServerBrowser(const ServerSearch& search);
	/**
	 * Uses existing sockets, which must outlive this object. For tests.
	 * @param nearby Endpoints to ask in place of the local network.
	 */
	ServerBrowser(const ServerSearch& search, NetSocket& questions, NetSocket& directory,
			std::vector<NetEndpoint> nearby);

	/** Asks, and collects answers. Call once per frame. */
	void update(double nowSeconds);

	bool finished() const {
		return m_finished;
	}
	/** Servers found so far, the quickest first. */
	const std::vector<ServerListing>& servers() const {
		return m_servers;
	}
	/** Why the list service could not be used, or empty. */
	const std::string& problem() const {
		return m_problem;
	}

   private:
	struct Target {
		NetEndpoint endpoint;
		ServerPublicKey key{};
		int attempts = 0;
	};
	struct Sent {
		double seconds = 0.0;
		/** The one server asked; none when a whole network was. */
		std::optional<Target> target;
	};

	void begin();
	void askNearby(double nowSeconds);
	void askTargets(double nowSeconds);
	void ask(const NetEndpoint& to, const query::QuestionId& id);
	void receiveAnswers(double nowSeconds);
	void store(ServerListing listing);
	void updateDirectory(double nowSeconds);
	void hearDirectory(const uint8_t* data, size_t size);
	void leaveDirectory(const std::string& problem);

	ServerSearch m_search;
	std::unique_ptr<NetSocket> m_ownSocket;
	NetSocket& m_questions;
	std::vector<NetEndpoint> m_nearby;
	/** Connection to the list service, until its list has arrived. */
	std::unique_ptr<NetSession> m_directory;
	bool m_listArrived = false;
	std::string m_problem;

	std::map<query::QuestionId, Sent> m_sent;
	/** Servers still to be asked, or asked again. */
	std::deque<std::pair<double, Target>> m_targets;
	std::vector<ServerListing> m_servers;
	double m_now = 0.0;
	std::optional<double> m_started;
	double m_deadline = 0.0;
	double m_allowance = 0.0;
	int m_nearbyRounds = 0;
	bool m_finished = false;
};

}  // namespace bird

#endif	// BIRD_NETWORK_DISCOVERY_SERVERBROWSER_H
