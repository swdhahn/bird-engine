#ifndef BIRD_DART_COMPILED_HOST_H
#define BIRD_DART_COMPILED_HOST_H

#include <cstdint>

#include "DartHost.h"
#include "DartScriptComponent.h"

extern "C" {

/** Functions of a game that was compiled ahead of time. None may throw. */
struct BirdCompiledGame {
	/** Builds the scene at this address. */
	void (*enter)(int64_t scene);
	/** Cleans up after the last frame. */
	void (*leave)();
	/** Runs the microtasks that callbacks from the engine have scheduled. */
	void (*drainMicrotasks)();
};

/**
 * Runs the engine for a Dart program compiled with `dart compile exe`, until the
 * window closes. The program calls this on the thread of its isolate, outside
 * any asynchronous code, and must end soon after: the engine cannot start again.
 *
 * @param argc Number of arguments.
 * @param argv Command line without the program's name; as for Bird, but
 *             without the application.
 * @param game The game's functions; used during the call only.
 * @return The exit code for the process.
 */
BIRD_DART_C_API int32_t bird_runCompiledGame(
	int32_t argc, const char* const* argv, const BirdCompiledGame* game);

}  // extern "C"

namespace bird {

/** Calls a game that was compiled ahead of time. Its isolate is always current. */
class DartCompiledHost : public DartHost {
   public:
	/** Takes over the messages of the current isolate. */
	explicit DartCompiledHost(const BirdCompiledGame& game);

	void enterGame(Scene& scene) override;
	void leaveGame() override;
	void pumpMessages() override;

   private:
	BirdCompiledGame m_game;
};

}  // namespace bird

#endif	// BIRD_DART_COMPILED_HOST_H
