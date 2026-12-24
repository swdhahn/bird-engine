#ifndef BIRD_NETWORK_SESSION_NETSESSION_H
#define BIRD_NETWORK_SESSION_NETSESSION_H

#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../connection/NetConnection.h"
#include "../crypto/Handshake.h"
#include "../crypto/SecretString.h"
#include "../identity/BanList.h"
#include "../identity/Whitelist.h"
#include "../identity/IdentityProvider.h"
#include "../recording/SessionRecording.h"
#include "../rpc/CallLimiter.h"
#include "../socket/NetSimulator.h"
#include "../socket/NetSocket.h"
#include "KnownServers.h"
#include "NetClock.h"
#include "ServerSettings.h"

namespace bird {

enum class NetRole { Offline, Client, Host };

/** Peer id of the host, on every machine. */
constexpr uint32_t kHostPeerId = 0;

/** Everything a client needs to join. */
struct JoinSettings {
	/** Hostname or numeric address. */
	std::string host;
	uint16_t port = 7777;
	std::string playerName = "Player";
	SecretString password;
	/** Must equal the server's ServerSettings::gameId. */
	std::string gameId;
	/**
	 * Fingerprint from an invitation or a search. Empty trusts the key pinned on an
	 * earlier visit. When knownServersFile names another key, joining fails.
	 */
	std::string fingerprint;
	/** File of pinned keys. Empty pins for the lifetime of the session object. */
	std::string knownServersFile;
	/** Registered provider that proves who this player is. Empty joins as a guest. */
	std::string identityProvider = "device";
	/** Replaces the device's key by a random one, so that this computer can play several people. */
	bool temporaryIdentity = false;
	float timeoutSeconds = 10.0f;
};

/**
 * One multiplayer session: who is present, and how messages reach them.
 *
 * The host is always peer 0 and joined clients receive ids from 1. A host may
 * send to peer 0, which delivers locally on the next poll(), so game code
 * treats a local player like any other. Per frame, call poll(), simulate, then
 * flush(). Main thread only.
 */
class NetSession {
   public:
	struct Event {
		enum class Kind {
			/** Client: the server admitted this player. `text` is the scene path. */
			Connected,
			/**
			 * Client: the session ended or never began. `text` is the reason.
			 * `peerId` is the id this player held, or 0 when never admitted.
			 */
			Disconnected,
			/** Another player is present. `text` is the name. */
			PeerJoined,
			/** Another player left. `text` is the reason. */
			PeerLeft,
			/** The link to a player failed; the place is held. `text` is the reason. */
			PeerLost,
			/** A lost player is back, under the same id. `text` is the name. */
			PeerReturned,
			/** The host gives notice to everybody; see announce(). */
			Notice,
			/**
			 * Host: somebody who is not on the whitelist proved an identity and
			 * was refused; see allow(). `text` is the name, `peerId` is 0.
			 */
			PeerRefused,
		};
		Kind kind = Kind::Disconnected;
		uint32_t peerId = 0;
		std::string text;
		/** Host, PeerJoined, PeerLeft and PeerRefused: see playerId(). */
		std::string playerId;
	};

	/** Receives game messages. `data` is valid only during the call. */
	using MessageHandler = std::function<void(
			uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size)>;

	/**
	 * Receives replication data. Returns an empty string, or why the link to
	 * that peer must end: a host removes the player, a client leaves.
	 */
	using ReplicationHandler =
			std::function<std::string(uint32_t peerId, const uint8_t* data, size_t size)>;

	/** Largest tag of an unreliable message. */
	static constexpr uint32_t kMaxTag = 0x7fffffff;
	/** Largest unreliable game message. */
	static constexpr size_t kMaxUnreliable = NetConnection::kMaxUnreliable - 1;
	/** Largest reliable game message. */
	static constexpr size_t kMaxReliable = NetConnection::kMaxReliable - 1;

	/** Opens UDP sockets on demand. */
	NetSession();
	/** Uses an existing socket, which must outlive the session. For tests and simulation. */
	explicit NetSession(NetSocket& socket);
	~NetSession();

