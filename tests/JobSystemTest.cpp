#include <gtest/gtest.h>

#include <atomic>
#include <stdexcept>
#include <vector>

#include "jobs/JobSystem.h"

using namespace bird;

TEST(JobSystem, RunsEveryJobAndReturnsResults) {
	JobSystem jobs(4);
	EXPECT_EQ(jobs.getWorkerCount(), 4u);
	std::vector<std::future<int>> results;
	for (int i = 0; i < 200; i++) results.push_back(jobs.submit([i] { return i * i; }));
	for (int i = 0; i < 200; i++) EXPECT_EQ(results[static_cast<size_t>(i)].get(), i * i);
}

TEST(JobSystem, DeliversExceptions) {
	JobSystem jobs(1);
	auto result = jobs.submit([]() -> int { throw std::runtime_error("broken"); });
	EXPECT_THROW(result.get(), std::runtime_error);
}

TEST(JobSystem, WithoutWorkersTheOwnerRunsJobsInOrder) {
	JobSystem jobs(0);
	std::vector<int> order;
	for (int i = 0; i < 3; i++) jobs.submit([&order, i] { order.push_back(i); });
	EXPECT_TRUE(order.empty());
	while (jobs.runOne()) {
	}
	EXPECT_EQ(order, (std::vector<int>{0, 1, 2}));
}

TEST(JobSystem, DestructionDropsWaitingJobs) {
	std::future<void> waiting;
	{
		JobSystem jobs(0);
		waiting = jobs.submit([] {});
	}
	EXPECT_THROW(waiting.get(), std::future_error);
}

TEST(JobSystem, CancellationReachesCopies) {
	CancellationToken token;
	const CancellationToken copy = token;
	EXPECT_FALSE(copy.isCancelled());
	token.cancel();
	EXPECT_TRUE(copy.isCancelled());
	EXPECT_FALSE(CancellationToken().isCancelled());
}
