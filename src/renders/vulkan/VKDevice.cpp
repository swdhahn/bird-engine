#include "VKDevice.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>

#include "../../diagnostics/Logger.h"

namespace bird::vk {

namespace {

std::vector<VkExtensionProperties> extensionsOf(VkPhysicalDevice device) {
	uint32_t count = 0;
	vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
	std::vector<VkExtensionProperties> extensions(count);
	vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data());
	return extensions;
}

bool contains(const std::vector<VkExtensionProperties>& extensions, const char* name) {
	return std::any_of(extensions.begin(), extensions.end(), [name](const auto& extension) {
		return std::strcmp(extension.extensionName, name) == 0;
	});
}

/** A family that draws, computes and presents: every desktop GPU has one. */
std::optional<uint32_t> findQueueFamily(VkPhysicalDevice device, VkSurfaceKHR surface) {
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
	std::vector<VkQueueFamilyProperties> families(count);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
	constexpr VkQueueFlags kRequired = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
	for (uint32_t i = 0; i < count; i++) {
		if ((families[i].queueFlags & kRequired) != kRequired) continue;
		VkBool32 presents = VK_TRUE;
		if (surface) vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presents);
		if (presents) return i;
	}
	return std::nullopt;
}

/** The feature structures the renderer needs, linked for a query or creation. */
struct FeatureChain {
	VkPhysicalDeviceFeatures2 core{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	VkPhysicalDeviceVulkan12Features vulkan12{
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
	VkPhysicalDeviceDynamicRenderingFeatures dynamicRendering{
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
	VkPhysicalDeviceSynchronization2Features synchronization2{
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};

	FeatureChain() {
		core.pNext = &vulkan12;
		vulkan12.pNext = &dynamicRendering;
		dynamicRendering.pNext = &synchronization2;
	}
	FeatureChain(const FeatureChain&) = delete;
	FeatureChain& operator=(const FeatureChain&) = delete;

	bool sufficient() const {
		return core.features.depthClamp && core.features.independentBlend &&
			   vulkan12.timelineSemaphore && dynamicRendering.dynamicRendering &&
			   synchronization2.synchronization2;
	}
};

bool isUsable(VkPhysicalDevice device, VkSurfaceKHR surface) {
	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(device, &properties);
	if (properties.apiVersion < VK_API_VERSION_1_2) return false;
	const std::vector<VkExtensionProperties> extensions = extensionsOf(device);
	if (!contains(extensions, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) ||
			!contains(extensions, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME) ||
			(surface && !contains(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))) {
		return false;
	}
	FeatureChain features;
	vkGetPhysicalDeviceFeatures2(device, &features.core);
	return features.sufficient() && findQueueFamily(device, surface).has_value();
}

int preference(VkPhysicalDevice device) {
	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(device, &properties);
	switch (properties.deviceType) {
		case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
			return 3;
		case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
			return 2;
		case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
			return 1;
		default:
			return 0;
	}
}

}  // namespace

VKDevice::VKDevice(std::shared_ptr<VKInstance> instance, VkSurfaceKHR surface)
	: m_instance(std::move(instance)) {
	choosePhysicalDevice(surface);
	createDevice(surface != VK_NULL_HANDLE);
	createAllocator();
	VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
	type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
	VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
	check(vkCreateSemaphore(m_device, &info, nullptr, &m_timeline), "vkCreateSemaphore");
	BIRD_LOG_INFO("Renderer", "Vulkan on " + m_capabilities.deviceName);
}

VKDevice::~VKDevice() {
	waitIdle();
	m_retired.collect(UINT64_MAX);
	vkDestroySemaphore(m_device, m_timeline, nullptr);
	vmaDestroyAllocator(m_allocator);
	vkDestroyDevice(m_device, nullptr);
}

void VKDevice::choosePhysicalDevice(VkSurfaceKHR surface) {
	uint32_t count = 0;
	vkEnumeratePhysicalDevices(m_instance->handle(), &count, nullptr);
	std::vector<VkPhysicalDevice> devices(count);
	vkEnumeratePhysicalDevices(m_instance->handle(), &count, devices.data());
	for (const VkPhysicalDevice device : devices) {
		if (!isUsable(device, surface)) continue;
		if (!m_physicalDevice || preference(device) > preference(m_physicalDevice)) {
			m_physicalDevice = device;
		}
	}
	if (!m_physicalDevice) {
		throw std::runtime_error(
				"Vulkan: no GPU supports Vulkan 1.2 with dynamic rendering, synchronization2, "
				"timeline semaphores and depth clamping");
	}
	m_queueFamily = *findQueueFamily(m_physicalDevice, surface);
	m_extensions = extensionsOf(m_physicalDevice);
}

bool VKDevice::hasExtension(const char* name) const {
	return contains(m_extensions, name);
}

void VKDevice::createDevice(bool withSwapChain) {
	FeatureChain supported;
	vkGetPhysicalDeviceFeatures2(m_physicalDevice, &supported.core);
	FeatureChain enabled;
	enabled.core.features.depthClamp = VK_TRUE;
	enabled.core.features.independentBlend = VK_TRUE;
	enabled.core.features.multiDrawIndirect = supported.core.features.multiDrawIndirect;
	enabled.core.features.drawIndirectFirstInstance =
			supported.core.features.drawIndirectFirstInstance;
	enabled.vulkan12.timelineSemaphore = VK_TRUE;
	enabled.dynamicRendering.dynamicRendering = VK_TRUE;
	enabled.synchronization2.synchronization2 = VK_TRUE;

	std::vector<const char*> extensions = {
			VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME};
	if (withSwapChain) extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
	// The specification requires enabling this one wherever it is offered.
	if (hasExtension("VK_KHR_portability_subset")) {
		extensions.push_back("VK_KHR_portability_subset");
	}

	const float priority = 1.0f;
	VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queue.queueFamilyIndex = m_queueFamily;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;
	VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &enabled.core};
	info.queueCreateInfoCount = 1;
	info.pQueueCreateInfos = &queue;
	info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
	info.ppEnabledExtensionNames = extensions.data();
	check(vkCreateDevice(m_physicalDevice, &info, nullptr, &m_device), "vkCreateDevice");
	volkLoadDevice(m_device);
	vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);

	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(m_physicalDevice, &properties);
	uint32_t familyCount = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &familyCount, nullptr);
	std::vector<VkQueueFamilyProperties> families(familyCount);
	vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &familyCount, families.data());
	m_capabilities.deviceName = properties.deviceName;
	m_capabilities.maxTextureSize = properties.limits.maxImageDimension2D;
	m_capabilities.uniformAlignment =
			static_cast<uint32_t>(properties.limits.minUniformBufferOffsetAlignment);
	if (families[m_queueFamily].timestampValidBits > 0) {
		m_capabilities.timestampPeriod = properties.limits.timestampPeriod;
	}
	m_capabilities.multiDrawIndirect = supported.core.features.multiDrawIndirect;
	m_capabilities.drawIndirectFirstInstance = supported.core.features.drawIndirectFirstInstance;
}

