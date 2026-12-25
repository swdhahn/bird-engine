#ifndef BIRD_VK_FOLIAGE_CULLER_H
#define BIRD_VK_FOLIAGE_CULLER_H

#include <memory>
#include <vector>

#include "../../foliage/FoliageCullBatch.h"
#include "VKCommands.h"

namespace bird::vk {

/**
 * Culls foliage instances with a compute shader and writes the indirect
 * draws of those left.
 *
 * Per frame: beginFrame(), add() the runs of every view, dispatch() once,
 * then draw() each run in any order. All views are culled together, so the
 * GPU waits once. O(chunks) on the CPU, O(instances) on the GPU.
 */
class VKFoliageCuller {
   public:
	explicit VKFoliageCuller(VKContext& context);

	void beginFrame();
	/**
	 * Adds a run.
	 * @param instances The FoliageInstanceGpu records drawn.
	 * @return Its index for draw().
	 * @throws std::invalid_argument for a run without draws or meshes.
	 */
	size_t add(const VKStorage& instances, const foliage::CullRun& run);
	/** Culls every run, outside of rendering. */
	void dispatch(VKCommands& commands);
	/**
	 * Draws one mesh of a run with the program and mesh bound.
	 * @param instanceBinding Vertex binding that receives the instances.
	 */
	void draw(VKCommands& commands, size_t run, uint32_t mesh, uint32_t instanceBinding) const;

	/** Ids of a run's survivors, unordered. Waits for the GPU: for tests only. */
	std::vector<uint32_t> readVisibleIds(size_t run) const;

   private:
	/** Makes a buffer hold at least `size` bytes, losing its contents. */
	void reserve(std::unique_ptr<VKStorage>& buffer, VkDeviceSize size,
			VkBufferUsageFlags usage) const;

	VKContext& m_context;
	VKShader m_program;
	foliage::CullBatch m_batch;
	std::vector<const VKStorage*> m_instances;
	std::unique_ptr<VKStorage> m_commands;
	std::unique_ptr<VKStorage> m_visible;
};

}  // namespace bird::vk

#endif	// BIRD_VK_FOLIAGE_CULLER_H
