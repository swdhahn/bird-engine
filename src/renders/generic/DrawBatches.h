#ifndef BIRD_DRAW_BATCHES_H
#define BIRD_DRAW_BATCHES_H

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "RenderQueue.h"

namespace bird {

/** Items that show one mesh, so a single instanced draw can show them all. */
struct DrawBatch {
	/** First of the batch in DrawBatches::order(). */
	uint32_t first = 0;
	uint32_t count = 0;
};

/** What the items of a batch must share besides their mesh. */
enum class DrawGrouping : uint8_t {
	/** The material; materials follow each other as in the list. */
	ByMaterial,
	/** Nothing, for passes that ignore materials. */
	ByMesh
};

/**
 * Groups draws for instancing. Batches follow each other as their first items
 * do, so a list sorted by distance stays roughly sorted, and the items of one
 * batch keep their order. Skinned items, whose joints differ, get a batch each.
 */
class DrawBatches {
   public:
	/** O(n). Keeps the memory of earlier calls. */
	void build(const std::vector<RenderItem>& items, DrawGrouping grouping);

	/** Indices of the items, batch after batch. */
	const std::vector<uint32_t>& order() const {
		return m_order;
	}
	const std::vector<DrawBatch>& batches() const {
		return m_batches;
	}

   private:
	std::vector<uint32_t> m_order;
	std::vector<DrawBatch> m_batches;
	/** Batch of each item. */
	std::vector<uint32_t> m_batchOf;
	/** Batch that further items with a mesh join. */
	std::unordered_map<const Mesh*, uint32_t> m_open;
};

}  // namespace bird

#endif	// BIRD_DRAW_BATCHES_H