	NetSession(const NetSession&) = delete;
	NetSession& operator=(const NetSession&) = delete;

	/**
	 * Starts accepting players.
	 * @throws std::logic_error when a session is already active.
	 * @throws std::invalid_argument for invalid settings.
	 * @throws NetError when the port or the identity file is unavailable.
	 */
	void host(const ServerSettings& settings, const std::string& playerName = "Host");

	/**
	 * Begins joining. Progress and failure arrive as events; DNS runs on a worker.
	 * @throws std::logic_error when a session is already active.
	 * @throws std::invalid_argument for invalid settings.
	 * @throws NetError when no socket is available or the pinned-key file is malformed.
	 */
	void join(const JoinSettings& settings);

	/**
	 * Joins the server of the latest join() again. Within the server's
	 * ServerSettings::reconnectSeconds, the same identity resumes its place.
	 * @param password Required again, because passwords are not retained.
	 * @throws std::logic_error when a session is active, or none was ever joined.
	 */
	void rejoin(SecretString password = {});

	/**
	 * Offers a way of proving identities, to join and to host alike. Replaces a
	 * provider of the same name. A `device` provider with a temporary key
	 * exists from the start.
	 * @throws std::invalid_argument for null or an invalid name.
	 */
	void registerIdentityProvider(std::shared_ptr<IdentityProvider> provider);

	/**
	 * Host only: stable text that identifies a player on every visit, in the
	 * form `provider:id`, under which a game can store progress. Empty for
	 * guests, for the absent, and on clients.
	 */
	std::string playerId(uint32_t peerId) const;

	/**
	 * Host only: removes a player and refuses them from now on.
	 * @param reason Shown to the player.
	 * @param seconds Length of the ban; 0 is forever.
	 * @param address Also bans the network address. Always so for guests.
	 * @throws std::logic_error unless hosting.
	 * @throws std::invalid_argument for an absent player or a negative length.
	 * @throws NetError when the list cannot be saved. The ban applies regardless.
	 */
	void ban(uint32_t peerId, const std::string& reason, int64_t seconds = 0,
			bool address = false);
	/**
	 * Host only: lifts every ban of a player id or address.
	 * @return False when there was none.
	 * @throws std::logic_error unless hosting.
	 * @throws NetError when the list cannot be saved.
	 */
	bool unban(const std::string& playerIdOrAddress);
	/** Host only: everyone banned. @throws std::logic_error unless hosting. */
	const std::vector<Ban>& bans() const;

	/**
	 * Host only: admits a player from now on, although the server has a
	 * whitelist. Ids differ from server to server, so a new player's first
	 * attempt is refused, and Event::Kind::PeerRefused reports the id.
	 * @param name For whoever reads the list; proves nothing.
	 * @throws std::logic_error unless hosting.
	 * @throws std::invalid_argument unless `playerId` has the form `provider:id`.
	 * @throws NetError when the list cannot be saved. The entry applies regardless.
	 */
	void allow(const std::string& playerId, const std::string& name);
	/**
	 * Host only: takes a player off the whitelist, from the next arrival on.
	 * @return False when the player was not listed.
	 * @throws std::logic_error unless hosting.
	 * @throws NetError when the list cannot be saved.
	 */
	bool disallow(const std::string& playerId);
	/** Host only: everyone on the whitelist. @throws std::logic_error unless hosting. */
	const std::vector<WhitelistEntry>& allowed() const;

	/**
	 * Host only: number of this player's current connection, which rises when
	 * the player returns; 0 while there is none.
	 */
	uint32_t linkNumber(uint32_t peerId) const;

	/**
	 * Records what this session receives; see SessionRecorder. Call directly
	 * after host() or join(). The recording ends with the session.
	 *
	 * Reserved for whoever operates this machine: games must not record players
	 * on their own accord, hence scripts have no access.
	 * @throws std::logic_error without a session, or after the first poll().
	 * @throws NetCryptoError when the file exists already or cannot be created.
	 */
	void record(const std::string& path);
	bool recording() const {
		return m_recorder != nullptr;
	}

