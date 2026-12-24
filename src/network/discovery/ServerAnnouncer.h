#ifndef BIRD_NETWORK_DISCOVERY_SERVERANNOUNCER_H
#define BIRD_NETWORK_DISCOVERY_SERVERANNOUNCER_H

#include <cstdint>
#include <memory>

#include "../session/NetSession.h"

namespace bird {

/**
 * Keeps a public server listed at the service that ServerSettings::directory
 * names, for as long as it hosts. Reconnects by itself, ever more slowly.
 */
class ServerAnnouncer {
   public:
	/**
	 * @param server Must outlive this object.
	 * @param socket Replaces the operating system's in tests. Must outlive this object.
	 */
	explicit ServerAnnouncer(const NetSession& server, NetSocket* socket = nullptr);

	/** Call once per frame. Nothing happens unless the settings request it. */
	void update(double nowSeconds);

	/** Whether the service reached this server from outside. */
	bool listed() const {
		return m_listed;
	}

   private:
	void connect(double nowSeconds);
	void announce();
	void hear(const uint8_t* data, size_t size);

	const NetSession& m_server;
	NetSocket* m_socket;
	std::unique_ptr<NetSession> m_link;
	uint32_t m_epoch = 0;
	bool m_listed = false;
	/** Set once the owner knows that the server cannot be reached. */
	bool m_warned = false;
	double m_nextUpdate = 0.0;
	double m_nextAttempt = 0.0;
	double m_pause = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_DISCOVERY_SERVERANNOUNCER_H
