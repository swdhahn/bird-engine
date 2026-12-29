#include "ScriptThread.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace bird {

namespace {

std::atomic<std::thread::id> scriptThread{};
std::atomic<bool> abandoned{false};
std::mutex deferredMutex;
std::vector<std::pair<void*, ScriptDeleter>> deferred;

}  // namespace

void claimScriptThread() {
	scriptThread = std::this_thread::get_id();
	abandoned = false;
}

void abandonScriptThread() {
	abandoned = true;
}

bool deferToScriptThread(void* object, ScriptDeleter destroy) {
	if (abandoned) return true;
	const std::thread::id owner = scriptThread;
	if (owner == std::thread::id() || owner == std::this_thread::get_id()) return false;
	std::lock_guard<std::mutex> lock(deferredMutex);
	deferred.emplace_back(object, destroy);
	return true;
}

void destroyDeferred() {
	std::vector<std::pair<void*, ScriptDeleter>> ready;
	{
		std::lock_guard<std::mutex> lock(deferredMutex);
		ready.swap(deferred);
	}
	// Outside the lock: a destructor may take long.
	for (const auto& [object, destroy] : ready) destroy(object);
}

}  // namespace bird
