#ifndef BIRD_NETWORK_NETSERVER_H
#define BIRD_NETWORK_NETSERVER_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "NetProtocol.h"
#include "NetTransport.h"
#include "ServerSettings.h"

namespace bird {

class SocketTransport;

/** Offline, connecting client, or an authoritative host (listen or dedicated). */
enum class NetRole { Offline, Client, Host };

/**
 * One session: handshake, peer list, ping, and password check.
 *
 * The host simulates. This class does not spawn actors or interpolate poses.
 * Those layers read the welcomed peer list and the session token from here.
 * A listen host's local player is peer 0 and never crosses the transport.
 *
 * Pass the clock in seconds to poll(). The host advances `serverTick` at
 * `settings.tickRate`, at most 8 steps per call. Clients send a ping after
 * welcome and whenever half a second of that clock has passed.
 */
class NetServer {
   public:
	/** Session notice. Application code forwards these onto the event bus. */
	struct Notice {
		enum class Kind { PeerJoined, PeerLeft, Welcomed, Failed };
		Kind kind = Kind::Failed;
		uint32_t peerId = 0;
		std::string text;
	};

	/** Owns a socket transport. */
	NetServer();

	/**
	 * Uses an existing transport. The caller keeps the transport alive.
	 * Memory transports are paired before host() or connect().
	 */
	explicit NetServer(NetTransport& transport);

	~NetServer();

	NetServer(const NetServer&) = delete;
	NetServer& operator=(const NetServer&) = delete;

	/**
	 * Binds the owned socket transport and accepts clients.
	 * An injected transport must already be listening or paired.
	 * @throws std::logic_error if a session is already open.
	 */
	void host(const ServerSettings& settings);

	/**
	 * Opens a client session. The hello is sent once the transport reports
	 * that the TCP connection is up.
	 * @throws std::logic_error if a session is already open.
	 * @throws std::invalid_argument if `port` is 0.
	 */
	void connect(const std::string& host, uint16_t port, const std::string& playerName,
				 const std::string& password);

	/**
	 * Polls the transport, finishes handshakes, answers pings, and drops
	 * peers that have been silent longer than `timeoutSeconds`.
	 * @param nowSeconds Monotonic clock, seconds. Callers may pass 0 in tests.
	 */
	void poll(double nowSeconds);

	/** Drops every peer and closes the transport. */
	void close();

	bool isServer() const { return m_role == NetRole::Host; }
	NetRole role() const { return m_role; }
	uint32_t localPeerId() const { return m_localPeerId; }
	uint32_t serverTick() const { return m_serverTick; }
	float smoothedRtt() const { return m_smoothedRtt; }
	const ServerSettings& settings() const { return m_settings; }
	const std::string& scenePath() const { return m_scenePath; }
	const NetToken& sessionToken() const { return m_token; }

	/** Peer ids the host has welcomed, or the remote host id on a client. */
	std::vector<uint32_t> peers() const;

	/** Moves queued notices out. */
	std::vector<Notice> takeNotices();

   private:
	struct Peer {
		uint32_t id = 0;
		NetAddress address;
		NetToken token{};
		TcpFramer framer;
		bool welcomed = false;
		std::string name;
		double lastHeard = 0.0;
	};

	void advanceClock(double nowSeconds);
	void handlePeerEvent(const PeerEvent& event, double nowSeconds);
	void handleFrame(Peer& peer, const TcpFrame& frame, double nowSeconds);
	void handleDatagram(const InboundUdp& datagram, double nowSeconds);
	void acceptHello(Peer& peer, const HelloMessage& hello, double nowSeconds);
	void dropPeer(uint32_t peerId, const std::string& reason, bool tellPeer);
	void sendFrame(uint32_t peerId, TcpMessageType type, const std::vector<uint8_t>& body);
	void sendPing(double nowSeconds);
	Peer* findPeer(uint32_t peerId);
	Peer* findByToken(const NetToken& token);
	void notice(Notice::Kind kind, uint32_t peerId, const std::string& text);

	std::unique_ptr<SocketTransport> m_owned;
	NetTransport* m_transport = nullptr;
	ServerSettings m_settings;
	NetRole m_role = NetRole::Offline;
	uint32_t m_localPeerId = 0;
	uint32_t m_serverTick = 0;
	uint32_t m_transportPeer = 0;
	float m_smoothedRtt = 0.0f;
	double m_nextTickTime = 0.0;
	double m_lastPingTime = -1.0;
	bool m_clockStarted = false;
	bool m_helloSent = false;
	uint16_t m_pingSequence = 0;
	double m_pingSentAt = -1.0;
	TcpFramer m_clientFramer;
	std::string m_playerName;
	std::string m_password;
	std::string m_scenePath;
	NetAddress m_remote;
	NetToken m_token{};
	std::vector<Peer> m_peers;
	std::vector<Notice> m_notices;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETSERVER_H
