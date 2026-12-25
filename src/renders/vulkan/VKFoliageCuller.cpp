#include "VKFoliageCuller.h"

#include <algorithm>

#include "../../diagnostics/Profiler.h"
#include "VKContext.h"

namespace bird::vk {

namespace {

constexpr VkDeviceSize kCommandSize = sizeof(IndirectDrawCommand);
constexpr VkDeviceSize kRecordSize = sizeof(FoliageInstanceGpu);
constexpr VkDeviceSize kMinimumBytes = 64 * 1024;

}  // namespace

VKFoliageCuller::VKFoliageCuller(VKContext& context)
	: m_context(context), m_program({{"assets/shaders/foliage_cull.comp", COMPUTE}}) {}

void VKFoliageCuller::beginFrame() {
	m_batch.clear();
	m_instances.clear();
}

size_t VKFoliageCuller::add(const VKStorage& instances, const foliage::CullRun& run) {
	const size_t index = m_batch.add(run);
	m_instances.push_back(&instances);
	return index;
}

void VKFoliageCuller::reserve(std::unique_ptr<VKStorage>& buffer, VkDeviceSize size,
		VkBufferUsageFlags usage) const {
	if (buffer && buffer->size() >= size) return;
	const VkDeviceSize grown = buffer ? 2 * buffer->size() : kMinimumBytes;
	buffer = std::make_unique<VKStorage>(m_context.device(), std::max(size, grown),
			usage | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
					VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VKMemoryKind::Device);
}

void VKFoliageCuller::dispatch(VKCommands& commands) {
	if (m_batch.runs().empty()) return;
	PROFILE_SCOPE("FoliageGpuCull");
	const VkDeviceSize commandBytes = m_batch.commands().size() * kCommandSize;
	reserve(m_commands, commandBytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
	reserve(m_visible, m_batch.visibleCapacity() * kRecordSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

	VKFrameMemory& memory = m_context.frames().memory();
	const VKSlice segments = memory.elements(m_batch.segments());
	m_batch.place(static_cast<uint32_t>(segments.offset / sizeof(foliage::CullSegment)), 0, 0);
	const VKSlice runs = memory.elements(m_batch.runs());
	const auto firstRun = static_cast<uint32_t>(runs.offset / sizeof(foliage::GpuCullRun));
	const VKSlice initial = memory.vertices(m_batch.commands().data(), commandBytes);

	// The previous frame wrote both buffers and may still be drawing from them.
	commands.bufferBarrier(
			VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT |
					VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
			VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
			VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
			VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
	const VkBufferCopy region{initial.offset, 0, commandBytes};
	vkCmdCopyBuffer(commands.handle(), initial.buffer, m_commands->handle(), 1, &region);
	commands.bufferBarrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
			VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
	for (uint32_t i = 0; i < m_instances.size(); i++) {
		// The guaranteed group limit is 65535: over four million instances.
		const uint32_t run = firstRun + i;
		m_program.setPushConstants(&run, sizeof(run));
		commands.dispatch(m_program,
				{{m_instances[i], segments.storage, runs.storage, m_commands.get(),
						 m_visible.get()},
						nullptr},
				m_batch.groupCount(i), 1, 1);
	}
	commands.bufferBarrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
			VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
			VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT |
					VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
			VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT |
					VK_ACCESS_2_TRANSFER_READ_BIT);
}

void VKFoliageCuller::draw(
		VKCommands& commands, size_t run, uint32_t mesh, uint32_t instanceBinding) const {
	const foliage::GpuCullRun& gpu = m_batch.runs().at(run);
	commands.bindVertexBuffer(
			instanceBinding, m_visible->handle(), gpu.firstVisible * kRecordSize);
	commands.drawIndexedIndirect(m_commands->handle(),
			(VkDeviceSize{gpu.firstCommand} + mesh) * kCommandSize, 1, kCommandSize);
}

std::vector<uint32_t> VKFoliageCuller::readVisibleIds(size_t run) const {
	const foliage::GpuCullRun& gpu = m_batch.runs().at(run);
	const VKStorage copy(m_context.device(), kCommandSize + m_visible->size(),
			VK_BUFFER_USAGE_TRANSFER_DST_BIT, VKMemoryKind::Readback);
	const VkCommandBuffer commands = m_context.frames().commands().handle();
	const VkBufferCopy command{gpu.firstCommand * kCommandSize, 0, kCommandSize};
	vkCmdCopyBuffer(commands, m_commands->handle(), copy.handle(), 1, &command);
	const VkBufferCopy visible{0, kCommandSize, m_visible->size()};
	vkCmdCopyBuffer(commands, m_visible->handle(), copy.handle(), 1, &visible);
	m_context.device()->waitFor(m_context.frames().flush());
	copy.invalidate();
	const auto* bytes = static_cast<const uint8_t*>(copy.mapped());
	IndirectDrawCommand draw;
	std::memcpy(&draw, bytes, sizeof(draw));
	std::vector<FoliageInstanceGpu> records(draw.instanceCount);
	std::memcpy(records.data(), bytes + kCommandSize + gpu.firstVisible * kRecordSize,
			records.size() * kRecordSize);
	std::vector<uint32_t> ids;
	for (const FoliageInstanceGpu& record : records) ids.push_back(record.id);
	return ids;
}

}  // namespace bird::vk
