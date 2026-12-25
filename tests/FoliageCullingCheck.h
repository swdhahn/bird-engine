#ifndef BIRD_TESTS_FOLIAGECULLINGCHECK_H
#define BIRD_TESTS_FOLIAGECULLINGCHECK_H

#include <functional>
#include <vector>

#include "foliage/FoliageCullBatch.h"

/** Culls one run on the GPU. Returns the ids of the instances it kept. */
using FoliageCullerUnderTest = std::function<std::vector<uint32_t>(
		const std::vector<bird::FoliageInstanceGpu>& instances, const bird::foliage::CullRun& run)>;

/**
 * Expects a culler to keep exactly what the instanced path would show, for
 * views in several directions. Needs a graphics context.
 */
void checkFoliageCulling(const FoliageCullerUnderTest& culler);

#endif	// BIRD_TESTS_FOLIAGECULLINGCHECK_H
