#include "MLGpuTimer.h"

#include <cstdio>
#include <cstdlib>

#include "../../platform/Log.h"

namespace bird::metal {

namespace {

constexpr uint32_t kSamplesPerPass = 4;
/** Passes beyond this many per frame are not timed. */
constexpr uint32_t kMaxPasses = 128;

id<MTLCounterSet> timestamps(id<MTLDevice> device) {
	for (id<MTLCounterSet> set in device.counterSets) {
		if ([set.name isEqualToString:MTLCommonCounterSetTimestamp]) return set;
	}
	return nil;
}

double milliseconds(uint64_t start, uint64_t end) {
	const bool valid = start != MTLCounterErrorValue && end != MTLCounterErrorValue && end > start;
	return valid ? static_cast<double>(end - start) * 1.0e-6 : 0.0;
}

}  // namespace

MLGpuTimer::MLGpuTimer(id<MTLDevice> device, uint32_t slots) {
	if (std::getenv("BIRD_ML_GPU_TIMES") == nullptr) return;
	id<MTLCounterSet> set = timestamps(device);
	if (set == nil || ![device supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary]) {
		platform::log(platform::LogLevel::Warning, "This GPU cannot time render passes");
		return;
	}
	MTLCounterSampleBufferDescriptor* description = [MTLCounterSampleBufferDescriptor new];
	description.counterSet = set;
	description.sampleCount = kMaxPasses * kSamplesPerPass;
	description.storageMode = MTLStorageModeShared;
	m_slots.resize(slots);
	for (Slot& slot : m_slots) {
		slot.samples = [device newCounterSampleBufferWithDescriptor:description error:nil];
	}
}

void MLGpuTimer::time(MTLRenderPassDescriptor* pass, const char* name) {
	if (m_slots.empty()) return;
	Slot& slot = m_slots[m_slot];
	if (slot.passes.size() >= kMaxPasses) return;
	const NSUInteger first = slot.passes.size() * kSamplesPerPass;
	MTLRenderPassSampleBufferAttachmentDescriptor* target = pass.sampleBufferAttachments[0];
	target.sampleBuffer = slot.samples;
	target.startOfVertexSampleIndex = first;
	target.endOfVertexSampleIndex = first + 1;
	target.startOfFragmentSampleIndex = first + 2;
	target.endOfFragmentSampleIndex = first + 3;
	slot.passes.emplace_back(name);
}

void MLGpuTimer::beginFrame(uint32_t index, id<MTLCommandBuffer> finished) {
	if (m_slots.empty()) return;
	m_slot = index;
	Slot& slot = m_slots[index];
	if (finished != nil && !slot.passes.empty()) {
		NSData* data = [slot.samples
				resolveCounterRange:NSMakeRange(0, slot.passes.size() * kSamplesPerPass)];
		const auto* samples = static_cast<const MTLCounterResultTimestamp*>(data.bytes);
		for (size_t i = 0; samples != nullptr && i < slot.passes.size(); i++, samples += 4) {
			Total& total = m_totals[slot.passes[i]];
			total.vertexMs += milliseconds(samples[0].timestamp, samples[1].timestamp);
			total.fragmentMs += milliseconds(samples[2].timestamp, samples[3].timestamp);
		}
		// Frames overlap on the GPU, so only their distance is their cost.
		if (m_lastEnd > 0.0) m_frameMs += (finished.GPUEndTime - m_lastEnd) * 1000.0;
		m_lastEnd = finished.GPUEndTime;
		if (++m_frames == kReportFrames) report();
	}
	slot.passes.clear();
}

void MLGpuTimer::report() {
	char line[128];
	std::snprintf(line, sizeof(line), "GPU frame every %.2f ms (pass: vertex + fragment)",
			m_frameMs / m_frames);
	std::string text = line;
	for (const auto& [name, total] : m_totals) {
		std::snprintf(line, sizeof(line), "\n  %-20s %6.2f + %6.2f", name.c_str(),
				total.vertexMs / m_frames, total.fragmentMs / m_frames);
		text += line;
	}
	std::fprintf(stderr, "%s\n", text.c_str());
	m_totals.clear();
	m_frameMs = 0.0;
	m_frames = 0;
}

}  // namespace bird::metal
