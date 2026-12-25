#include "MLContext.h"

#include <algorithm>
#include <stdexcept>
#include <string>

#include "../../platform/Log.h"

namespace bird::metal {

namespace {

/** Staged memory after which uploads are submitted instead of collected. */
constexpr size_t kStagedBytesLimit = 64 * 1024 * 1024;
/** Zeros in defaults(); the largest uniform block is 12 KB (skinning). */
constexpr size_t kZeroBytes = 64 * 1024;

id<MTLDevice> findDevice() {
	if (@available(macOS 13.0, *)) {
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		if ([device supportsFamily:MTLGPUFamilyApple7]) return device;
	}
	return nil;
}

void reportFailure(id<MTLCommandBuffer> commands) {
	if (commands.error == nil) return;
	platform::log(platform::LogLevel::Error,
			std::string("Metal command buffer failed: ") +
					commands.error.localizedDescription.UTF8String);
}

}  // namespace

bool MLContext::isAvailable() {
	@autoreleasepool {
		static const bool available = findDevice() != nil;
		return available;
	}
}

MLContext& MLContext::current() {
	static MLContext* context = new MLContext();
	return *context;
}

MLContext::MLContext() : m_completed(std::make_shared<std::atomic<uint64_t>>(0)) {
	@autoreleasepool {
		m_device = findDevice();
		if (m_device == nil) {
			throw std::runtime_error("The Metal renderer needs an Apple GPU and macOS 13 or newer.");
		}
		m_queue = [m_device newCommandQueue];
		for (FrameSlot& slot : m_slots) slot.arena = std::make_unique<MLFrameArena>(m_device);
		m_timer = std::make_unique<MLGpuTimer>(m_device, kFramesInFlight);
		createFallbacks();
	}
}

void MLContext::createFallbacks() {
	m_defaults = [m_device newBufferWithLength:kZerosOffset + kZeroBytes
									   options:MTLResourceStorageModeShared];
	m_defaults.label = @"Defaults";
	static_cast<float*>(m_defaults.contents)[3] = 1.0f;

	const uint8_t black[4] = {0, 0, 0, 255};
	id<MTLBuffer> pixel = stage(black, sizeof(black));
	const float farthest = 1.0f;
	id<MTLBuffer> depthPixel = stage(&farthest, sizeof(farthest));
	const auto create = [this](MTLTextureType type, MTLPixelFormat format, id<MTLBuffer> source) {
		MTLTextureDescriptor* description = [MTLTextureDescriptor new];
		description.textureType = type;
		description.pixelFormat = format;
		description.storageMode = MTLStorageModePrivate;
		id<MTLTexture> texture = [m_device newTextureWithDescriptor:description];
		texture.label = @"Fallback";
		for (NSUInteger face = 0; face < (type == MTLTextureTypeCube ? 6 : 1); face++) {
			[uploads() copyFromBuffer:source
							 sourceOffset:0
						sourceBytesPerRow:4
					  sourceBytesPerImage:4
							   sourceSize:MTLSizeMake(1, 1, 1)
								toTexture:texture
						 destinationSlice:face
						 destinationLevel:0
						destinationOrigin:MTLOriginMake(0, 0, 0)];
		}
		return texture;
	};
	id<MTLSamplerState> linear = sampler({.clamp = true});
	const auto fallback = [&](MLTextureKind kind, MTLTextureType type) {
		m_fallbacks[static_cast<size_t>(kind)] = {
				create(type, MTLPixelFormatRGBA8Unorm, pixel), linear};
	};
	fallback(MLTextureKind::Flat, MTLTextureType2D);
	fallback(MLTextureKind::Cube, MTLTextureTypeCube);
	fallback(MLTextureKind::Volume, MTLTextureType3D);
	m_depthFallback = {create(MTLTextureType2D, MTLPixelFormatDepth32Float, depthPixel),
			sampler({.clamp = true, .compare = true})};
}

const MLTextureBinding& MLContext::fallbackTexture(MLTextureKind kind, bool depth) const {
	return depth ? m_depthFallback : m_fallbacks.at(static_cast<size_t>(kind));
}

void MLContext::open() {
	if (m_open) return;
	FrameSlot& slot = m_slots[m_slot];
	[slot.last waitUntilCompleted];
	m_timer->beginFrame(m_slot, slot.last);
	slot.last = nil;
	slot.arena->reset();
	m_open = true;
}

id<MTLCommandBuffer> MLContext::commandBuffer() {
	open();
	if (m_commands == nil) {
		m_commands = [m_queue commandBuffer];
		m_commands.label = @"Frame";
	}
	return m_commands;
}

id<MTLBlitCommandEncoder> MLContext::uploads() {
	if (m_uploads == nil) {
		m_uploadCommands = [m_queue commandBuffer];
		m_uploadCommands.label = @"Uploads";
		m_uploads = [m_uploadCommands blitCommandEncoder];
	}
	return m_uploads;
}

id<MTLBuffer> MLContext::stage(const void* data, size_t bytes) {
	if (m_stagedBytes > 0 && m_stagedBytes + bytes > kStagedBytesLimit) submitUploads();
	id<MTLBuffer> buffer = [m_device newBufferWithBytes:data
												 length:bytes
												options:MTLResourceStorageModeShared];
	if (buffer == nil) throw std::runtime_error("MLContext: out of memory for an upload");
	m_stagedBytes += bytes;
	return buffer;
}

MLFrameArena& MLContext::arena() {
	open();
	return *m_slots[m_slot].arena;
}

uint64_t MLContext::frame() {
	open();
	return m_frame;
}

void MLContext::submitUploads() {
	if (m_uploads == nil) return;
	[m_uploads endEncoding];
	[m_uploadCommands addCompletedHandler:^(id<MTLCommandBuffer> done) { reportFailure(done); }];
	[m_uploadCommands commit];
	m_uploads = nil;
	m_uploadCommands = nil;
	m_stagedBytes = 0;
}

void MLContext::submit(id<MTLCommandBuffer> commands) {
	submitUploads();
	const uint64_t submission = m_submission++;
	const std::shared_ptr<std::atomic<uint64_t>> completed = m_completed;
	[commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
	  reportFailure(done);
	  completed->store(submission);	 // one queue completes in order
	}];
	[commands commit];
	m_slots[m_slot].last = commands;
	m_commands = nil;
}