void VKDevice::createAllocator() {
	VmaVulkanFunctions functions{};
	functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
	functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
	VmaAllocatorCreateInfo info{};
	info.physicalDevice = m_physicalDevice;
	info.device = m_device;
	info.instance = m_instance->handle();
	info.vulkanApiVersion = VK_API_VERSION_1_2;
	info.pVulkanFunctions = &functions;
	check(vmaCreateAllocator(&info, &m_allocator), "vmaCreateAllocator");

	const VkPhysicalDeviceMemoryProperties* memory = nullptr;
	vmaGetMemoryProperties(m_allocator, &memory);
	m_capabilities.unifiedMemory = true;
	for (uint32_t i = 0; i < memory->memoryHeapCount; i++) {
		if (!(memory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
			m_capabilities.unifiedMemory = false;
		}
	}
}

uint64_t VKDevice::submit(const std::vector<VkCommandBuffer>& commands, const VKSubmitSync& sync) {
	std::vector<VkCommandBufferSubmitInfo> buffers;
	buffers.reserve(commands.size());
	for (const VkCommandBuffer buffer : commands) {
		VkCommandBufferSubmitInfo& info = buffers.emplace_back();
		info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
		info.commandBuffer = buffer;
	}
	VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
	wait.semaphore = sync.wait;
	wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSemaphoreSubmitInfo signals[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},
			{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
	signals[0].semaphore = m_timeline;
	signals[0].value = m_lastSubmission + 1;
	signals[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	signals[1].semaphore = sync.signal;
	signals[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	VkSubmitInfo2 info{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	info.waitSemaphoreInfoCount = sync.wait ? 1 : 0;
	info.pWaitSemaphoreInfos = &wait;
	info.commandBufferInfoCount = static_cast<uint32_t>(buffers.size());
	info.pCommandBufferInfos = buffers.data();
	info.signalSemaphoreInfoCount = sync.signal ? 2 : 1;
	info.pSignalSemaphoreInfos = signals;
	check(vkQueueSubmit2KHR(m_queue, 1, &info, VK_NULL_HANDLE), "vkQueueSubmit2");
	return ++m_lastSubmission;
}

uint64_t VKDevice::completedSubmission() const {
	uint64_t value = 0;
	check(vkGetSemaphoreCounterValue(m_device, m_timeline, &value), "vkGetSemaphoreCounterValue");
	return value;
}

void VKDevice::waitFor(uint64_t submission) const {
	VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
	info.semaphoreCount = 1;
	info.pSemaphores = &m_timeline;
	info.pValues = &submission;
	check(vkWaitSemaphores(m_device, &info, UINT64_MAX), "vkWaitSemaphores");
}

void VKDevice::waitIdle() const {
	vkDeviceWaitIdle(m_device);
}

void VKDevice::retire(std::function<void()> destroy) {
	m_retired.push(nextSubmission(), std::move(destroy));
}

void VKDevice::collect() {
	if (m_retired.size() > 0) m_retired.collect(completedSubmission());
}

}  // namespace bird::vk
