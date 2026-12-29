#ifndef BIRD_SCRIPT_THREAD_H
#define BIRD_SCRIPT_THREAD_H

namespace bird {

/** Destroys one engine object. */
using ScriptDeleter = void (*)(void* object);

/**
 * Declares the calling thread to be the one that runs scripts, and thus the one
 * that may destroy engine objects.
 */
void claimScriptThread();

/**
 * Hands an object over to the script thread. Dart's garbage collector calls
 * finalizers on threads of its own, where there is no graphics context and
 * where the engine's state may be in use elsewhere.
 *
 * @param object What to destroy.
 * @param destroy Called with the object by destroyDeferred().
 * @return False on the script thread, and while no thread is claimed: the
 *         caller then destroys the object itself.
 */
bool deferToScriptThread(void* object, ScriptDeleter destroy);

/**
 * Declares that the engine has ended: objects released from now on, on any
 * thread, are left to the end of the process, because the window is gone and
 * with it the graphics context they would need.
 */
void abandonScriptThread();

/** Destroys what other threads handed over. Call on the script thread. */
void destroyDeferred();

}  // namespace bird

#endif	// BIRD_SCRIPT_THREAD_H
