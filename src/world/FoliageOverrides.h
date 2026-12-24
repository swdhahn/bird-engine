#ifndef BIRD_WORLD_FOLIAGEOVERRIDES_H
#define BIRD_WORLD_FOLIAGEOVERRIDES_H

#include <cstdint>
#include <string>
#include <vector>

#include "../foliage/FoliageTypes.h"

namespace bird {

/** Painted changes to the foliage grown in one cell. */
struct FoliageOverrides {
	struct Prototype {
		/** Ids of grown instances that were erased, ascending. */
		std::vector<uint32_t> removed;
		/** Painted instances, with ids from kFirstPaintedId. */
		std::vector<FoliageInstance> added;
	};
	/** Grown ids stay below this, painted ones start here. */
	static constexpr uint32_t kFirstPaintedId = 0x80000000u;

	/** By palette index. */
	std::vector<Prototype> prototypes;

	bool isEmpty() const;

	/** Little-endian bytes of a `.foliage.bird` cell file. */
	std::vector<uint8_t> toBytes() const;
	/**
	 * @param source Name for error messages.
	 * @throws std::runtime_error on a bad magic or version, implausible
	 *         counts, non-finite values, truncation or trailing bytes.
	 */
	static FoliageOverrides parse(const std::vector<uint8_t>& bytes, const std::string& source);
};

}  // namespace bird

#endif	// BIRD_WORLD_FOLIAGEOVERRIDES_H
