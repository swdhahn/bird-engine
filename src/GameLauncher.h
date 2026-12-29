#ifndef BIRD_GAMELAUNCHER_H
#define BIRD_GAMELAUNCHER_H

#include <functional>

#include "ApplicationConfig.h"
#include "LaunchOptions.h"
#include "scene/components/Script.h"

namespace bird {

/**
 * Turns a command line into a configuration. Reads the password and the server's
 * settings, if any.
 *
 * @throws std::exception when one of those cannot be read.
 */
ApplicationConfig configureApplication(const LaunchOptions& options);

/** Starts the log file and the crash handler. */
void startDiagnostics();

/**
 * Runs a game until it quits, then closes the log. Ctrl+C and service managers
 * end a dedicated server cleanly meanwhile.
 *
 * @param config What to run; its resource directory becomes the process's.
 * @param script The game. The engine takes ownership.
 * @param release Called after the last frame, or after a failure to start,
 *                while the engine's objects still exist. May be empty.
 * @return The exit code for the process.
 */
int runGame(ApplicationConfig config, ScriptComponent* script,
			const std::function<void()>& release);

}  // namespace bird

#endif	// BIRD_GAMELAUNCHER_H
