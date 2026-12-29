#include "MainThread.h"

#ifdef __APPLE__

#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <unistd.h>

#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>

namespace bird {

namespace {

struct Handover {
	const std::function<void()>* work = nullptr;
	std::mutex mutex;
	std::condition_variable finished;
	bool done = false;
};

/** Never destroyed: the main thread may still use it while the process ends. */
Handover& handover() {
	static Handover& instance = *new Handover;
	return instance;
}

/** Where the main thread continues instead of its wait. */
[[noreturn]] void takeOver() {
	Handover& task = handover();
	(*task.work)();
	{
		std::lock_guard<std::mutex> lock(task.mutex);
		task.done = true;
	}
	task.finished.notify_one();
	for (;;) pause();
}

#if defined(__arm64__)
using ThreadState = arm_thread_state64_t;
constexpr thread_state_flavor_t kStateFlavor = ARM_THREAD_STATE64;
constexpr mach_msg_type_number_t kStateSize = ARM_THREAD_STATE64_COUNT;

uintptr_t programCounter(const ThreadState& state) {
	return arm_thread_state64_get_pc(state);
}

void redirect(ThreadState& state) {
	// Below the red zone of the frame that waits, and aligned as calls need it.
	const uintptr_t stack = (arm_thread_state64_get_sp(state) - 512) & ~uintptr_t{15};
	arm_thread_state64_set_sp(state, stack);
	arm_thread_state64_set_fp(state, 0);
	arm_thread_state64_set_lr_fptr(state, nullptr);
	arm_thread_state64_set_pc_fptr(state, &takeOver);
}
#else
using ThreadState = x86_thread_state64_t;
constexpr thread_state_flavor_t kStateFlavor = x86_THREAD_STATE64;
constexpr mach_msg_type_number_t kStateSize = x86_THREAD_STATE64_COUNT;

uintptr_t programCounter(const ThreadState& state) {
	return state.__rip;
}

void redirect(ThreadState& state) {
	// As after a call, which leaves the return address on an aligned stack.
	state.__rsp = ((state.__rsp - 512) & ~uint64_t{15}) - 8;
	state.__rbp = 0;
	state.__rip = reinterpret_cast<uint64_t>(&takeOver);
}
#endif

/** Whether code at this address is the system call of pthread_cond_wait(). */
bool waitsForCondition(uintptr_t address) {
	Dl_info info{};
	return dladdr(reinterpret_cast<const void*>(address), &info) != 0 && info.dli_sname &&
		   std::strstr(info.dli_sname, "psynch_cvwait") != nullptr;
}

/** @return Whether the main thread waited and now runs takeOver() instead. */
bool redirectMainThread(thread_act_t thread) {
	ThreadState state{};
	mach_msg_type_number_t size = kStateSize;
	const auto data = reinterpret_cast<thread_state_t>(&state);
	if (thread_get_state(thread, kStateFlavor, data, &size) != KERN_SUCCESS) return false;
	// Looked up while the thread runs: it may hold a lock that dladdr() needs.
	const uintptr_t waiting = programCounter(state);
	if (!waitsForCondition(waiting)) return false;

	if (thread_suspend(thread) != KERN_SUCCESS) return false;
	size = kStateSize;
	bool redirected = thread_get_state(thread, kStateFlavor, data, &size) == KERN_SUCCESS &&
					  programCounter(state) == waiting;
	if (redirected) {
		redirect(state);
		// Leaves the system call, whose result would overwrite the new state.
		redirected = thread_abort(thread) == KERN_SUCCESS &&
					 thread_set_state(thread, kStateFlavor, data, size) == KERN_SUCCESS;
	}
	thread_resume(thread);
	return redirected;
}

}  // namespace

void runOnMainThread(const std::function<void()>& work) {
	if (pthread_main_np()) {
		work();
		return;
	}
	Handover& task = handover();
	if (task.work != nullptr) throw std::runtime_error("the main thread is already taken");

	thread_act_array_t threads = nullptr;
	mach_msg_type_number_t count = 0;
	if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS || count == 0) {
		throw std::runtime_error("cannot find the main thread");
	}
	const thread_act_t mainThread = threads[0];	 // the oldest comes first
	task.work = &work;
	bool redirected = false;
	// Dart may still be on its way into the wait.
	for (int attempt = 0; attempt < 1000 && !redirected; attempt++) {
		if (attempt > 0) usleep(1000);
		redirected = redirectMainThread(mainThread);
	}
	for (mach_msg_type_number_t i = 0; i < count; i++) {
		mach_port_deallocate(mach_task_self(), threads[i]);
	}
	vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads),
				  count * sizeof(thread_act_t));
	if (!redirected) {
		task.work = nullptr;
		throw std::runtime_error("the main thread does not wait for the program");
	}
	std::unique_lock<std::mutex> lock(task.mutex);
	task.finished.wait(lock, [&task] { return task.done; });
}

}  // namespace bird

#else

namespace bird {

void runOnMainThread(const std::function<void()>& work) {
	work();
}

}  // namespace bird

#endif
