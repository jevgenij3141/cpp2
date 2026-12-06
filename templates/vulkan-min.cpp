#include <vulkan/vulkan.h>

#include <iostream>
#include <vector>

int main() {
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "Vulkan Starter";
    application.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo config{};
    config.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    config.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    const auto result = vkCreateInstance(&config, nullptr, &instance);
    if (result != VK_SUCCESS) {
        std::cerr << "vkCreateInstance failed: " << result << '\n';
        return 1;
    }
    struct InstanceGuard {
        VkInstance value;
        ~InstanceGuard() { vkDestroyInstance(value, nullptr); }
    } guard{instance};

    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || count == 0) {
        std::cerr << "No Vulkan physical devices found. Check the graphics driver.\n";
        return 1;
    }
    std::vector<VkPhysicalDevice> devices(count);
    const auto enumerated = vkEnumeratePhysicalDevices(instance, &count, devices.data());
    if (enumerated != VK_SUCCESS && enumerated != VK_INCOMPLETE) {
        std::cerr << "Could not enumerate physical devices: " << enumerated << '\n';
        return 1;
    }
    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        std::cout << properties.deviceName << " (Vulkan " << VK_API_VERSION_MAJOR(properties.apiVersion)
                  << '.' << VK_API_VERSION_MINOR(properties.apiVersion) << ")\n";
    }
}