	/**
	 * Begins a session that repeats a recorded one, without a network. Call
	 * SessionReplay::nextFrame() before each poll(), and pass its time.
	 * Afterwards this object refuses host() and join().
	 * @throws std::logic_error when a session is already active.
	 */
	void replay(std::unique_ptr<SessionReplay> recording);
	/** The recording being repeated, or null. Outlives the session it describes. */
	SessionReplay* replaying() const {
		return m_replay.get();
	}
	/** Engine-internal: stores one step of local input when recording. */
	void _recordInput(uint32_t netId, const uint8_t* bytes, uint16_t bitCount);

	/** Receives and dispatches everything waiting. */
	void poll(double nowSeconds);
	/** Transmits queued messages. */
	void flush(double nowSeconds);
	/** Tells every peer, then ends the session. Emits no event. */
	void close();

	/**
	 * Sends a game message. A client may address only the host. Messages to a
	 * peer that has left are ignored, because departure races every send.
	 * @param tag See NetConnection::sendUnreliable(); ignored for reliable messages.
	 * @throws std::invalid_argument when the size or the tag is out of range.
	 */
	void send(uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size,
			uint32_t tag = 0);

	/**
	 * Sends replication data between the host and a joined client. Separate from
	 * game messages in both its handler and its tags. Otherwise like send(), but
	 * never delivered locally.
	 * @throws std::invalid_argument when the size or the tag is out of range.
	 */
	void sendReplication(uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size,
			uint32_t tag = 0);

	/** Host only: removes a player. The reason is shown to that player. */
	void kick(uint32_t peerId, const std::string& reason);

	/**
	 * Host only: shows a notice to every player, the host included.
	 * @param text One line of at most 500 bytes.
	 * @throws std::logic_error unless hosting.
	 * @throws std::invalid_argument for an empty, long, or malformed text.
	 */
	void announce(const std::string& text);

	/** Network address of a peer, or a blank one for the absent. */
	NetEndpoint peerEndpoint(uint32_t peerId) const;

	void setMessageHandler(MessageHandler handler) {
		m_handler = std::move(handler);
	}

	void setReplicationHandler(ReplicationHandler handler) {
		m_replicationHandler = std::move(handler);
	}

	/** Host only: publishes simulation time, which clients then estimate. */
	void setSimulationSeconds(double seconds) {
		m_simulationSeconds = seconds;
	}
	/** Simulation time on the host, and the synchronized estimate on a client. */
	double serverSeconds() const {
		return m_role == NetRole::Client ? m_clock.serverSeconds() : m_simulationSeconds;
	}

	/**
	 * Degrades everything this machine sends, now and in later sessions, to
	 * rehearse a poor connection. Set both ends to degrade both directions.
	 * @throws std::invalid_argument for a negative delay or a probability outside [0, 1].
	 */
	void setSimulatedConditions(const NetConditions& conditions);
	const NetConditions& simulatedConditions() const {
		return m_conditions;
	}

	/** Host: names the scene that players who join from now on are told. */
	void setScene(const std::string& scene) {
		m_settings.scene = scene;
	}

	/** Engine-internal: tolerates ServerSettings::loadSeconds of silence from a loading peer. */
	void _setPatient(uint32_t peerId, bool patient);
	/** Engine-internal: discards measurements of the host's clock, which has jumped. */
	void _resetClock() {
		m_clock.reset();
	}
	/** Engine-internal: leaves the session for a reason that the game is told. */
	void _abandon(const std::string& reason);

