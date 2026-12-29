#ifndef BIRD_DART_HOST_H
#define BIRD_DART_HOST_H

namespace bird {

class Scene;

/**
 * Where the Dart code of a game runs. DartRuntime runs a script in the embedded
 * virtual machine; DartCompiledHost calls a program that was compiled ahead of
 * time and that itself started the engine.
 */
class DartHost {
   public:
	virtual ~DartHost() = default;

	/** Lets the game build `scene`. Errors of the game are logged. */
	virtual void enterGame(Scene& scene) = 0;

	/** Lets the game clean up, if it wants to. Errors of the game are logged. */
	virtual void leaveGame() = 0;

	/**
	 * Completes whatever became due since the last call: timers, input and
	 * output, and futures. Also destroys what Dart's garbage collector has
	 * released since then. Call once per frame, on the thread that runs
	 * scripts; nothing asynchronous proceeds otherwise.
	 */
	virtual void pumpMessages() = 0;
};

}  // namespace bird

#endif	// BIRD_DART_HOST_H
