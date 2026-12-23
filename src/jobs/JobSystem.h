#ifndef BIRD_JOBS_JOBSYSTEM_H
#define BIRD_JOBS_JOBSYSTEM_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace bird {

/** Shared flag asking a running job to stop early. Copies refer to one flag. */
class CancellationToken {
   public:
	void cancel() const {
		m_cancelled->store(true, std::memory_order_relaxed);
	}
	bool isCancelled() const {
		return m_cancelled->load(std::memory_order_relaxed);
	}

   private:
	std::shared_ptr<std::atomic<bool>> m_cancelled = std::make_shared<std::atomic<bool>>(false);
};

/**
 * Runs CPU work on background threads, oldest job first. Jobs must not touch
 * the renderer or a live scene; the owner polls the returned future.
 *
 * With zero workers (the default on the Web, which has no threads) jobs wait
 * until the owner calls runOne(), so callers need no second code path.
 */
class JobSystem {
   public:
	/** @param workers Threads to start; 0 leaves all work to runOne(). */
	explicit JobSystem(uint32_t workers = defaultWorkerCount());
	/** Finishes running jobs and drops waiting ones (their futures break). */
	~JobSystem();
	JobSystem(const JobSystem&) = delete;
	JobSystem& operator=(const JobSystem&) = delete;

	/** Processor count minus one, at least 1 and at most 8; 0 without threads. */
	static uint32_t defaultWorkerCount();

	uint32_t getWorkerCount() const {
		return static_cast<uint32_t>(m_workers.size());
	}

	/**
	 * Queues a job. O(1).
	 * @return Its result, or the exception it threw.
	 */
	template <typename Job>
	std::future<std::invoke_result_t<Job>> submit(Job job) {
		auto task =
				std::make_shared<std::packaged_task<std::invoke_result_t<Job>()>>(std::move(job));
		auto result = task->get_future();
		enqueue([task] { (*task)(); });
		return result;
	}

	/** Runs the oldest waiting job on this thread. @return False when none waits. */
	bool runOne();

   private:
	void enqueue(std::function<void()> job);
	void work();

	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::deque<std::function<void()>> m_queue;
	bool m_stopping = false;
	std::vector<std::thread> m_workers;
};

}  // namespace bird

#endif	// BIRD_JOBS_JOBSYSTEM_H