	NetRole role() const {
		return m_role;
	}
	/** Time given to the latest poll(). */
	double lastPollSeconds() const {
		return m_now;
	}
	/** Number of sessions begun, which tells one session from the next. */
	uint32_t epoch() const {
		return m_epoch;
	}
	/** True on a host, and on a client once admitted. */
	bool active() const {
		return m_role == NetRole::Host || (m_role == NetRole::Client && m_admitted);
	}
	uint32_t localPeerId() const {
		return m_localPeerId;
	}
	/** Host settings; on a client, the values the server announced. */
	const ServerSettings& settings() const {
		return m_settings;
	}
	const NetClock& clock() const {
		return m_clock;
	}
	/** Names of every player present, including the local one, by peer id. */
	const std::map<uint32_t, std::string>& roster() const {
		return m_roster;
	}
	/** Measurements of one link, or empty when there is none. */
	std::optional<NetStats> stats(uint32_t peerId) const;
	/** Unreliable bytes the next flush can carry to a peer. */
	size_t unreliableBudget(uint32_t peerId, double nowSeconds) const;
	/** Fates of tagged game messages sent to a peer. */
	std::vector<NetConnection::Outcome> takeOutcomes(uint32_t peerId);
	/** Fates of tagged replication messages sent to a peer. */
	std::vector<NetConnection::Outcome> takeReplicationOutcomes(uint32_t peerId);
	std::vector<Event> takeEvents();

	/** Address clients can reach, valid while hosting. */
	NetEndpoint localEndpoint() const;
	/** Key of the hosted or joined server, for invitations. */
	std::string serverFingerprint() const;

   private:
	/** In order of appearance; `Away` alternates with `Joined`. */
	enum class PeerState {
		AwaitingLogin,
		AwaitingPassword,
		AwaitingIdentity,
		Joined,
		/** The link failed; the place is held until the deadline. */
		Away,
		Closing
	};

	struct Peer {
		uint32_t id = 0;
		NetEndpoint endpoint;
		std::unique_ptr<NetConnection> connection;
		PeerState state = PeerState::AwaitingLogin;
		std::string name;
		/** Held only until its verification begins. */
		SecretString password;
		/** What the login said about identity, until its verification begins. */
		std::string provider;
		std::vector<uint8_t> proof;
		SecretBytes<32> challenge;
		std::future<std::string> identification;
		/** Verified identity; empty for a guest. */
		std::string playerId;
		uint32_t linkNumber = 0;
		/** Decided fates not yet taken. */
		std::vector<NetConnection::Outcome> gameOutcomes;
		std::vector<NetConnection::Outcome> replicationOutcomes;
		/** Round trip according to the recording being repeated. */
		double recordedDelay = 0.0;
		/** Login, return, or closing deadline. */
		double deadline = 0.0;
	};
	struct LocalMessage {
		NetChannel channel = NetChannel::Unreliable;
		std::vector<uint8_t> bytes;
	};
	struct Verification {
		uint32_t peerId = 0;
		std::future<bool> result;
	};

