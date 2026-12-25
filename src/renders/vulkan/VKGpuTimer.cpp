#include "VKGpuTimer.h"

#include "../../diagnostics/Profiler.h"

namespace bird::vk {

VKGpuTimer::VKGpuTimer(std::shared_ptr<VKDevice> device) : m_device(std::move(device)) {
	if (m_device->capabilities().timestampPeriod <= 0.0f) return;
	VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
	info.queryType = VK_QUERY_TYPE_TIMESTAMP;
	info.queryCount = 2 * kMaxParts;
	check(vkCreateQueryPool(m_device->handle(), &info, nullptr, &m_queries), "vkCreateQueryPool");
}

VKGpuTimer::~VKGpuTimer() {
	VKDevice* device = m_device.get();
	device->retire([device, queries = m_queries] {
		vkDestroyQueryPool(device->handle(), queries, nullptr);
	});
}

void VKGpuTimer::writeTimestamp(VkCommandBuffer commands, uint32_t query) const {
	vkCmdWriteTimestamp2KHR(commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_queries, query);
}

void VKGpuTimer::begin(VkCommandBuffer commands, const char* name) {
	// Only tools that capture frames, and validation, provide labels.
	if (vkCmdBeginDebugUtilsLabelEXT) {
		VkDebugUtilsLabelEXT label{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
		label.pLabelName = name;
		vkCmdBeginDebugUtilsLabelEXT(commands, &label);
	}
	m_measuring = m_queries && m_parts.size() < kMaxParts;
	if (!m_measuring) return;
	const uint32_t query = 2 * static_cast<uint32_t>(m_parts.size());
	vkCmdResetQueryPool(commands, m_queries, query, 2);
	writeTimestamp(commands, query);
	m_parts.push_back(std::string("GPU ") + name);
}

void VKGpuTimer::end(VkCommandBuffer commands) {
	if (m_measuring) {
		writeTimestamp(commands, 2 * static_cast<uint32_t>(m_parts.size()) - 1);
	}
	m_measuring = false;
	if (vkCmdEndDebugUtilsLabelEXT) vkCmdEndDebugUtilsLabelEXT(commands);
}

void VKGpuTimer::collect() {
	if (m_parts.empty()) return;
	std::vector<uint64_t> ticks(2 * m_parts.size());
	const VkResult result = vkGetQueryPoolResults(m_device->handle(), m_queries, 0,
			static_cast<uint32_t>(ticks.size()), ticks.size() * sizeof(uint64_t), ticks.data(),
			sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
	if (result == VK_SUCCESS) {
		const double milliseconds = m_device->capabilities().timestampPeriod * 1e-6;
		for (size_t i = 0; i < m_parts.size(); i++) {
			const uint64_t begin = ticks[2 * i];
			const uint64_t end = ticks[2 * i + 1];
			if (end < begin) continue;
			diag::Profiler::get().recordSection(
					m_parts[i].c_str(), static_cast<double>(end - begin) * milliseconds);
		}
	}
	m_parts.clear();
}

}  // namespace bird::vk
