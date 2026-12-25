#include "VKInstance.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../diagnostics/Logger.h"

namespace bird::vk {

namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
std::atomic<uint32_t> s_validationMessages{0};

VKAPI_ATTR VkBool32 VKAPI_CALL onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
		VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT* data,
		void* /*user*/) {
	const std::string text = data->pMessage;
	const bool error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
	if (type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) s_validationMessages++;
	if (error) {
		BIRD_LOG_ERROR("Vulkan", text);
	} else {
		BIRD_LOG_WARN("Vulkan", text);
	}
	return VK_FALSE;
}

bool wantsValidation() {
	if (const char* setting = std::getenv("BIRD_VK_VALIDATION")) {
		return std::strcmp(setting, "0") != 0;
	}
#ifdef NDEBUG
	return false;
#else
	return true;
#endif
}

bool hasLayer(const char* name) {
	uint32_t count = 0;
	vkEnumerateInstanceLayerProperties(&count, nullptr);
	std::vector<VkLayerProperties> layers(count);
	vkEnumerateInstanceLayerProperties(&count, layers.data());
	for (const VkLayerProperties& layer : layers) {
		if (std::strcmp(layer.layerName, name) == 0) return true;
	}
	return false;
}

std::vector<VkExtensionProperties> availableExtensions() {
	uint32_t count = 0;
	vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
	std::vector<VkExtensionProperties> extensions(count);
	vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
	return extensions;
}

VkDebugUtilsMessengerCreateInfoEXT messengerInfo() {
	VkDebugUtilsMessengerCreateInfoEXT info{
			VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
	info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
						   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
	info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
					   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
	info.pfnUserCallback = onMessage;
	return info;
}

}  // namespace

VKInstance::VKInstance() {
	loadVulkanLibrary();
	if (volkGetInstanceVersion() < VK_API_VERSION_1_2) {
		throw std::runtime_error("Vulkan: version 1.2 is required");
	}

	VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	std::vector<const char*> extensions;
	const std::vector<VkExtensionProperties> available = availableExtensions();
	const auto enable = [&](const char* name) {
		for (const VkExtensionProperties& extension : available) {
			if (std::strcmp(extension.extensionName, name) != 0) continue;
			extensions.push_back(name);
			return true;
		}
		return false;
	};
	enable(VK_KHR_SURFACE_EXTENSION_NAME);
	// Whichever window system this build runs on.
	enable("VK_EXT_metal_surface");
	enable("VK_KHR_win32_surface");
	enable("VK_KHR_xlib_surface");
	// Lists drivers such as MoltenVK that implement a subset of Vulkan.
	if (enable("VK_KHR_portability_enumeration")) {
		info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
	}
	const bool validation = wantsValidation() && hasLayer(kValidationLayer);
	// Labels show in frame captures of any run; messages need the layer.
	m_debugUtils = enable(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
	const bool messages = validation && m_debugUtils;

	VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	application.pEngineName = "Bird Engine";
	application.apiVersion = VK_API_VERSION_1_2;
	const VkDebugUtilsMessengerCreateInfoEXT messenger = messengerInfo();
	if (messages) info.pNext = &messenger;	// also covers creation and destruction
	info.pApplicationInfo = &application;
	info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
	info.ppEnabledExtensionNames = extensions.data();
	info.enabledLayerCount = validation ? 1 : 0;
	info.ppEnabledLayerNames = &kValidationLayer;
	VkResult result = vkCreateInstance(&info, nullptr, &m_instance);
	if (result == VK_ERROR_LAYER_NOT_PRESENT) {
		// Listed, but its library is not on the search path: Homebrew's needs
		// DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib.
		BIRD_LOG_WARN("Vulkan", "The validation layer does not load; running without it");
		info.enabledLayerCount = 0;
		result = vkCreateInstance(&info, nullptr, &m_instance);
	}
	check(result, "vkCreateInstance");
	volkLoadInstance(m_instance);
	if (messages) {
		vkCreateDebugUtilsMessengerEXT(m_instance, &messenger, nullptr, &m_messenger);
	}
}

VKInstance::~VKInstance() {
	if (m_messenger) vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
	vkDestroyInstance(m_instance, nullptr);
}

uint32_t VKInstance::validationMessageCount() {
	return s_validationMessages;
}

}  // namespace bird::vk
