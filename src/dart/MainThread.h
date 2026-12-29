#ifndef BIRD_DART_MAIN_THREAD_H
#define BIRD_DART_MAIN_THREAD_H

#include <functional>

namespace bird {

/**
 * Runs a function on the main thread of a program made by `dart compile exe` and
 * waits for it. macOS allows windows on that thread only, but Dart runs programs
 * on another one, while the main thread waits for them to end.
 *
 * The main thread is taken out of that wait for good, so this works once, and the
 * process must end through exit(). On the main thread itself, and on systems
 * other than macOS, the function is simply called.
 *
 * @param work Must not throw.
 * @throws std::runtime_error When the main thread does not wait as expected.
 */
void runOnMainThread(const std::function<void()>& work);

}  // namespace bird

#endif	// BIRD_DART_MAIN_THREAD_H