	void requireOffline() const;
	/** Sorts the fates reported by a connection by the kind of message. */
	static void sortOutcomes(Peer& peer);
	void openSocket(const std::string& bindAddress, uint16_t port);
	void receiveDatagrams(double nowSeconds);
	/** Describes this server to somebody without a connection. */
	void answerQuestion(
			const NetEndpoint& from, const uint8_t* data, size_t size, double nowSeconds);
	/** Repeats what the recorded machine received in this frame. */
	void receiveRecorded(double nowSeconds);
	/** Notes the measured delay of a player, on which fair hits depend. */
	void recordDelay(const Peer& peer);
	Peer& addPeer(
			uint32_t id, const NetEndpoint& endpoint, const SessionKeys& keys, double nowSeconds);
	void dispatch(
			Peer& peer, NetChannel channel, const uint8_t* data, size_t size, double nowSeconds);
	void dispatchOnHost(Peer& peer, uint8_t kind, NetChannel channel, const uint8_t* data,
			size_t size, double nowSeconds);
	void dispatchOnClient(Peer& peer, uint8_t kind, NetChannel channel, const uint8_t* data,
			size_t size, double nowSeconds);
	void receiveLogin(Peer& peer, const uint8_t* data, size_t size, double nowSeconds);
	void advanceVerification(double nowSeconds);
	/** Begins and completes the verification of identities. */
	void advanceIdentification(double nowSeconds);
	void beginIdentification(Peer& peer, double nowSeconds);
	/** Applies bans, then admits the player or restores their place. */
	void enter(Peer& peer, double nowSeconds);
	void admit(Peer& peer, double nowSeconds);
	void welcome(Peer& peer);
	/** Hands the connection of `arriving` to the player whose place was held. */
	void resume(Peer& held, Peer& arriving, double nowSeconds);
	/** Reports that a player is back. */
	void announceReturn(Peer& peer);
	/**
	 * Keeps the place of a player whose link failed.
	 * @return False when the place is not held: the player has left.
	 */
	bool hold(Peer& peer, const std::string& reason, double nowSeconds);
	/** Forgets which peer an address belongs to, unless another took it over. */
	void releaseEndpoint(const Peer& peer);
	void requireHosting() const;
	/** Queues a message for every joined player except one. */
	void tellOthers(uint32_t exceptPeerId, const std::vector<uint8_t>& message);
	void beginClosing(Peer& peer, const std::string& reason, double nowSeconds);
	void removeDeparted(double nowSeconds);
	void announceDeparture(const Peer& peer, const std::string& reason);
	/** Wraps a checked message in its envelope and queues it for a joined peer. */
	void transmit(uint32_t peerId, uint8_t kind, NetChannel channel, const uint8_t* data,
			size_t size, uint32_t tag);
	void deliverLocalMessages();
	void advanceJoin(double nowSeconds);
	void finishHandshake(double nowSeconds);
	/** Begins to prove the local identity. */
	void beginProof(const SessionKeys& keys);
	/** Sends the login once the proof is there. */
	void advanceLogin();
	void pingClock(double nowSeconds);
	void endClientSession(const std::string& reason);
	void sendFarewells();
	void reset();

	std::unique_ptr<NetSocket> m_ownedSocket;
	NetSocket* m_injectedSocket = nullptr;
	/** Wraps whichever socket is in use. */
	std::unique_ptr<NetSimulator> m_socket;
	NetConditions m_conditions;
	MessageHandler m_handler;
	ReplicationHandler m_replicationHandler;
	std::map<std::string, std::shared_ptr<IdentityProvider>> m_providers;

	NetRole m_role = NetRole::Offline;
	uint32_t m_epoch = 0;
	ServerSettings m_settings;
	uint32_t m_localPeerId = kHostPeerId;
	std::map<uint32_t, std::string> m_roster;
	std::map<uint32_t, std::unique_ptr<Peer>> m_peers;	// a client's only entry is the host
	std::vector<Event> m_events;
	double m_now = 0.0;
	double m_simulationSeconds = 0.0;
	bool m_dispatching = false;
	bool m_polling = false;
	bool m_polled = false;
	std::unique_ptr<SessionRecorder> m_recorder;
	std::unique_ptr<SessionReplay> m_replay;
	std::optional<std::string> m_pendingEnd;  // session end requested during dispatch

	// Host
	std::unique_ptr<ServerIdentity> m_identity;
	std::unique_ptr<ServerHandshake> m_serverHandshake;
	std::unordered_map<NetEndpoint, uint32_t> m_peerByEndpoint;
	uint32_t m_nextPeerId = 1;
	std::optional<Verification> m_verification;
	std::unique_ptr<BanList> m_bans;
	std::unique_ptr<Whitelist> m_whitelist;
	CallLimiter m_answerLimit{1.0};
	/** Identity of the host's own player. */
	std::string m_hostPlayerId;
	std::vector<LocalMessage> m_localMessages;

	// Client
	JoinSettings m_join;
	bool m_joinStarted = false;
	bool m_admitted = false;
	double m_joinDeadline = 0.0;
	std::future<NetEndpoint> m_resolution;
	NetEndpoint m_serverEndpoint;
	std::unique_ptr<ClientHandshake> m_clientHandshake;
	std::future<std::vector<uint8_t>> m_proof;
	std::shared_ptr<IdentityProvider> m_temporaryIdentity;
	std::unique_ptr<KnownServers> m_knownServers;
	std::string m_knownServersFile;
	ServerPublicKey m_serverKey{};
	NetClock m_clock;
	double m_nextClockPing = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_NETSESSION_H
