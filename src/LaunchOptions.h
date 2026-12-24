#ifndef BIRD_LAUNCHOPTIONS_H
#define BIRD_LAUNCHOPTIONS_H

#include <optional>
#include <string>
#include <vector>

#include "network/session/NetSession.h"

namespace bird {

/** The command line of the Bird executable, validated. */
struct LaunchOptions {
	/** Game library or Dart script. */
	std::string application;
	std::string resourceDirectory;
	/** Settings file of a dedicated server. */
	std::optional<std::string> serverSettingsFile;
	/** Server to join. Its password is still to be read from one of the sources below. */
	std::optional<JoinSettings> join;
	/** File that holds the password. Never the password itself: others can read arguments. */
	std::optional<std::string> passwordFile;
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
