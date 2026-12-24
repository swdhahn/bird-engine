#ifndef BIRD_CLOCK_H
#define BIRD_CLOCK_H

namespace bird::platform {

/**
 * @return Seconds on a monotonic clock that never jumps with wall time;
 *         only differences between two readings are meaningful.
 */
double now();

/**
 * Suspends the calling thread for about this long, with millisecond precision
 * where the system offers it. Non-positive durations return at once.
 */
void sleep(double seconds);

}  // namespace bird::platform

#endif	// BIRD_CLOCK_H
