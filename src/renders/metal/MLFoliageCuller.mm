#include "MLFoliageCuller.h"

#include <algorithm>
#include <stdexcept>

#include "../../diagnostics/Profiler.h"

namespace bird::metal {

namespace {

/** Instances per threadgroup, as in foliage_cull.comp. */
constexpr uint32_t kGroupSize = 64;
constexpr size_t kMinimumVisibleBytes = 1024 * 1024;

static_assert(sizeof(IndirectDrawCommand) == sizeof(MTLDrawIndexedPrimitivesIndirectArguments),
		"the engine's indirect commands must be Metal's");

/** Buffer slot of a storage block of foliage_cull.comp. */
constexpr NSUInteger storageSlot(uint32_t binding) {
	return slots::kFirstStream + binding;
}

}  // namespace

MLFoliageCuller::MLFoliageCuller() : m_program({{"assets/shaders/foliage_cull.comp", COMPUTE}}) {}

void MLFoliageCuller::beginFrame() {
	m_runs.clear();
	m_instances.clear();
	m_segmentCounts.clear();
	m_segments.clear();
	m_commands.clear();
	m_visibleCount = 0;
}

FoliageCullOutput MLFoliageCuller::add(const FoliageCullRun& run) {
	if (run.instances == nil || run.drawCount == 0 || run.indexCounts.empty()) {
		throw std::invalid_argument("MLFoliageCuller: a run needs a buffer, draws and meshes");
	}
	GpuRun gpu;
	std::copy(run.frustum.planes.begin(), run.frustum.planes.end(), gpu.planes.begin());
	gpu.cameraPosition = Vector4(run.cameraPosition, 0.0f);
	gpu.systemOrigin = Vector4(run.systemOrigin, 0.0f);
	gpu.lodBand = run.lodBand;
	gpu.density = run.density;
	gpu.sphere = run.sphere;
	gpu.firstSegment = static_cast<uint32_t>(m_segments.size());
	gpu.firstVisible = m_visibleCount;
	gpu.firstCommand = static_cast<uint32_t>(m_commands.size());
	gpu.commandCount = static_cast<uint32_t>(run.indexCounts.size());
	for (size_t i = 0; i < run.drawCount; i++) {
		const FoliageDraw& draw = run.draws[i];
		for (uint32_t done = 0; done < draw.instanceCount; done += kGroupSize) {
			m_segments.push_back(
					{draw.firstInstance + done, std::min(kGroupSize, draw.instanceCount - done)});
		}
		m_visibleCount += draw.instanceCount;
	}
	for (uint32_t indices : run.indexCounts) m_commands.push_back({indices, 0, 0, 0, 0});
	m_segmentCounts.push_back(static_cast<uint32_t>(m_segments.size()) - gpu.firstSegment);
	m_instances.push_back(run.instances);
	m_runs.push_back(gpu);
	return {gpu.firstVisible, gpu.firstCommand};
}

void MLFoliageCuller::dispatch() {
	if (m_runs.empty()) return;
	PROFILE_SCOPE("FoliageGpuCull");
	MLContext& context = MLContext::current();
	MLFrameArena& arena = context.arena();
	const auto upload = [&arena](const auto& values) {
		return arena.upload(values.data(), values.size() * sizeof(values[0]));
	};
	const MLSlice segments = upload(m_segments);
	const MLSlice runs = upload(m_runs);
	m_commandSlice = upload(m_commands);

	__strong id<MTLBuffer>& visible = m_visible[context.frame() % m_visible.size()];
	const size_t visibleBytes = size_t{m_visibleCount} * sizeof(FoliageInstanceGpu);
	if (visible == nil || visible.length < visibleBytes) {
		visible = [context.device()
				newBufferWithLength:std::max(visibleBytes + visibleBytes / 2, kMinimumVisibleBytes)
							options:MTLResourceStorageModePrivate];
		if (visible == nil) throw std::runtime_error("MLFoliageCuller: out of memory");
		visible.label = @"Visible foliage";
	}
	m_visibleSlice = {visible, 0};

	// Runs write disjoint ranges, so their dispatches need no order.
	id<MTLComputeCommandEncoder> encoder = [context.commandBuffer()
			computeCommandEncoderWithDispatchType:MTLDispatchTypeConcurrent];
	encoder.label = @"Foliage culling";
	[encoder setComputePipelineState:m_program.computePipeline()];
	[encoder setBuffer:segments.buffer offset:segments.offset atIndex:storageSlot(1)];
	[encoder setBuffer:runs.buffer offset:runs.offset atIndex:storageSlot(2)];
	[encoder setBuffer:m_commandSlice.buffer offset:m_commandSlice.offset atIndex:storageSlot(3)];
	[encoder setBuffer:visible offset:0 atIndex:storageSlot(4)];
	for (uint32_t run = 0; run < m_runs.size(); run++) {
		[encoder setBuffer:m_instances[run] offset:0 atIndex:storageSlot(0)];
		m_program.setPushConstants(&run, sizeof(run));
		[encoder setBytes:m_program.pushConstants()
				   length:m_program.pushConstantBytes()
				  atIndex:slots::kPushConstants];
		[encoder dispatchThreadgroups:MTLSizeMake(m_segmentCounts[run], 1, 1)
				threadsPerThreadgroup:MTLSizeMake(kGroupSize, 1, 1)];
	}
	[encoder endEncoding];
}

}  // namespace bird::metal
