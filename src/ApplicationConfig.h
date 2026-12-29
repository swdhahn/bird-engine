#ifndef BIRD_APPLICATIONCONFIG_H
#define BIRD_APPLICATIONCONFIG_H

#include <optional>
#include <string>

#include "network/session/NetSession.h"
#include "network/session/ServerSettings.h"
#include "renders/GraphicsConstants.h"

namespace bird {

/** Choices an Application needs before it starts. */
struct ApplicationConfig {
	/**
	 * Runs without a window, renderer, UI, or audio device. The graphics
	 * pipeline, camera, and UI manager are then null.
	 */
	bool headless = false;
	/** Graphics API to draw with; ignored when headless. */
	GraphicsPipelineType renderer = GRAPHICS_PIPELINE_OPENGL;
	/** Hosts this session from the start. Excludes `join`. */
	std::optional<ServerSettings> server;
	/** Joins this session from the start. Excludes `server`. */
	std::optional<JoinSettings> join;
	/** Records the session above into this new file; see NetSession::record(). */
	std::string recordingFile;
	/** Repeats this recording instead of hosting or joining, then quits. */
	std::string replayFile;
	/** Game library or script, as given on the command line; test players run the same. */
	std::string application;
	/** The running program is itself the game, so no argument names `application`. */
	bool isProgram = false;
	std::string resourceDirectory;
};

}  // namespace bird

#endif	// BIRD_APPLICATIONCONFIG_H
