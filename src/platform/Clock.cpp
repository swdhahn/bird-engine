#include "Clock.h"

#include <chrono>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace bird::platform {

double now() {
	using Seconds = std::chrono::duration<double>;
	return std::chrono::duration_cast<Seconds>(
			   std::chrono::steady_clock::now().time_since_epoch())
		.count();
}

void sleep(double seconds) {
	if (!(seconds > 0.0)) return;
#ifdef _WIN32
	// Sleep() rounds up to the 15.6 ms scheduler period, longer than most steps.
	struct Timer {
		HANDLE handle = CreateWaitableTimerExW(
				nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		~Timer() {
			if (handle != nullptr) CloseHandle(handle);
		}
	};
	thread_local Timer timer;
	LARGE_INTEGER due;
	due.QuadPart = -static_cast<LONGLONG>(seconds * 1e7);  // relative, in 100 ns units
	if (timer.handle != nullptr &&
			SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE)) {
		WaitForSingleObject(timer.handle, INFINITE);
		return;
	}
#endif
	std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

}  // namespace bird::platform
