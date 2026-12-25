#include "DrawBatches.h"

namespace bird {

void DrawBatches::build(const std::vector<RenderItem>& items, DrawGrouping grouping) {
	m_batches.clear();
	m_open.clear();
	m_batchOf.resize(items.size());
	m_order.resize(items.size());
	for (size_t i = 0; i < items.size(); i++) {
		const RenderItem& item = items[i];
		if (grouping == DrawGrouping::ByMaterial && i > 0 &&
				item.material != items[i - 1].material) {
			m_open.clear();
		}
		uint32_t batch = static_cast<uint32_t>(m_batches.size());
		if (!item.isSkinned()) batch = m_open.try_emplace(item.mesh, batch).first->second;
		if (batch == m_batches.size()) m_batches.emplace_back();
		m_batches[batch].count++;
		m_batchOf[i] = batch;
	}
	uint32_t first = 0;
	for (DrawBatch& batch : m_batches) {
		batch.first = first;
		first += batch.count;
		batch.count = 0;
	}
	for (size_t i = 0; i < items.size(); i++) {
		DrawBatch& batch = m_batches[m_batchOf[i]];
		m_order[batch.first + batch.count++] = static_cast<uint32_t>(i);
	}
}

}  // namespace bird