void MLContext::endFrame(id<CAMetalDrawable> drawable) {
	id<MTLCommandBuffer> commands = commandBuffer();
	if (drawable != nil) [commands presentDrawable:drawable];
	submit(commands);
	m_slot = (m_slot + 1) % kFramesInFlight;
	m_open = false;
	m_frame++;
}

void MLContext::finish() {
	id<MTLCommandBuffer> commands = commandBuffer();
	submit(commands);
	[commands waitUntilCompleted];
}

id<MTLSamplerState> MLContext::sampler(const MLSamplerOptions& options) {
	const size_t index = (options.linear ? 1 : 0) | (options.mipmapped ? 2 : 0) |
						 (options.clamp ? 4 : 0) | (options.compare ? 8 : 0);
	__strong id<MTLSamplerState>& cached = m_samplers[index];
	if (cached == nil) {
		MTLSamplerDescriptor* description = [MTLSamplerDescriptor new];
		const MTLSamplerMinMagFilter filter =
				options.linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
		description.minFilter = filter;
		description.magFilter = filter;
		if (options.mipmapped) {
			description.mipFilter =
					options.linear ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
		}
		const MTLSamplerAddressMode address =
				options.clamp ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
		description.sAddressMode = address;
		description.tAddressMode = address;
		description.rAddressMode = address;
		if (options.compare) description.compareFunction = MTLCompareFunctionLessEqual;
		cached = [m_device newSamplerStateWithDescriptor:description];
	}
	return cached;
}

}  // namespace bird::metal
