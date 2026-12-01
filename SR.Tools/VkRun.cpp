// SR.VkRun: dispatch a compute shader with the test ABI (one storage buffer at
// set 0, binding 0) and print the buffer contents.
#include <cstdlib>
#include <string_view>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

namespace {

std::vector<std::uint32_t> ReadSpirv(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (bytes.empty() || bytes.size() % 4 != 0)
        return {};
    std::vector<std::uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    return words;
}

struct Device
{
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice logical = VK_NULL_HANDLE;
    std::uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    // Mesh shaders are optional: the device reports the extension and the
    // feature, and the harness only enables them together.
    bool mesh = false;
    PFN_vkCmdDrawMeshTasksEXT drawMeshTasks = nullptr;
};

Device CreateDevice(VkInstance instance)
{
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance, &count, devices.data());

    for (const VkPhysicalDevice physical : devices)
    {
        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());

        for (std::uint32_t i = 0; i < familyCount; ++i)
        {
            if ((families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0)
                continue;

            float priority = 1.0f;
            VkDeviceQueueCreateInfo queueInfo{};
            queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queueInfo.queueFamilyIndex = i;
            queueInfo.queueCount = 1;
            queueInfo.pQueuePriorities = &priority;

            // Buffer device address lets a shader read a V# base the harness
            // hands it, the way a console dispatch supplies user data. Ask the
            // device first: enabling a feature it does not report is invalid.
            VkPhysicalDeviceVulkan12Features supported{};
            supported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            VkPhysicalDeviceVulkan13Features supported13{};
            supported13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
            VkPhysicalDeviceMeshShaderFeaturesEXT supportedMesh{};
            supportedMesh.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
            VkPhysicalDeviceShaderAtomicFloatFeaturesEXT supportedAtomicFloat{};
            supportedAtomicFloat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT;
            VkPhysicalDeviceShaderAtomicFloat2FeaturesEXT supportedAtomicFloat2{};
            supportedAtomicFloat2.sType =
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_2_FEATURES_EXT;
            supportedAtomicFloat.pNext = &supportedAtomicFloat2;
            supported.pNext = &supported13;
            supported13.pNext = &supportedMesh;
            supportedMesh.pNext = &supportedAtomicFloat;

            VkPhysicalDeviceFeatures2 queried{};
            queried.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            queried.pNext = &supported;
            vkGetPhysicalDeviceFeatures2(physical, &queried);

            std::uint32_t extensionCount = 0;
            vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr);
            std::vector<VkExtensionProperties> extensions(extensionCount);
            vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, extensions.data());
            bool meshExtension = false;
            bool atomicFloatExtension = false;
            bool atomicFloat2Extension = false;
            for (const VkExtensionProperties& entry : extensions)
            {
                if (std::strcmp(entry.extensionName, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0)
                    meshExtension = true;
                if (std::strcmp(entry.extensionName, VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME) == 0)
                    atomicFloatExtension = true;
                if (std::strcmp(entry.extensionName, VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME) == 0)
                    atomicFloat2Extension = true;
            }
            // The float atomics the buffer path emits need this feature; a device
            // without it cannot run those modules.
            const bool atomicFloat =
                atomicFloatExtension && supportedAtomicFloat.shaderBufferFloat32Atomics == VK_TRUE;
            // Min/max float atomics are the "float2" extension's feature. The
            // buffer and image sides are separate bits, and a module that
            // atomically updates an image needs the image one.
            const bool atomicFloatMinMax =
                atomicFloat2Extension && supportedAtomicFloat2.shaderBufferFloat32AtomicMinMax == VK_TRUE;
            const bool atomicImageMinMax =
                atomicFloat2Extension && supportedAtomicFloat2.shaderImageFloat32AtomicMinMax == VK_TRUE;
            const bool mesh = meshExtension && supportedMesh.meshShader == VK_TRUE &&
                              supported13.dynamicRendering == VK_TRUE;

            VkPhysicalDeviceVulkan12Features features12{};
            features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            features12.bufferDeviceAddress = supported.bufferDeviceAddress;
            VkPhysicalDeviceVulkan13Features features13{};
            features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
            features13.dynamicRendering = supported13.dynamicRendering;
            VkPhysicalDeviceMeshShaderFeaturesEXT featuresMesh{};
            featuresMesh.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
            featuresMesh.meshShader = mesh ? VK_TRUE : VK_FALSE;
            VkPhysicalDeviceShaderAtomicFloatFeaturesEXT featuresAtomicFloat{};
            featuresAtomicFloat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT;
            featuresAtomicFloat.shaderBufferFloat32Atomics = atomicFloat ? VK_TRUE : VK_FALSE;
            VkPhysicalDeviceShaderAtomicFloat2FeaturesEXT featuresAtomicFloat2{};
            featuresAtomicFloat2.sType =
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_2_FEATURES_EXT;
            featuresAtomicFloat2.shaderBufferFloat32AtomicMinMax = atomicFloatMinMax ? VK_TRUE : VK_FALSE;
            featuresAtomicFloat2.shaderImageFloat32AtomicMinMax = atomicImageMinMax ? VK_TRUE : VK_FALSE;
            featuresAtomicFloat.pNext = &featuresAtomicFloat2;
            features12.pNext = &features13;
            features13.pNext = &featuresMesh;
            featuresMesh.pNext = &featuresAtomicFloat;

            std::vector<const char*> enabledExtensions;
            if (mesh)
                enabledExtensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
            if (atomicFloat)
                enabledExtensions.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
            if (atomicFloatMinMax || atomicImageMinMax)
                enabledExtensions.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME);

