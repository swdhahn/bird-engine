#ifndef BIRD_LOCALPLAYTEST_H
#define BIRD_LOCALPLAYTEST_H

#include <vector>

#include "ApplicationConfig.h"
#include "platform/ChildProcess.h"

namespace bird {

/**
 * Further copies of the running game that join this one as players, to try
 * multiplayer on a single computer. Ending this object ends the copies.
 */
class LocalPlaytest {
   public:
	static constexpr int kMaxPlayers = 8;

	/**
	 * Hosts for this computer only when no session exists, then starts the copies.
	 * @param session Must outlive this object.
	 * @param config Names the application that the copies run.
	 * @throws std::invalid_argument unless `players` lies within 1..kMaxPlayers.
	 * @throws std::logic_error on a client, when the session has a password,
	 *         or when the application is unknown.
	 * @throws std::runtime_error when a copy cannot start.
	 */
	LocalPlaytest(NetSession& session, const ApplicationConfig& config, int players);
	/** Also ends the session, if this object began it. */
	~LocalPlaytest();

	LocalPlaytest(const LocalPlaytest&) = delete;
	LocalPlaytest& operator=(const LocalPlaytest&) = delete;

   private:
	NetSession& m_session;
	bool m_hosting = false;
	std::vector<platform::ChildProcess> m_players;
};

}  // namespace bird

#endif	// BIRD_LOCALPLAYTEST_H
