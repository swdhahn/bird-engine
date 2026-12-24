#ifndef BIRD_APPLICATIONCONFIG_H
#define BIRD_APPLICATIONCONFIG_H

#include <optional>

#include "network/session/NetSession.h"
#include "network/session/ServerSettings.h"

namespace bird {

/** Choices an Application needs before it starts. */
struct ApplicationConfig {
	/**
	 * Runs without a window, renderer, UI, or audio device. The graphics
	 * pipeline, camera, and UI manager are then null.
	 */
	bool headless = false;
	/** Hosts this session from the start. Excludes `join`. */
	std::optional<ServerSettings> server;
	/** Joins this session from the start. Excludes `server`. */
	std::optional<JoinSettings> join;
};

}  // namespace bird

#endif	// BIRD_APPLICATIONCONFIG_H