            // A multisampled storage image whose format the module does not
            // state needs both of these core features.
            VkPhysicalDeviceFeatures features{};
            features.shaderStorageImageMultisample = queried.features.shaderStorageImageMultisample;
            features.shaderStorageImageReadWithoutFormat = queried.features.shaderStorageImageReadWithoutFormat;

            VkDeviceCreateInfo deviceInfo{};
            deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            deviceInfo.pNext = &features12;
            deviceInfo.pEnabledFeatures = &features;
            deviceInfo.queueCreateInfoCount = 1;
            deviceInfo.pQueueCreateInfos = &queueInfo;
            deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(enabledExtensions.size());
            deviceInfo.ppEnabledExtensionNames = enabledExtensions.empty() ? nullptr : enabledExtensions.data();

            Device device;
            device.physical = physical;
            device.queueFamily = i;
            if (vkCreateDevice(physical, &deviceInfo, nullptr, &device.logical) != VK_SUCCESS)
                continue;
            device.mesh = mesh;
            if (mesh)
                device.drawMeshTasks =
                    reinterpret_cast<PFN_vkCmdDrawMeshTasksEXT>(vkGetDeviceProcAddr(device.logical, "vkCmdDrawMeshTasksEXT"));
            vkGetDeviceQueue(device.logical, i, 0, &device.queue);
            return device;
        }
    }

    return {};
}

} // namespace


namespace
{
// The deprecated getenv is what the MSVC CRT flags under -Werror; _dupenv_s is
// its replacement and only exists there.
[[nodiscard]] std::string EnvironmentVariable(const char* name)
{
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
        return {};
    std::string result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

// This tool refuses to create a device on a vendor driver. A hung AMD driver
// takes the applications sharing it down, and losing the whole desktop to a
// shader probe is not a trade this repository makes: the software Vulkan
// implementation runs every module these tools need. Point VK_ICD_FILENAMES (and
// VK_DRIVER_FILES) at the SwiftShader manifest, as tests/software.ps1 does.
[[nodiscard]] bool SoftwareDeviceRequested()
{
    std::string manifest = EnvironmentVariable("VK_DRIVER_FILES");
    if (manifest.empty())
        manifest = EnvironmentVariable("VK_ICD_FILENAMES");
    if (manifest.empty())
        return false;
    const std::string_view name = manifest;
    return name.find("swiftshader") != std::string_view::npos ||
           name.find("SwiftShader") != std::string_view::npos ||
           name.find("lvp_icd") != std::string_view::npos || name.find("warp") != std::string_view::npos;
}
// A third-party overlay (RTSS registers one) is an implicit Vulkan layer, and its
// vkCreateDevice hook crashed inside vulkan-1.dll. Implicit layers are disabled
// unless the caller chose otherwise; an explicitly requested layer - the
// validation layer the gate enables through VK_INSTANCE_LAYERS - is unaffected.
void DisableImplicitLayers()
{
    if (!EnvironmentVariable("VK_LOADER_LAYERS_DISABLE").empty())
        return;
#if defined(_MSC_VER)
    _putenv_s("VK_LOADER_LAYERS_DISABLE", "~implicit~");
#else
    setenv("VK_LOADER_LAYERS_DISABLE", "~implicit~", 0);
#endif
}

} // namespace
int main(int argc, char** argv)
{
    if (!SoftwareDeviceRequested())
    {
        std::cerr << "refusing to create a device: set VK_ICD_FILENAMES (and VK_DRIVER_FILES) to the "
                     "software Vulkan manifest; this tool does not touch a vendor GPU\n";
        return 3;
    }

    DisableImplicitLayers();

    if (argc < 2)
    {
        std::cerr << "usage: SR.VkRun <module.spv> [words] [--push d0,d1,...] [--vsharp N] [--init d0,d1,...] "
                     "[--mesh] [--msaa]\n";
        return 2;
    }

    std::uint32_t wordCount = 16;
    std::vector<std::uint32_t> pushData(32, 0);
    std::vector<std::uint32_t> initialValues(64, 0);
    std::uint32_t vsharpAt = 0xFFFFFFFFu;
    bool meshPipeline = false;
    // Bind a 4x multisampled surface at binding 1 instead of the plain storage
    // one: a multisampled read selects a sample, which a single-sample view
    // cannot express.
    bool msaaRequested = false;
    int argumentStart = 2;
    for (int i = 2; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--push" && i + 1 < argc)
        {
            std::string_view text = argv[++i];
            std::size_t slot = 0;
            while (!text.empty() && slot < pushData.size())
            {
                const std::size_t comma = text.find(',');
                pushData[slot++] = static_cast<std::uint32_t>(std::stoul(std::string(text.substr(0, comma)), nullptr, 0));
                text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
            }
            continue;
        }
        if (argument == "--mesh")
        {
            meshPipeline = true;
            continue;
        }
        if (argument == "--msaa")
        {
            msaaRequested = true;
            continue;
        }
        if (argument == "--vsharp" && i + 1 < argc)
        {
            vsharpAt = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            continue;
        }
        if (argument == "--init" && i + 1 < argc)
        {
            std::string_view text = argv[++i];
            std::size_t slot = 0;
            while (!text.empty() && slot < initialValues.size())
            {
                const std::size_t comma = text.find(',');
                initialValues[slot++] = static_cast<std::uint32_t>(std::stoul(std::string(text.substr(0, comma)), nullptr, 0));
                text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
            }
            continue;
        }
        if (argument == "--words" && i + 1 < argc)
        {
            wordCount = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            continue;
        }
        // A bare number is the word count. It may be a single digit: `1` used to
        // be ignored because the test asked for a length above one, which
        // silently printed sixteen words instead.
        if (argumentStart == 2 && !argument.empty() && argument[0] != '-' &&
            argument.find_first_not_of("0123456789") == std::string_view::npos)
        {
            wordCount = static_cast<std::uint32_t>(std::stoul(std::string(argument)));
            argumentStart = i + 1;
        }
    }
    const std::vector<std::uint32_t> code = ReadSpirv(argv[1]);
    if (code.empty())
    {
        std::cerr << "cannot read SPIR-V module\n";
        return 1;
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "SR.VkRun";
    appInfo.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &appInfo;

    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS)
    {
        std::cerr << "failed to create a Vulkan instance\n";
        return 1;
    }

    Device device = CreateDevice(instance);
    if (device.logical == VK_NULL_HANDLE)
    {
        std::cerr << "no compute device\n";
        vkDestroyInstance(instance, nullptr);
        return 1;
    }
    if (meshPipeline && (!device.mesh || device.drawMeshTasks == nullptr))
    {
        std::cerr << "this device does not run mesh shaders\n";
        vkDestroyDevice(device.logical, nullptr);
        vkDestroyInstance(instance, nullptr);
        return 1;
    }
    const VkShaderStageFlags shaderStage =
        meshPipeline ? VK_SHADER_STAGE_MESH_BIT_EXT : VK_SHADER_STAGE_COMPUTE_BIT;

    const VkDeviceSize bufferSize = 4096;
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = bufferSize;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer buffer = VK_NULL_HANDLE;
    vkCreateBuffer(device.logical, &bufferInfo, nullptr, &buffer);

    VkBufferCreateInfo stagingInfo = bufferInfo;
    stagingInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer staging = VK_NULL_HANDLE;
    vkCreateBuffer(device.logical, &stagingInfo, nullptr, &staging);

    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(device.physical, &memoryProperties);

    const auto findMemory = [&](VkBuffer which, VkMemoryPropertyFlags required,
                                VkMemoryPropertyFlags avoid) -> std::uint32_t {
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device.logical, which, &requirements);
        for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
        {
            const VkMemoryPropertyFlags flags = memoryProperties.memoryTypes[i].propertyFlags;
            if ((requirements.memoryTypeBits & (1u << i)) != 0 && (flags & required) == required &&
                (avoid == 0 || (flags & avoid) == 0))
                return i;
        }
        return 0;
    };

