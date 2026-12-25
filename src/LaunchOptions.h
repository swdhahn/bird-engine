#ifndef BIRD_LAUNCHOPTIONS_H
#define BIRD_LAUNCHOPTIONS_H

#include <optional>
#include <string>
#include <vector>

#include "network/session/NetSession.h"
#include "renders/GraphicsConstants.h"

namespace bird {

/** The command line of the Bird executable, validated. */
struct LaunchOptions {
	/** Game library or Dart script. */
	std::string application;
	std::string resourceDirectory;
	/** Graphics API to draw with. */
	GraphicsPipelineType renderer = GRAPHICS_PIPELINE_OPENGL;
	/** Settings file of a dedicated server. */
	std::optional<std::string> serverSettingsFile;
	/** Settings file of a list service, which runs without an application. */
	std::optional<std::string> directorySettingsFile;
	/** Server to join. Its password is still to be read from one of the sources below. */
	std::optional<JoinSettings> join;
	/** File that holds the password. Never the password itself: others can read arguments. */
	std::optional<std::string> passwordFile;
	/** New file that records the session. */
	std::string recordingFile;
	/** Recording to repeat. */
	std::string replayFile;
	/** Ask for the password on the terminal. */
	bool askPassword = false;

	/** One-line summary of the accepted arguments. */
	static const char* usage();

	/**
	 * @param arguments Command line without the program name.
	 * @throws std::invalid_argument naming the offending argument.
	 */
	static LaunchOptions parse(const std::vector<std::string>& arguments);
};

}  // namespace bird

#endif	// BIRD_LAUNCHOPTIONS_H
