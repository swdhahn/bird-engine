#include "JobSystem.h"

#include <algorithm>

namespace bird {

uint32_t JobSystem::defaultWorkerCount() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
	return 0;
#else
	return std::clamp(std::thread::hardware_concurrency(), 2u, 9u) - 1u;
#endif
}

JobSystem::JobSystem(uint32_t workers) {
	m_workers.reserve(workers);
	for (uint32_t i = 0; i < workers; i++) m_workers.emplace_back([this] { work(); });
}

JobSystem::~JobSystem() {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stopping = true;
		m_queue.clear();
	}
	m_wake.notify_all();
	for (std::thread& worker : m_workers) worker.join();
}

void JobSystem::enqueue(std::function<void()> job) {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_queue.push_back(std::move(job));
	}
	m_wake.notify_one();
}

bool JobSystem::runOne() {
	std::function<void()> job;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_queue.empty()) return false;
		job = std::move(m_queue.front());
		m_queue.pop_front();
	}
	job();
	return true;
}

void JobSystem::work() {
	for (;;) {
		std::function<void()> job;
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_wake.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
			if (m_stopping) return;
			job = std::move(m_queue.front());
			m_queue.pop_front();
		}
		job();
	}
}

}  // namespace bird