    // The shader's buffer is device local: Vulkan only guarantees atomic
    // operations on that memory, and buffer atomics are part of the language.
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device.logical, buffer, &requirements);
    // The buffer carries VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, so its
    // memory must carry the matching allocation flag: without it the address
    // vkGetBufferDeviceAddress returns is not one the driver promises to back,
    // and every physical pointer the shader forms from it is undefined
    // behaviour (VUID-vkBindBufferMemory-bufferDeviceAddress-03339).
    VkMemoryAllocateFlagsInfo allocateFlags{};
    allocateFlags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    allocateFlags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.pNext = &allocateFlags;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex =
        findMemory(buffer, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    vkAllocateMemory(device.logical, &allocateInfo, nullptr, &memory);
    vkBindBufferMemory(device.logical, buffer, memory, 0);

    // The staging copy carries the initial words up and the results back.
    VkMemoryRequirements stagingRequirements{};
    vkGetBufferMemoryRequirements(device.logical, staging, &stagingRequirements);
    VkMemoryAllocateInfo stagingAllocate{};
    stagingAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    stagingAllocate.allocationSize = stagingRequirements.size;
    stagingAllocate.memoryTypeIndex = findMemory(staging,
                                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                                 0);
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    vkAllocateMemory(device.logical, &stagingAllocate, nullptr, &stagingMemory);
    vkBindBufferMemory(device.logical, staging, stagingMemory, 0);

    if (vsharpAt != 0xFFFFFFFFu)
    {
        VkBufferDeviceAddressInfo addressInfo{};
        addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        addressInfo.buffer = buffer;
        const VkDeviceAddress address = vkGetBufferDeviceAddress(device.logical, &addressInfo);
        // On stderr, so the word stream on stdout stays parseable.
        std::cerr << "device address 0x" << std::hex << address << std::dec << '\n';
        if (vsharpAt + 3 < pushData.size())
        {
            // A V# for the bound buffer: base address, then the record count.
            pushData[vsharpAt + 0] = static_cast<std::uint32_t>(address & 0xFFFFFFFFull);
            pushData[vsharpAt + 1] = static_cast<std::uint32_t>((address >> 32) & 0xFFFFull);
            pushData[vsharpAt + 2] = static_cast<std::uint32_t>(bufferSize);
            pushData[vsharpAt + 3] = 0;
        }
        else
        {
            std::cerr << "--vsharp index is outside the push block\n";
            return 1;
        }
    }

    void* mapped = nullptr;
    vkMapMemory(device.logical, stagingMemory, 0, bufferSize, 0, &mapped);
    std::memset(mapped, 0, bufferSize);
    {
        auto* initial = static_cast<std::uint32_t*>(mapped);
        for (std::size_t index = 0; index < initialValues.size(); ++index)
            initial[index] = initialValues[index];
    }
    // A 4x4 RGBA32F image with two levels stands in for whatever surface the
    // shader's T# pointed at: the host resolves the descriptor, the shader reads
    // texels, and level 1 is distinct so an explicit level is observable.
    const std::uint32_t imageExtent = 4;
    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    imageInfo.extent = {imageExtent, imageExtent, 1};
    // Two levels: level 0 holds 1..16 by texel and level 1 holds 101..104, so a
    // shader that selects a level explicitly cannot produce the right answer by
    // accident - the two levels differ.
    imageInfo.mipLevels = 2;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    // Optimal tiling: a linear R32G32B32A32_SFLOAT reports a single mip level,
    // so a two-level linear image is invalid (VUID-VkImageCreateInfo-mipLevels-02255).
    // The pixels are uploaded from the staging buffer instead of mapped.
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    // Sampled and copied only. The storage surface the load/store fixtures use
    // is a separate optimal-tiled image: a linear-tiled R32G32B32A32_SFLOAT has
    // no STORAGE_IMAGE format feature (VUID-VkImageViewCreateInfo-usage-02275),
    // so binding this one as a storage image was undefined behaviour.
    imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(device.logical, &imageInfo, nullptr, &image) != VK_SUCCESS)
    {
        std::cerr << "cannot create the test image\n";
        return 1;
    }

    VkMemoryRequirements imageRequirements{};
    vkGetImageMemoryRequirements(device.logical, image, &imageRequirements);

    std::uint32_t imageMemoryType = 0;
    bool imageMemoryFound = false;
    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
        // Optimal tiling needs no host mapping: the pixels are copied in.
        if ((imageRequirements.memoryTypeBits & (1u << i)) != 0 &&
            (memoryProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
        {
            imageMemoryType = i;
            imageMemoryFound = true;
            break;
        }
    }
    if (!imageMemoryFound)
        std::cerr << "no host-visible image memory type\n";

    VkMemoryAllocateInfo imageAllocate{};
    imageAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    imageAllocate.allocationSize = imageRequirements.size;
    imageAllocate.memoryTypeIndex = imageMemoryType;

    VkDeviceMemory imageMemory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device.logical, &imageAllocate, nullptr, &imageMemory) != VK_SUCCESS)
    {
        std::cerr << "cannot allocate the test image\n";
        return 1;
    }
    vkBindImageMemory(device.logical, image, imageMemory, 0);

    // The two levels' pixels ride in the staging buffer after the shader's
    // initial words, and a buffer-to-image copy delivers them: level 0 holds
    // 1..16 by texel and level 1 holds 101..104.
    const std::size_t level0Offset = 2048;
    const std::size_t level1Offset = level0Offset + imageExtent * imageExtent * 16;
    {
        const auto fill = [&](std::size_t offset, std::uint32_t extent, float first) {
            auto* base = static_cast<std::uint8_t*>(mapped) + offset;
            for (std::uint32_t y = 0; y < extent; ++y)
            {
                for (std::uint32_t x = 0; x < extent; ++x)
                {
                    auto* texel = reinterpret_cast<float*>(base + (static_cast<std::size_t>(y) * extent + x) * 16);
                    texel[0] = first + static_cast<float>(x + y * extent);
                    texel[1] = texel[0] + 1.0f;
                    texel[2] = texel[0] + 2.0f;
                    texel[3] = texel[0] + 3.0f;
                }
            }
        };
        fill(level0Offset, imageExtent, 1.0f);
        fill(level1Offset, imageExtent / 2, 101.0f);
    }

    // A compare sampler needs a surface whose format supports depth comparison,
    // which RGBA32F does not report. The comparison fixtures sample this D32
    // image instead: level 0 holds 0.5 and level 1 holds 0.9, so a reference
    // between them compares false at level 0 and true at level 1, and a reference
    // below or above both compares the same way at either level.
    VkImageCreateInfo depthInfo{};
    depthInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    depthInfo.imageType = VK_IMAGE_TYPE_2D;
    depthInfo.format = VK_FORMAT_D32_SFLOAT;
    depthInfo.extent = {imageExtent, imageExtent, 1};
    depthInfo.mipLevels = 2;
    depthInfo.arrayLayers = 1;
    depthInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    depthInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    // DEPTH_STENCIL_ATTACHMENT is what makes VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
    // a legal layout for this image (VUID-VkImageMemoryBarrier-oldLayout-01210).
    depthInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    depthInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage depthImage = VK_NULL_HANDLE;
    if (vkCreateImage(device.logical, &depthInfo, nullptr, &depthImage) != VK_SUCCESS)
    {
        std::cerr << "cannot create the depth image\n";
        return 1;
    }

    VkMemoryRequirements depthRequirements{};
    vkGetImageMemoryRequirements(device.logical, depthImage, &depthRequirements);
    std::uint32_t depthMemoryType = 0xFFFFFFFFu;
    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
        const VkMemoryPropertyFlags flags = memoryProperties.memoryTypes[i].propertyFlags;
        if ((depthRequirements.memoryTypeBits & (1u << i)) != 0 &&
            (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
        {
            depthMemoryType = i;
            break;
        }
    }
    if (depthMemoryType == 0xFFFFFFFFu)
    {
        std::cerr << "no device-local memory type for the depth image\n";
        return 1;
    }
    VkMemoryAllocateInfo depthAllocate{};
    depthAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    depthAllocate.allocationSize = depthRequirements.size;
    depthAllocate.memoryTypeIndex = depthMemoryType;
    VkDeviceMemory depthMemory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device.logical, &depthAllocate, nullptr, &depthMemory) != VK_SUCCESS)
    {
        std::cerr << "cannot allocate the depth image\n";
        return 1;
    }
    vkBindImageMemory(device.logical, depthImage, depthMemory, 0);

    VkImageViewCreateInfo depthViewInfo{};
    depthViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    depthViewInfo.image = depthImage;
    depthViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    depthViewInfo.format = VK_FORMAT_D32_SFLOAT;
    depthViewInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 2, 0, 1};
    VkImageView depthView = VK_NULL_HANDLE;
    if (vkCreateImageView(device.logical, &depthViewInfo, nullptr, &depthView) != VK_SUCCESS)
    {
        std::cerr << "cannot create the depth view\n";
        return 1;
    }

    // The multisampled surface. It is cleared rather than uploaded: a
    // buffer-to-image copy cannot address a sample, so the harness shows that a
    // sample read returns the cleared texel rather than that samples differ.
    VkImage msaaImage = VK_NULL_HANDLE;
    VkDeviceMemory msaaMemory = VK_NULL_HANDLE;
    VkImageView msaaView = VK_NULL_HANDLE;
    if (msaaRequested)
    {
        VkImageCreateInfo msaaInfo{};
        msaaInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        msaaInfo.imageType = VK_IMAGE_TYPE_2D;
        msaaInfo.format = VK_FORMAT_R32_SFLOAT;
        msaaInfo.extent = {imageExtent, imageExtent, 1};
        msaaInfo.mipLevels = 1;
        msaaInfo.arrayLayers = 1;
        msaaInfo.samples = VK_SAMPLE_COUNT_4_BIT;
        msaaInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        msaaInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        msaaInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device.logical, &msaaInfo, nullptr, &msaaImage) != VK_SUCCESS)
        {
            std::cerr << "cannot create the multisampled image\n";
            return 1;
        }

        VkMemoryRequirements msaaRequirements{};
        vkGetImageMemoryRequirements(device.logical, msaaImage, &msaaRequirements);
        std::uint32_t msaaMemoryType = 0xFFFFFFFFu;
        for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
        {
            if ((msaaRequirements.memoryTypeBits & (1u << i)) != 0 &&
                (memoryProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
            {
                msaaMemoryType = i;
                break;
            }
        }
        if (msaaMemoryType == 0xFFFFFFFFu)
        {
            std::cerr << "no device-local memory type for the multisampled image\n";
            return 1;
        }
        VkMemoryAllocateInfo msaaAllocate{};
        msaaAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        msaaAllocate.allocationSize = msaaRequirements.size;
        msaaAllocate.memoryTypeIndex = msaaMemoryType;
        if (vkAllocateMemory(device.logical, &msaaAllocate, nullptr, &msaaMemory) != VK_SUCCESS)
        {
            std::cerr << "cannot allocate the multisampled image\n";
            return 1;
        }
        vkBindImageMemory(device.logical, msaaImage, msaaMemory, 0);

        VkImageViewCreateInfo msaaViewInfo{};
        msaaViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        msaaViewInfo.image = msaaImage;
        msaaViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        msaaViewInfo.format = VK_FORMAT_R32_SFLOAT;
        msaaViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device.logical, &msaaViewInfo, nullptr, &msaaView) != VK_SUCCESS)
        {
            std::cerr << "cannot create the multisampled view\n";
            return 1;
        }
    }

    VkImageViewCreateInfo imageViewInfo{};
    imageViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    imageViewInfo.image = image;
    imageViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    imageViewInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    imageViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1};

    VkImageView imageView = VK_NULL_HANDLE;
    vkCreateImageView(device.logical, &imageViewInfo, nullptr, &imageView);

    // The storage surface the load/store fixtures write through: a separate
    // optimal-tiled image, because the linear colour one has no storage format
    // feature. Device local, single level, cleared to zero on the device.
    VkImageCreateInfo storageInfo{};
    storageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    storageInfo.imageType = VK_IMAGE_TYPE_2D;
    storageInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    storageInfo.extent = {imageExtent, imageExtent, 1};
    storageInfo.mipLevels = 1;
    storageInfo.arrayLayers = 1;
    storageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    storageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    storageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    storageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage storageImage = VK_NULL_HANDLE;
    if (vkCreateImage(device.logical, &storageInfo, nullptr, &storageImage) != VK_SUCCESS)
    {
        std::cerr << "cannot create the storage image\n";
        return 1;
    }

    VkMemoryRequirements storageRequirements{};
    vkGetImageMemoryRequirements(device.logical, storageImage, &storageRequirements);
    std::uint32_t storageMemoryType = 0xFFFFFFFFu;
    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
        if ((storageRequirements.memoryTypeBits & (1u << i)) != 0 &&
            (memoryProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
        {
            storageMemoryType = i;
            break;
        }
    }
    if (storageMemoryType == 0xFFFFFFFFu)
    {
        std::cerr << "no device-local memory type for the storage image\n";
        return 1;
    }
    VkMemoryAllocateInfo storageAllocate{};
    storageAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    storageAllocate.allocationSize = storageRequirements.size;
    storageAllocate.memoryTypeIndex = storageMemoryType;
    VkDeviceMemory storageMemory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device.logical, &storageAllocate, nullptr, &storageMemory) != VK_SUCCESS)
    {
        std::cerr << "cannot allocate the storage image\n";
        return 1;
    }
    vkBindImageMemory(device.logical, storageImage, storageMemory, 0);

    VkImageViewCreateInfo storageViewInfo{};
    storageViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    storageViewInfo.image = storageImage;
    storageViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    storageViewInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    storageViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView storageView = VK_NULL_HANDLE;
    if (vkCreateImageView(device.logical, &storageViewInfo, nullptr, &storageView) != VK_SUCCESS)
    {
        std::cerr << "cannot create the storage view\n";
        return 1;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    binding.descriptorCount = 1;
    binding.stageFlags = shaderStage;

    VkDescriptorSetLayoutBinding imageBinding{};
    imageBinding.binding = 1;
    imageBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    imageBinding.descriptorCount = 1;
    imageBinding.stageFlags = shaderStage;

    // The image model reserves bindings 8.. for sampled images and 16.. for
    // samplers, so a shader can use both kinds in one set.
    VkDescriptorSetLayoutBinding sampledBinding{};
    sampledBinding.binding = 8;
    sampledBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    sampledBinding.descriptorCount = 1;
    sampledBinding.stageFlags = shaderStage;

    VkDescriptorSetLayoutBinding depthBinding{};
    depthBinding.binding = 9;
    depthBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    depthBinding.descriptorCount = 1;
    depthBinding.stageFlags = shaderStage;

    VkDescriptorSetLayoutBinding samplerBinding{};
    samplerBinding.binding = 16;
    samplerBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    samplerBinding.descriptorCount = 1;
    samplerBinding.stageFlags = shaderStage;

    VkDescriptorSetLayoutBinding compareSamplerBinding{};
    compareSamplerBinding.binding = 24;
    compareSamplerBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    compareSamplerBinding.descriptorCount = 1;
    compareSamplerBinding.stageFlags = shaderStage;

    const VkDescriptorSetLayoutBinding bindings[] = {binding, imageBinding, sampledBinding, depthBinding,
                                                     samplerBinding, compareSamplerBinding};
    VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
    setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setLayoutInfo.bindingCount = 6;
    setLayoutInfo.pBindings = bindings;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    vkCreateDescriptorSetLayout(device.logical, &setLayoutInfo, nullptr, &setLayout);

    VkDescriptorPoolSize poolSizes[4]{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[0].descriptorCount = 1;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    poolSizes[1].descriptorCount = 1;
    poolSizes[2].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    poolSizes[2].descriptorCount = 2; // the colour image and the depth one
    poolSizes[3].type = VK_DESCRIPTOR_TYPE_SAMPLER;
    poolSizes[3].descriptorCount = 2; // the plain sampler and the comparison one

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 4;
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    vkCreateDescriptorPool(device.logical, &poolInfo, nullptr, &pool);

    VkDescriptorSetAllocateInfo setAllocateInfo{};
    setAllocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    setAllocateInfo.descriptorPool = pool;
    setAllocateInfo.descriptorSetCount = 1;
    setAllocateInfo.pSetLayouts = &setLayout;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    vkAllocateDescriptorSets(device.logical, &setAllocateInfo, &descriptorSet);

    VkDescriptorBufferInfo bufferDescriptor{};
    bufferDescriptor.buffer = buffer;
    bufferDescriptor.offset = 0;
    bufferDescriptor.range = bufferSize;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = descriptorSet;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &bufferDescriptor;

    VkDescriptorImageInfo imageDescriptor{};
    imageDescriptor.imageView = msaaView != VK_NULL_HANDLE ? msaaView : storageView;
    imageDescriptor.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet imageWrite{};
    imageWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    imageWrite.dstSet = descriptorSet;
    imageWrite.dstBinding = 1;
    imageWrite.descriptorCount = 1;
    imageWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    imageWrite.pImageInfo = &imageDescriptor;

    VkDescriptorImageInfo sampledDescriptor{};
    sampledDescriptor.imageView = imageView;
    sampledDescriptor.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet sampledWrite{};
    sampledWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    sampledWrite.dstSet = descriptorSet;
    sampledWrite.dstBinding = 8;
    sampledWrite.descriptorCount = 1;
    sampledWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    sampledWrite.pImageInfo = &sampledDescriptor;

    VkDescriptorImageInfo depthDescriptor{};
    depthDescriptor.imageView = depthView;
    depthDescriptor.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet depthWrite{};
    depthWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    depthWrite.dstSet = descriptorSet;
    depthWrite.dstBinding = 9;
    depthWrite.descriptorCount = 1;
    depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    depthWrite.pImageInfo = &depthDescriptor;

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_NEAREST;
    samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    // Without this the level range is [0, 0] and an explicit level 1 would clamp
    // to level 0, which would hide a wrong lift instead of failing it.
    samplerInfo.maxLod = VK_LOD_CLAMP_NONE;

    VkSampler sampler = VK_NULL_HANDLE;
    vkCreateSampler(device.logical, &samplerInfo, nullptr, &sampler);

    VkDescriptorImageInfo samplerDescriptor{};
    samplerDescriptor.sampler = sampler;

    VkWriteDescriptorSet samplerWrite{};
    samplerWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    samplerWrite.dstSet = descriptorSet;
    samplerWrite.dstBinding = 16;
    samplerWrite.descriptorCount = 1;
    samplerWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    samplerWrite.pImageInfo = &samplerDescriptor;

    // The comparison sampler compares the depth reference against the texel with
    // "less", which the interpreter model mirrors.
    VkSamplerCreateInfo compareInfo = samplerInfo;
    compareInfo.compareEnable = VK_TRUE;
    compareInfo.compareOp = VK_COMPARE_OP_LESS;
    VkSampler compareSampler = VK_NULL_HANDLE;
    if (vkCreateSampler(device.logical, &compareInfo, nullptr, &compareSampler) != VK_SUCCESS ||
        compareSampler == VK_NULL_HANDLE)
    {
        std::cerr << "cannot create the comparison sampler\n";
        return 1;
    }

    VkDescriptorImageInfo compareDescriptor{};
    compareDescriptor.sampler = compareSampler;

    VkWriteDescriptorSet compareWrite{};
    compareWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    compareWrite.dstSet = descriptorSet;
    compareWrite.dstBinding = 24;
    compareWrite.descriptorCount = 1;
    compareWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    compareWrite.pImageInfo = &compareDescriptor;

    const VkWriteDescriptorSet writes[] = {write, imageWrite, sampledWrite, depthWrite, samplerWrite, compareWrite};
    vkUpdateDescriptorSets(device.logical, 6, writes, 0, nullptr);

    VkShaderModuleCreateInfo moduleInfo{};
    moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    moduleInfo.codeSize = code.size() * sizeof(std::uint32_t);
    moduleInfo.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device.logical, &moduleInfo, nullptr, &module) != VK_SUCCESS)
    {
        std::cerr << "driver rejected the module\n";
        return 1;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = shaderStage;
    pushRange.offset = 0;
    pushRange.size = static_cast<std::uint32_t>(pushData.size() * sizeof(std::uint32_t));

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    vkCreatePipelineLayout(device.logical, &layoutInfo, nullptr, &pipelineLayout);

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (meshPipeline)
    {
        // A mesh pipeline is a graphics pipeline whose only stage is the mesh
        // shader. This probe rasterizes nothing, so it discards primitives and
        // renders to no attachment - dynamic rendering with no color formats.
        VkPipelineShaderStageCreateInfo stage{};
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage = VK_SHADER_STAGE_MESH_BIT_EXT;
        stage.module = module;
        stage.pName = "main";

        VkPipelineRasterizationStateCreateInfo rasterization{};
        rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterization.rasterizerDiscardEnable = VK_TRUE;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode = VK_CULL_MODE_NONE;
        rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterization.lineWidth = 1.0f;

        VkPipelineRenderingCreateInfo rendering{};
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering.colorAttachmentCount = 0;

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.pNext = &rendering;
        pipelineInfo.stageCount = 1;
        pipelineInfo.pStages = &stage;
        pipelineInfo.pRasterizationState = &rasterization;
        pipelineInfo.layout = pipelineLayout;

        if (vkCreateGraphicsPipelines(device.logical, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) !=
            VK_SUCCESS)
        {
            std::cerr << "mesh pipeline creation failed\n";
            return 1;
        }
    }
    else
    {
        VkComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = module;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = pipelineLayout;

        if (vkCreateComputePipelines(device.logical, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) !=
            VK_SUCCESS)
        {
            std::cerr << "pipeline creation failed\n";
            return 1;
        }
    }

    VkCommandPoolCreateInfo commandPoolInfo{};
    commandPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    commandPoolInfo.queueFamilyIndex = device.queueFamily;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    vkCreateCommandPool(device.logical, &commandPoolInfo, nullptr, &commandPool);

    VkCommandBufferAllocateInfo commandInfo{};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandInfo.commandPool = commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device.logical, &commandInfo, &command);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(command, &beginInfo);

    const VkPipelineStageFlags shaderStageMask =
        meshPipeline ? VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const VkBufferCopy bufferRegion{0, 0, bufferSize};

    VkBufferMemoryBarrier upload{};
    upload.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    upload.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    upload.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    upload.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    upload.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    upload.buffer = staging;
    upload.size = bufferSize;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         1, &upload, 0, nullptr);
    vkCmdCopyBuffer(command, staging, buffer, 1, &bufferRegion);

    VkBufferMemoryBarrier toShader{};
    toShader.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    toShader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toShader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toShader.buffer = buffer;
    toShader.size = bufferSize;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, shaderStageMask, 0, 0, nullptr, 1, &toShader,
                         0, nullptr);

    VkImageMemoryBarrier imageToTransfer{};
    imageToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageToTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    imageToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToTransfer.image = image;
    imageToTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1};
    imageToTransfer.srcAccessMask = 0;
    imageToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &imageToTransfer);

    VkBufferImageCopy levelCopies[2]{};
    levelCopies[0].bufferOffset = level0Offset;
    levelCopies[0].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    levelCopies[0].imageExtent = {imageExtent, imageExtent, 1};
    levelCopies[1].bufferOffset = level1Offset;
    levelCopies[1].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
    levelCopies[1].imageExtent = {imageExtent / 2, imageExtent / 2, 1};
    vkCmdCopyBufferToImage(command, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, levelCopies);

    VkImageMemoryBarrier toGeneral{};
    toGeneral.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toGeneral.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    toGeneral.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toGeneral.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toGeneral.image = image;
    // Both levels: the view covers two, and a level left UNDEFINED while a
    // descriptor reads it is an error (VUID-vkCmdDraw-None-09600).
    toGeneral.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1};
    toGeneral.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toGeneral.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(command,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         meshPipeline ? VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT
                                      : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &toGeneral);
    if (msaaRequested)
    {
        VkImageMemoryBarrier msaaToClear = toGeneral;
        msaaToClear.image = msaaImage;
        msaaToClear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        msaaToClear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        msaaToClear.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        msaaToClear.srcAccessMask = 0;
        msaaToClear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &msaaToClear);

        VkClearColorValue msaaClear{};
        msaaClear.float32[0] = 0.5f;
        msaaClear.float32[1] = 0.5f;
        msaaClear.float32[2] = 0.5f;
        msaaClear.float32[3] = 0.5f;
        const VkImageSubresourceRange msaaRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(command, msaaImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &msaaClear, 1, &msaaRange);

        VkImageMemoryBarrier msaaToShader = toGeneral;
        msaaToShader.image = msaaImage;
        msaaToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        msaaToShader.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        msaaToShader.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        msaaToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        msaaToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             meshPipeline ? VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT
                                          : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0,
                             0,
                             nullptr,
                             0,
                             nullptr,
                             1,
                             &msaaToShader);
    }
    VkImageMemoryBarrier storageToClear = toGeneral;
    storageToClear.image = storageImage;
    storageToClear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    storageToClear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    storageToClear.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    storageToClear.srcAccessMask = 0;
    storageToClear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &storageToClear);

    VkClearColorValue storageClear{};
    const VkImageSubresourceRange storageRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(command, storageImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &storageClear, 1,
                         &storageRange);

    VkImageMemoryBarrier storageToShader = toGeneral;
    storageToShader.image = storageImage;
    storageToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    storageToShader.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    storageToShader.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    storageToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    storageToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(command,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         meshPipeline ? VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT
                                      : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &storageToShader);

    // The depth surface is cleared on the device: a linear D32 image is not a
    // sampling format on every driver, and sampling an image still in UNDEFINED
    // layout is undefined behaviour rather than a validation slip.
    VkImageMemoryBarrier depthToClear = toGeneral;
    depthToClear.image = depthImage;
    depthToClear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthToClear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    depthToClear.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 2, 0, 1};
    depthToClear.srcAccessMask = 0;
    depthToClear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &depthToClear);

    VkClearDepthStencilValue depthValue{};
    depthValue.depth = 0.5f;
    const VkImageSubresourceRange depthLevel0{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCmdClearDepthStencilImage(command, depthImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &depthValue, 1,
                                &depthLevel0);
    VkClearDepthStencilValue depthValueOne{};
    depthValueOne.depth = 0.9f;
    const VkImageSubresourceRange depthLevel1{VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1, 0, 1};
    vkCmdClearDepthStencilImage(command, depthImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &depthValueOne, 1,
                                &depthLevel1);
    const VkImageSubresourceRange depthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 2, 0, 1};

    VkImageMemoryBarrier depthToShader = toGeneral;
    depthToShader.image = depthImage;
    depthToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    depthToShader.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    depthToShader.subresourceRange = depthRange;
    depthToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    depthToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         meshPipeline ? VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT
                                      : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &depthToShader);

    const VkPipelineBindPoint bindPoint =
        meshPipeline ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE;
    vkCmdBindPipeline(command, bindPoint, pipeline);
    vkCmdPushConstants(command, pipelineLayout, shaderStage, 0,
                       static_cast<std::uint32_t>(pushData.size() * sizeof(std::uint32_t)), pushData.data());
    vkCmdBindDescriptorSets(command, bindPoint, pipelineLayout, 0, 1, &descriptorSet, 0, nullptr);
    if (meshPipeline)
        device.drawMeshTasks(command, 1, 1, 1);
    else
        vkCmdDispatch(command, 1, 1, 1);

    VkBufferMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    toTransfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.buffer = buffer;
    toTransfer.size = bufferSize;
    vkCmdPipelineBarrier(command, shaderStageMask, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                         &toTransfer, 0, nullptr);
    vkCmdCopyBuffer(command, buffer, staging, 1, &bufferRegion);

    VkBufferMemoryBarrier toHost{};
    toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.buffer = staging;
    toHost.size = bufferSize;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                         &toHost, 0, nullptr);
    vkEndCommandBuffer(command);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    vkQueueSubmit(device.queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(device.queue);

    const auto* values = static_cast<const std::uint32_t*>(mapped);
    for (std::uint32_t i = 0; i < wordCount; ++i)
        std::cout << values[i] << (i + 1 == wordCount ? '\n' : ' ');
    if (msaaView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(device.logical, msaaView, nullptr);
        vkDestroyImage(device.logical, msaaImage, nullptr);
        vkFreeMemory(device.logical, msaaMemory, nullptr);
    }
    vkDestroyImageView(device.logical, storageView, nullptr);
    vkDestroyImage(device.logical, storageImage, nullptr);
    vkFreeMemory(device.logical, storageMemory, nullptr);
    vkDestroyImageView(device.logical, depthView, nullptr);
    vkDestroyImage(device.logical, depthImage, nullptr);
    vkFreeMemory(device.logical, depthMemory, nullptr);
    vkDestroyImageView(device.logical, imageView, nullptr);
    vkDestroyImage(device.logical, image, nullptr);
    vkFreeMemory(device.logical, imageMemory, nullptr);
    vkDestroySampler(device.logical, sampler, nullptr);
    vkDestroySampler(device.logical, compareSampler, nullptr);
    vkUnmapMemory(device.logical, stagingMemory);
    vkDestroyCommandPool(device.logical, commandPool, nullptr);
    vkDestroyPipeline(device.logical, pipeline, nullptr);
    vkDestroyPipelineLayout(device.logical, pipelineLayout, nullptr);
    vkDestroyShaderModule(device.logical, module, nullptr);
    vkDestroyDescriptorPool(device.logical, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.logical, setLayout, nullptr);
    vkDestroyBuffer(device.logical, buffer, nullptr);
    vkFreeMemory(device.logical, memory, nullptr);
    vkDestroyBuffer(device.logical, staging, nullptr);
    vkFreeMemory(device.logical, stagingMemory, nullptr);
    vkDestroyDevice(device.logical, nullptr);
    vkDestroyInstance(instance, nullptr);
    return 0;
}
